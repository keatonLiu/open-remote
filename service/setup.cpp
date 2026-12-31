#include "setup.h"

#include <windows.h>
#include <netfw.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <wrl/client.h>

#include <utility>

#include "secure_desktop.h"

#pragma comment(lib, "oleaut32.lib")

using Microsoft::WRL::ComPtr;

namespace openremote {

namespace {

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

std::wstring FullPath(const std::wstring& path) { // the installer passes "C:\...\OpenRemote\."
    wchar_t full[1024] = {};
    const DWORD n = GetFullPathNameW(path.c_str(), 1024, full, nullptr);
    std::wstring s(full, n < 1024 ? n : 0);
    while (!s.empty() && s.back() == L'\\') s.pop_back();
    return s;
}

bool IsIn(const std::wstring& file, const std::wstring& dir) {
    return dir.size() > 3 && file.size() > dir.size() && file[dir.size()] == L'\\' && _wcsnicmp(file.c_str(), dir.c_str(), dir.size()) == 0;
}

std::wstring PathOf(HANDLE process) {
    wchar_t path[1024] = {};
    DWORD size = 1024;
    return QueryFullProcessImageNameW(process, 0, path, &size) ? path : L"";
}

HANDLE OpenToEnd(DWORD pid) {
    return OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
}

void End(HANDLE process) {
    TerminateProcess(process, 0);
    WaitForSingleObject(process, 5000);
}

// Versions up to 1.2.72 do not know the request, one that hangs does not answer it: those are ended
bool AskToQuit(HANDLE pipe, HANDLE app) {
    DWORD n = 0;
    if (!WriteFile(pipe, "UPDATE\n", 7, &n, nullptr)) return false;
    for (int i = 0; i < 30; ++i) {
        DWORD waiting = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &waiting, nullptr)) break;
        if (waiting) return WaitForSingleObject(app, 15000) == WAIT_OBJECT_0;
        if (WaitForSingleObject(app, 100) == WAIT_OBJECT_0) return true;
    }
    return WaitForSingleObject(app, 0) == WAIT_OBJECT_0;
}

template <typename Visit> // visit(process, path) -> go on?
void ForEachProcess(Visit&& visit) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof(e);
    bool go_on = true;
    for (BOOL more = Process32FirstW(snap, &e); more && go_on; more = Process32NextW(snap, &e)) {
        if (e.th32ProcessID == GetCurrentProcessId()) continue;
        if (HANDLE p = OpenToEnd(e.th32ProcessID)) {
            go_on = visit(p, PathOf(p));
            CloseHandle(p);
        }
    }
    CloseHandle(snap);
}

bool IsApp(const std::wstring& exe) {
    return _wcsicmp(exe.substr(exe.find_last_of(L'\\') + 1).c_str(), L"OpenRemote.exe") == 0;
}

// Started so recently that it may not listen yet. On a busy computer that takes it seconds.
bool AppIsStarting() {
    bool found = false;
    ForEachProcess([&](HANDLE process, const std::wstring& exe) {
        FILETIME created{}, ended{}, kernel{}, user{}, now{};
        if (!IsApp(exe) || !GetProcessTimes(process, &created, &ended, &kernel, &user)) return true;
        GetSystemTimeAsFileTime(&now);
        const auto ticks = [](const FILETIME& t) { return static_cast<long long>(t.dwHighDateTime) << 32 | t.dwLowDateTime; };
        found = ticks(now) - ticks(created) < 30 * 10'000'000LL && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
        return !found;
    });
    return found;
}

HANDLE ConnectToApp(const std::wstring& pipe_name) {
    const ULONGLONG end = GetTickCount64() + 15000;
    for (;;) {
        HANDLE pipe = CreateFileW(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) return pipe;
        const bool busy = GetLastError() == ERROR_PIPE_BUSY;
        if (GetTickCount64() > end || (!busy && !AppIsStarting())) return pipe;
        if (!busy || !WaitNamedPipeW(pipe_name.c_str(), 300)) Sleep(200);
    }
}

std::wstring ServiceApp() {
    wchar_t app[1024] = {};
    DWORD size = sizeof(app);
    RegGetValueW(HKEY_LOCAL_MACHINE, kSecureRegKey, L"AppPath", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, app, &size);
    return app;
}

// The rule that MainWindow::EnsureFirewallRule() makes
bool FirewallRuleFor(const std::wstring& dir, bool remove) {
    ComPtr<INetFwPolicy2> policy;
    ComPtr<INetFwRules> rules;
    if (FAILED(CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&policy))) ||
        FAILED(policy->get_Rules(&rules))) return false;
    BSTR name = SysAllocString(L"OpenRemote");
    bool found = false;
    for (int i = 0; i < 8; ++i) {
        ComPtr<INetFwRule> rule;
        BSTR program = nullptr;
        if (FAILED(rules->Item(name, &rule)) || !rule || FAILED(rule->get_ApplicationName(&program)) || !program) break;
        const bool ours = IsIn(program, dir);
        SysFreeString(program);
        found = found || ours;
        if (!ours || !remove || FAILED(rules->Remove(name))) break;
    }
    SysFreeString(name);
    return found;
}

} // namespace

int CloseApp(const std::wstring& where, const std::wstring& profile) {
    const std::wstring dir = FullPath(where), name = L"\\\\.\\pipe\\OpenRemote_IPC_" + profile;
    HANDLE pipe = ConnectToApp(name);
    if (pipe != INVALID_HANDLE_VALUE) {
        ULONG pid = 0;
        GetNamedPipeServerProcessId(pipe, &pid);
        if (HANDLE app = pid ? OpenToEnd(pid) : nullptr) {
            if (IsApp(PathOf(app)) && !AskToQuit(pipe, app)) End(app);
            CloseHandle(app);
        }
        CloseHandle(pipe);
    }

    ForEachProcess([&](HANDLE process, const std::wstring& exe) {
        if (IsIn(exe, dir)) End(process);
        return true;
    });
    return 0;
}

int CleanUp(const std::wstring& where, bool may_ask) {
    const std::wstring dir = FullPath(where);
    HKEY run = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &run) == ERROR_SUCCESS) {
        wchar_t line[1024] = {};
        DWORD size = sizeof(line);
        if (RegGetValueW(run, nullptr, L"OpenRemote", RRF_RT_REG_SZ, nullptr, line, &size) == ERROR_SUCCESS &&
            IsIn(line[0] == L'"' ? line + 1 : line, dir)) RegDeleteValueW(run, L"OpenRemote");
        RegCloseKey(run);
    }
    if (!may_ask || !(IsIn(ServiceApp(), dir) || FirewallRuleFor(dir, false))) return 0;
    const std::wstring exe = dir + L"\\openremote_service.exe", args = L"--clean-up-admin \"" + dir + L"\"";
    SHELLEXECUTEINFOW ei{};
    ei.cbSize = sizeof(ei);
    ei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    ei.lpVerb = L"runas";
    ei.lpFile = exe.c_str();
    ei.lpParameters = args.c_str();
    ei.nShow = SW_HIDE;
    if (ShellExecuteExW(&ei) && ei.hProcess) { // refused: both stay, as nobody but an administrator can remove them
        WaitForSingleObject(ei.hProcess, 60000);
        CloseHandle(ei.hProcess);
    }
    return 0;
}

int CleanUpAsAdmin(const std::wstring& where) {
    const std::wstring dir = FullPath(where);
    const int result = IsIn(ServiceApp(), dir) ? UninstallService() : 0;
    FirewallRuleFor(dir, true);
    return result;
}

} // namespace openremote
