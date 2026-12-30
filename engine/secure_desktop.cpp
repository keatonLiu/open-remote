#include "secure_desktop.h"

#include <aclapi.h>

#include <algorithm>
#include <chrono>
#include <cstring>

#include "logger.h"

#pragma comment(lib, "advapi32.lib")

namespace openremote {

std::wstring SecurePipeName(DWORD session) {
#ifdef OPENREMOTE_SECURE_TEST
    return L"\\\\.\\pipe\\OpenRemoteSecureTest" + std::to_wstring(session);
#else
    return L"\\\\.\\pipe\\OpenRemoteSecure" + std::to_wstring(session);
#endif
}

namespace {

// Any program can create a pipe of that name before the agent does, but only SYSTEM can make SYSTEM its owner
bool OwnedBySystem(HANDLE pipe) {
#ifdef OPENREMOTE_SECURE_TEST
    (void)pipe;
    return true;
#else
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetSecurityInfo(pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &sd) != ERROR_SUCCESS) {
        return false;
    }
    const bool ok = owner && IsWellKnownSid(owner, WinLocalSystemSid);
    LocalFree(sd);
    return ok;
#endif
}

uint64_t NowUs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

} // namespace

SecureDesktopLink& SecureDesktopLink::Instance() {
    static SecureDesktopLink link;
    return link;
}

void SecureDesktopLink::Start() {
    if (running_.exchange(true)) return;
    thread_ = std::thread([this] {
        while (running_.load()) {
            if (!connected_.load()) {
                if (!Connect()) {
                    for (int i = 0; i < 20 && running_.load(); ++i) Sleep(50);
                    continue;
                }
            } else if (!Send(SEC_PING)) {
                Disconnect();
                continue;
            }
            for (int i = 0; i < 25 && running_.load() && connected_.load(); ++i) {
                {
                    std::lock_guard<std::mutex> lk(view_mtx_);
                    if (view_) secure_view_.store(reinterpret_cast<const SecureShared*>(view_)->secure.load() != 0);
                }
                Sleep(20);
            }
        }
        Disconnect();
    });
}

void SecureDesktopLink::Stop() {
    if (!running_.exchange(false)) return;
    if (thread_.joinable()) thread_.join();
}

bool SecureDesktopLink::Connect() {
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    // Identification only: the agent may learn who we are, but not act as us
    HANDLE pipe = CreateFileW(SecurePipeName(session).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                              SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) return false; // not installed, or not ready yet
    DWORD mode = PIPE_READMODE_MESSAGE, n = 0;
    SecureMsg msg;
    msg.type = SEC_HELLO;
    if (!OwnedBySystem(pipe) || !SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr) ||
        !WriteFile(pipe, &msg, sizeof(msg), &n, nullptr) || !ReadFile(pipe, &msg, sizeof(msg), &n, nullptr) ||
        n != sizeof(msg) || msg.type != SEC_WELCOME || msg.protocol != kSecureProtocol) {
        CloseHandle(pipe);
        return false;
    }
    HANDLE section = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(msg.section));
    HANDLE ev = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(msg.frame_event));
    const void* view = MapViewOfFile(section, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
        CloseHandle(section);
        CloseHandle(ev);
        CloseHandle(pipe);
        return false;
    }
    {
        std::lock_guard<std::mutex> lk(view_mtx_);
        section_ = section;
        frame_event_ = ev;
        view_ = static_cast<const uint8_t*>(view);
        view_size_ = static_cast<size_t>(msg.section_size);
        last_seq_ = 0;
        asked_display_ = 0;
    }
    {
        std::lock_guard<std::mutex> lk(pipe_mtx_);
        pipe_ = pipe;
    }
    connected_.store(true);
    Logf("Secure", "Connected to the system service");
    return true;
}

void SecureDesktopLink::Disconnect() {
    const bool was = connected_.exchange(false);
    secure_view_.store(false);
    {
        std::lock_guard<std::mutex> lk(pipe_mtx_);
        if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
    }
    std::lock_guard<std::mutex> lk(view_mtx_);
    if (view_) UnmapViewOfFile(view_);
    if (section_) CloseHandle(section_);
    if (frame_event_) CloseHandle(frame_event_);
    view_ = nullptr;
    section_ = frame_event_ = nullptr;
    if (was) Logf("Secure", "Disconnected from the system service");
}

bool SecureDesktopLink::SendFor(SecureMsgType type, const InputEventPayload* ev, const DisplayRect& display) {
    if (!connected_.load()) return false;
    SecureMsg msg;
    msg.type = type;
    if (ev) msg.input = *ev;
    msg.left = display.left;
    msg.top = display.top;
    msg.width = display.width;
    msg.height = display.height;
    msg.display_id = display.display_id;
    std::lock_guard<std::mutex> lk(pipe_mtx_);
    DWORD n = 0;
    if (pipe_ != INVALID_HANDLE_VALUE && WriteFile(pipe_, &msg, sizeof(msg), &n, nullptr) && n == sizeof(msg)) return true;
    connected_.store(false); // the thread cleans up and tries again
    return false;
}

bool SecureDesktopLink::Capture(CapturedFrame& out, int timeout_ms, bool force, const DisplayRect& display) {
    if (display.display_id != asked_display_ && Send(SEC_DISPLAY, display)) asked_display_ = display.display_id;
    const uint64_t until = NowUs() + static_cast<uint64_t>(std::max(0, timeout_ms)) * 1000;
    while (Secure()) {
        {
            std::lock_guard<std::mutex> lk(view_mtx_);
            if (!view_) return false;
            const auto* sh = reinterpret_cast<const SecureShared*>(view_);
            const uint32_t seq = sh->seq.load(std::memory_order_acquire);
            if (seq != 0 && (seq != last_seq_ || force)) {
                const uint32_t s = seq % kSecureSlots;
                const uint32_t w = sh->slot[s].width, h = sh->slot[s].height;
                const size_t bytes = static_cast<size_t>(w) * h * 4, at = kSecureHeader + s * static_cast<size_t>(sh->slot_size);
                if (w >= 64 && h >= 64 && w <= 16384 && h <= 16384 && bytes <= sh->slot_size && at + bytes <= view_size_) {
                    out.width = w;
                    out.height = h;
                    out.stride = w * 4;
                    out.capture_ts_us = NowUs();
                    out.changed = seq != last_seq_;
                    out.source_seq = seq;
                    out.bgra.assign(view_ + at, view_ + at + bytes);
                    last_seq_ = seq;
                    return true;
                }
            }
        }
        if (NowUs() >= until) break;
        WaitForSingleObject(frame_event_, 5);
    }
    out.changed = false;
    return false;
}

SecureServiceState QuerySecureService() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return SecureServiceState::NotInstalled;
    SC_HANDLE svc = OpenServiceW(scm, kSecureServiceName, SERVICE_QUERY_STATUS);
    SERVICE_STATUS st{};
    const bool found = svc != nullptr;
    if (svc) {
        QueryServiceStatus(svc, &st);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    if (!found) return SecureServiceState::NotInstalled;
    DWORD protocol = 0, size = sizeof(protocol);
    RegGetValueW(HKEY_LOCAL_MACHINE, kSecureRegKey, L"Protocol", RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, nullptr, &protocol, &size);
    if (protocol != kSecureProtocol) return SecureServiceState::OtherVersion;
    wchar_t mine[1024] = {}, installed[1024] = {};
    GetModuleFileNameW(nullptr, mine, 1024);
    size = sizeof(installed);
    RegGetValueW(HKEY_LOCAL_MACHINE, kSecureRegKey, L"AppPath", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, installed, &size);
    if (_wcsicmp(mine, installed) != 0) return SecureServiceState::OtherPath;
    return st.dwCurrentState == SERVICE_RUNNING ? SecureServiceState::Running : SecureServiceState::Stopped;
}

} // namespace openremote
