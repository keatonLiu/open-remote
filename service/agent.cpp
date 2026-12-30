#include "agent.h"

#include <windows.h>
#include <sddl.h>
#include <wtsapi32.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "input_injector.h"
#include "logger.h"
#include "secure_desktop.h"

#pragma comment(lib, "wtsapi32.lib")

namespace openremote {

namespace {

// Keeps the calling thread on the desktop that currently gets the user's input
class DesktopFollower {
public:
    ~DesktopFollower() { if (desk_) CloseDesktop(desk_); }
    bool Sync() { // true if it changed
        HDESK now = OpenInputDesktop(0, FALSE, GENERIC_ALL);
        if (!now) return false; // in the middle of a switch
        wchar_t name[128] = {};
        DWORD need = 0;
        GetUserObjectInformationW(now, UOI_NAME, name, sizeof(name), &need);
        if (desk_ && name_ == name) {
            CloseDesktop(now);
            return false;
        }
        if (!SetThreadDesktop(now)) {
            if (failed_ != name) Logf("Agent", "SetThreadDesktop(%ls) failed: %lu", name, GetLastError());
            failed_ = name;
            CloseDesktop(now);
            return false;
        }
        if (desk_) CloseDesktop(desk_);
        desk_ = now;
        name_ = name;
        failed_.clear();
        return true;
    }
    const std::wstring& Name() const { return name_; }
    bool Secure() const {
#ifdef OPENREMOTE_SECURE_TEST
        return desk_ != nullptr;
#else
        return desk_ != nullptr && _wcsicmp(name_.c_str(), L"Default") != 0;
#endif
    }

private:
    HDESK desk_ = nullptr;
    std::wstring name_, failed_;
};

bool UserSidOfSession(DWORD session, std::wstring& out) {
    HANDLE token = nullptr;
#ifdef OPENREMOTE_SECURE_TEST
    (void)session;
    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
#else
    WTSQueryUserToken(session, &token);
#endif
    if (!token) return false;
    BYTE buf[256];
    DWORD n = 0;
    LPWSTR text = nullptr;
    const bool ok = GetTokenInformation(token, TokenUser, buf, sizeof(buf), &n) &&
                    ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf)->User.Sid, &text);
    if (ok) {
        out = text;
        LocalFree(text);
    }
    CloseHandle(token);
    return ok;
}

// Only the OpenRemote.exe the service was installed for, in this session
HANDLE OpenTrustedClient(HANDLE pipe, DWORD session) {
    ULONG pid = 0;
    if (!GetNamedPipeClientProcessId(pipe, &pid)) return nullptr;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_DUP_HANDLE, FALSE, pid);
    if (!proc) return nullptr;
#ifndef OPENREMOTE_SECURE_TEST
    DWORD client_session = 0;
    wchar_t path[1024] = {}, allowed[1024] = {};
    DWORD len = 1024, size = sizeof(allowed);
    if (!ProcessIdToSessionId(pid, &client_session) || client_session != session ||
        !QueryFullProcessImageNameW(proc, 0, path, &len) ||
        RegGetValueW(HKEY_LOCAL_MACHINE, kSecureRegKey, L"AppPath", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, allowed, &size) != ERROR_SUCCESS ||
        _wcsicmp(path, allowed) != 0) {
        Logf("Agent", "Refused client pid=%lu", pid);
        CloseHandle(proc);
        return nullptr;
    }
#else
    (void)session;
#endif
    return proc;
}

class Session {
public:
    Session(HANDLE pipe, HANDLE client) : pipe_(pipe), client_(client) {}
    ~Session() {
        running_.store(false);
        if (capture_.joinable()) capture_.join();
        if (view_) UnmapViewOfFile(view_);
        if (section_) CloseHandle(section_);
        if (event_) CloseHandle(event_);
    }

    void Run() {
        SecureMsg msg;
        DWORD n = 0;
        if (!ReadFile(pipe_, &msg, sizeof(msg), &n, nullptr) || n != sizeof(msg) || msg.type != SEC_HELLO ||
            msg.protocol != kSecureProtocol || !Share(msg) || !WriteFile(pipe_, &msg, sizeof(msg), &n, nullptr)) return;
        Logf("Agent", "Client connected");
        capture_ = std::thread([this] { CaptureLoop(); });
        DesktopFollower desk;
        while (ReadFile(pipe_, &msg, sizeof(msg), &n, nullptr) && n == sizeof(msg)) {
            desk.Sync();
            DisplayRect r{};
            r.left = msg.left;
            r.top = msg.top;
            r.width = msg.width;
            r.height = msg.height;
            r.display_id = msg.display_id;
            switch (msg.type) {
            case SEC_INPUT:
                if (msg.input.event_type == INPUT_SECURE_ATTENTION) RequestSas();
                else InputInjector::Inject(msg.input, r);
                break;
            case SEC_RELEASE_ALL: InputInjector::ReleaseAll(); break;
            case SEC_FOCUS_DISPLAY: InputInjector::FocusDisplay(r); break;
            case SEC_DISPLAY: display_.store(msg.display_id); break;
            default: break;
            }
        }
        desk.Sync();
        InputInjector::ReleaseAll(); // the app may have died with a key down
        Logf("Agent", "Client gone");
    }

private:
    bool Share(SecureMsg& msg) {
        uint64_t slot = 1920ull * 1080 * 4;
        for (const auto& d : DxgiScreenCapturer().EnumerateDisplays()) slot = std::max<uint64_t>(slot, uint64_t(d.width) * d.height * 4);
        slot = (slot + 4095) & ~4095ull;
        size_ = kSecureHeader + slot * kSecureSlots;
        section_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, DWORD(size_ >> 32), DWORD(size_), nullptr);
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        view_ = section_ ? static_cast<uint8_t*>(MapViewOfFile(section_, FILE_MAP_ALL_ACCESS, 0, 0, 0)) : nullptr;
        if (!view_ || !event_) return false;
        shared_ = reinterpret_cast<SecureShared*>(view_);
        shared_->slot_size = slot;
        HANDLE sec = nullptr, ev = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), section_, client_, &sec, FILE_MAP_READ, FALSE, 0) ||
            !DuplicateHandle(GetCurrentProcess(), event_, client_, &ev, SYNCHRONIZE, FALSE, 0)) return false;
        msg = SecureMsg{};
        msg.type = SEC_WELCOME;
        msg.section = reinterpret_cast<uintptr_t>(sec);
        msg.frame_event = reinterpret_cast<uintptr_t>(ev);
        msg.section_size = size_;
        return true;
    }

    // Ctrl+Alt+Del cannot be typed by a program; the service asks Windows for it
    static void RequestSas() {
        HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, kSasEventName);
        if (!ev) return;
        SetEvent(ev);
        CloseHandle(ev);
    }

    void CaptureLoop() {
        DesktopFollower desk;
        DxgiScreenCapturer cap;
        CapturedFrame frame;
        bool was_secure = false;
        uint32_t display = 0;
        while (running_.load()) {
            const bool switched = desk.Sync();
            const bool secure = desk.Secure();
            if (switched) Logf("Agent", "Input desktop: %ls", desk.Name().c_str());
            if (!secure) {
                if (was_secure) {
                    shared_->secure.store(0);
                    cap.Shutdown();
                    SetThreadExecutionState(ES_CONTINUOUS);
                }
                was_secure = false;
                Sleep(30);
                continue;
            }
            const bool begin = !was_secure || switched || display != display_.load();
            if (begin) {
                display = display_.load();
                cap.Shutdown();
                cap.SwitchOutputById(display, 0);
                if (!was_secure) { // the lock screen turns the monitor off after a minute
                    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
                    INPUT nudge{};
                    nudge.type = INPUT_MOUSE;
                    nudge.mi.dwFlags = MOUSEEVENTF_MOVE;
                    SendInput(1, &nudge, sizeof(nudge));
                }
            }
            was_secure = true;
            if (cap.Capture(frame, 30, begin) && !frame.Empty()) {
                const size_t bytes = size_t(frame.width) * frame.height * 4;
                if (bytes > shared_->slot_size) { // a bigger display than at the start: the app connects anew
                    DisconnectNamedPipe(pipe_);
                    break;
                }
                if (frame.stride == frame.width * 4) {
                    const uint32_t seq = shared_->seq.load() + 1, s = seq % kSecureSlots;
                    std::memcpy(view_ + kSecureHeader + s * size_t(shared_->slot_size), frame.bgra.data(), bytes);
                    shared_->slot[s].width = frame.width;
                    shared_->slot[s].height = frame.height;
                    shared_->seq.store(seq, std::memory_order_release);
                    SetEvent(event_);
                }
            }
            shared_->secure.store(1); // after the first picture, so that the app finds one
            if (!cap.UsingDxgi()) Sleep(30); // copying the screen the slow way
        }
        SetThreadExecutionState(ES_CONTINUOUS);
    }

    HANDLE pipe_, client_, section_ = nullptr, event_ = nullptr;
    uint8_t* view_ = nullptr;
    SecureShared* shared_ = nullptr;
    size_t size_ = 0;
    std::thread capture_;
    std::atomic<bool> running_{true};
    std::atomic<uint32_t> display_{0};
};

} // namespace

int RunAgent() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); // same coordinates as the app
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    Logf("Agent", "Started in session %lu", session);
    for (;;) {
        std::wstring user;
        if (!UserSidOfSession(session, user)) { // nobody signed in yet
            Sleep(1000);
            continue;
        }
#ifdef OPENREMOTE_SECURE_TEST
        const std::wstring sddl = L"D:P(A;;GA;;;" + user + L")";
#else
        const std::wstring sddl = L"O:SYD:P(A;;GA;;;SY)(A;;GRGW;;;" + user + L")";
#endif
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, FALSE};
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr)) return 2;
        HANDLE pipe = CreateNamedPipeW(SecurePipeName(session).c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                       PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                       1, 65536, 65536, 0, &sa);
        LocalFree(sa.lpSecurityDescriptor);
        if (pipe == INVALID_HANDLE_VALUE) {
            Logf("Agent", "CreateNamedPipe failed: %lu", GetLastError());
            Sleep(1000);
            continue;
        }
        if (ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED) {
            if (HANDLE client = OpenTrustedClient(pipe, session)) {
                Session(pipe, client).Run();
                CloseHandle(client);
            }
        }
        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
    }
}

} // namespace openremote
