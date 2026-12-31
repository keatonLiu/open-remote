// OpenRemote system service (optional, installed from the settings page): lets a remote session go on while the lock
// screen or a UAC prompt is showing. The service itself only keeps the agent running in the session at the console.
//   --install <path of OpenRemote.exe>   --uninstall     (as administrator)
//   --service, --agent                                   (internal)
//   --close-app, --clean-up, --clean-up-admin            (for the installer, see setup.h)
#include <windows.h>
#include <msi.h>
#include <sddl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <userenv.h>
#include <wtsapi32.h>

#include <string>

#include "agent.h"
#include "logger.h"
#include "secure_desktop.h"
#include "setup.h"

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "userenv.lib")
#pragma comment(lib, "wtsapi32.lib")

using namespace openremote;

namespace {

constexpr wchar_t kPolicyKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System";
constexpr wchar_t kSasPolicy[] = L"SoftwareSASGeneration"; // bit 0: services may send Ctrl+Alt+Del

SERVICE_STATUS_HANDLE g_status = nullptr;
HANDLE g_stop = nullptr, g_session = nullptr;

void SetStatus(DWORD state) {
    SERVICE_STATUS st{};
    st.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    st.dwCurrentState = state;
    st.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE : 0;
    st.dwWaitHint = 5000;
    SetServiceStatus(g_status, &st);
}

DWORD WINAPI Control(DWORD code, DWORD, void*, void*) {
    if (code == SERVICE_CONTROL_STOP || code == SERVICE_CONTROL_SHUTDOWN) {
        SetStatus(SERVICE_STOP_PENDING);
        SetEvent(g_stop);
    } else if (code == SERVICE_CONTROL_SESSIONCHANGE) {
        SetEvent(g_session);
    }
    return NO_ERROR;
}

void EnablePrivilege(const wchar_t* name) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token)) return;
    TOKEN_PRIVILEGES tp{1, {{{}, SE_PRIVILEGE_ENABLED}}};
    if (LookupPrivilegeValueW(nullptr, name, &tp.Privileges[0].Luid)) AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
    CloseHandle(token);
}

// The sign-in process of a session runs as SYSTEM inside it: a copy of its token is what the agent needs
HANDLE WinlogonToken(DWORD session) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return nullptr;
    PROCESSENTRY32W pe{sizeof(pe)};
    HANDLE out = nullptr;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !out; ok = Process32NextW(snap, &pe)) {
        DWORD s = 0;
        if (_wcsicmp(pe.szExeFile, L"winlogon.exe") != 0 || !ProcessIdToSessionId(pe.th32ProcessID, &s) || s != session) continue;
        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        HANDLE token = nullptr;
        if (proc && OpenProcessToken(proc, TOKEN_DUPLICATE | TOKEN_QUERY, &token)) {
            BYTE sid[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)];
            DWORD n = 0;
            if (GetTokenInformation(token, TokenUser, sid, sizeof(sid), &n) && // anyone can name a program winlogon.exe
                IsWellKnownSid(reinterpret_cast<TOKEN_USER*>(sid)->User.Sid, WinLocalSystemSid)) {
                DuplicateTokenEx(token, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation, TokenPrimary, &out);
            }
            CloseHandle(token);
        }
        if (proc) CloseHandle(proc);
    }
    CloseHandle(snap);
    if (out) {
        DWORD ui = 1;
        SetTokenInformation(out, TokenSessionId, &session, sizeof(session));
        SetTokenInformation(out, TokenUIAccess, &ui, sizeof(ui));
    }
    return out;
}

HANDLE LaunchAgent(DWORD session, HANDLE job) {
    HANDLE token = WinlogonToken(session);
    if (!token) return nullptr;
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --agent";
    void* env = nullptr;
    CreateEnvironmentBlock(&env, token, FALSE);
    STARTUPINFOW si{sizeof(si)};
    wchar_t desktop[] = L"winsta0\\default";
    si.lpDesktop = desktop;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessAsUserW(token, exe, cmd.data(), nullptr, nullptr, FALSE,
                                         CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, env, nullptr, &si, &pi);
    if (!ok) Logf("Service", "Cannot start the agent in session %lu: %lu", session, GetLastError());
    if (env) DestroyEnvironmentBlock(env);
    CloseHandle(token);
    if (!ok) return nullptr;
    AssignProcessToJobObject(job, pi.hProcess); // ends with the service, whatever happens
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    Logf("Service", "Agent pid=%lu in session %lu", pi.dwProcessId, session);
    return pi.hProcess;
}

void SendSecureAttention() {
    HMODULE lib = LoadLibraryExW(L"sas.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto send = lib ? reinterpret_cast<void(WINAPI*)(BOOL)>(GetProcAddress(lib, "SendSAS")) : nullptr;
    if (send) send(FALSE);
    Logf("Service", "Ctrl+Alt+Del %s", send ? "sent" : "not available");
}

void WINAPI ServiceMain(DWORD, LPWSTR*) {
    g_status = RegisterServiceCtrlHandlerExW(kSecureServiceName, Control, nullptr);
    if (!g_status) return;
    g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_session = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, FALSE};
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr);
    HANDLE sas = CreateEventW(&sa, FALSE, FALSE, kSasEventName);
    LocalFree(sa.lpSecurityDescriptor);
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof(lim));
    for (const wchar_t* p : {SE_TCB_NAME, SE_ASSIGNPRIMARYTOKEN_NAME, SE_INCREASE_QUOTA_NAME, SE_DEBUG_NAME}) EnablePrivilege(p);
    SetStatus(SERVICE_RUNNING);
    Logf("Service", "Running");

    HANDLE agent = nullptr;
    DWORD agent_session = 0xFFFFFFFF;
    for (;;) {
        const DWORD session = WTSGetActiveConsoleSessionId();
        if (agent && (session != agent_session || WaitForSingleObject(agent, 0) == WAIT_OBJECT_0)) {
            TerminateProcess(agent, 0); // somebody else is at the console now
            WaitForSingleObject(agent, 2000);
            CloseHandle(agent);
            agent = nullptr;
        }
        if (!agent && session != 0xFFFFFFFF) {
            agent = LaunchAgent(session, job);
            agent_session = session;
        }
        HANDLE waits[] = {g_stop, g_session, sas, agent};
        const DWORD r = WaitForMultipleObjects(agent ? 4 : 3, waits, FALSE, agent ? INFINITE : 2000);
        if (r == WAIT_OBJECT_0) break;
        if (r == WAIT_OBJECT_0 + 2) SendSecureAttention();
        if (r == WAIT_OBJECT_0 + 3 && WaitForSingleObject(g_stop, 1000) == WAIT_OBJECT_0) break; // not in a tight loop
    }
    if (agent) CloseHandle(agent);
    CloseHandle(job);
    Logf("Service", "Stopped");
    SetStatus(SERVICE_STOPPED);
}

std::wstring InstallDir() {
    PWSTR p = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &p))) dir = std::wstring(p) + L"\\OpenRemote";
    CoTaskMemFree(p);
    return dir;
}

void StopAndWait(SC_HANDLE svc) {
    SERVICE_STATUS st{};
    ControlService(svc, SERVICE_CONTROL_STOP, &st);
    for (int i = 0; i < 100 && QueryServiceStatus(svc, &st) && st.dwCurrentState != SERVICE_STOPPED; ++i) Sleep(100);
}

int Install(const std::wstring& app) {
    const std::wstring dir = InstallDir(), target = dir + L"\\openremote_service.exe";
    if (dir.empty() || app.empty()) return 10;
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE | SC_MANAGER_CONNECT);
    if (!scm) return 11;
    SC_HANDLE svc = OpenServiceW(scm, kSecureServiceName, SERVICE_ALL_ACCESS);
    if (svc) StopAndWait(svc);
    // Program Files: a service must not run a file that normal programs could replace
    CreateDirectoryW(dir.c_str(), nullptr);
    BOOL copied = FALSE;
    for (int i = 0; i < 20 && !(copied = CopyFileW(self, target.c_str(), FALSE)); ++i) Sleep(250); // the old agent is just ending
    if (!copied) return 12;
    const std::wstring cmd = L"\"" + target + L"\" --service";
    if (svc) {
        ChangeServiceConfigW(svc, SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE, cmd.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    } else {
        svc = CreateServiceW(scm, kSecureServiceName, L"OpenRemote Service", SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                             SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, cmd.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr);
    }
    if (!svc) return 13;
    wchar_t about[] = L"Lets OpenRemote show and control the lock screen and administrator prompts during a remote session.";
    SERVICE_DESCRIPTIONW desc{about};
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &desc);
    SC_ACTION again[] = {{SC_ACTION_RESTART, 2000}, {SC_ACTION_RESTART, 10000}, {SC_ACTION_RESTART, 60000}};
    SERVICE_FAILURE_ACTIONSW fail{86400, nullptr, nullptr, 3, again};
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &fail);

    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kSecureRegKey, 0, nullptr, 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY, nullptr, &key, nullptr) != ERROR_SUCCESS) return 14;
    RegSetValueExW(key, L"AppPath", 0, REG_SZ, reinterpret_cast<const BYTE*>(app.c_str()), DWORD((app.size() + 1) * sizeof(wchar_t)));
    RegSetValueExW(key, L"Protocol", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&kSecureProtocol), sizeof(DWORD));
    HKEY pol = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kPolicyKey, 0, nullptr, 0, KEY_READ | KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &pol, nullptr) == ERROR_SUCCESS) {
        DWORD old = 0, size = sizeof(old);
        const bool had = RegQueryValueExW(pol, kSasPolicy, nullptr, nullptr, reinterpret_cast<BYTE*>(&old), &size) == ERROR_SUCCESS;
        if (!(old & 1)) {
            const DWORD now = old | 1, before = had ? old : 0xFFFFFFFF; // remembered for --uninstall
            RegSetValueExW(key, L"SasPolicyBefore", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&before), sizeof(before));
            RegSetValueExW(pol, kSasPolicy, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&now), sizeof(now));
        }
        RegCloseKey(pol);
    }
    RegCloseKey(key);
    const bool ok = StartServiceW(svc, 0, nullptr) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING;
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok ? 0 : 15;
}

} // namespace

int openremote::UninstallService() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return 11;
    if (SC_HANDLE svc = OpenServiceW(scm, kSecureServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE)) {
        StopAndWait(svc);
        const bool ok = DeleteService(svc) != 0;
        CloseServiceHandle(svc);
        if (!ok) return 13;
    }
    CloseServiceHandle(scm);
    DWORD before = 0, size = sizeof(before);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, kSecureRegKey, L"SasPolicyBefore", RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, nullptr, &before, &size) == ERROR_SUCCESS) {
        HKEY pol = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kPolicyKey, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &pol) == ERROR_SUCCESS) {
            if (before == 0xFFFFFFFF) RegDeleteValueW(pol, kSasPolicy);
            else RegSetValueExW(pol, kSasPolicy, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&before), sizeof(before));
            RegCloseKey(pol);
        }
    }
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kSecureRegKey, KEY_WOW64_64KEY, 0);
    const std::wstring dir = InstallDir(), exe = dir + L"\\openremote_service.exe";
    for (int i = 0; i < 20 && !DeleteFileW(exe.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND; ++i) Sleep(250);
    RemoveDirectoryW(dir.c_str()); // only if empty
    return 0;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const std::wstring mode = argc > 1 ? argv[1] : L"";
    if (mode == L"--install") return Install(argc > 2 ? argv[2] : L"");
    if (mode == L"--uninstall") return UninstallService();
    if (mode == L"--close-app" && argc > 2) return CloseApp(argv[2], argc > 3 ? argv[3] : L"default");
    if (mode == L"--clean-up" && argc > 3) {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const int result = CleanUp(argv[3], _wtoi(argv[2]) > INSTALLUILEVEL_NONE);
        if (SUCCEEDED(com)) CoUninitialize();
        return result;
    }
    if (mode == L"--clean-up-admin" && argc > 2) {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const int result = CleanUpAsAdmin(argv[2]);
        if (SUCCEEDED(com)) CoUninitialize();
        return result;
    }
    if (mode == L"--agent") {
        InitLogger("agent");
        return RunAgent();
    }
    if (mode == L"--service") {
        InitLogger("service");
        wchar_t name[64];
        wcscpy_s(name, kSecureServiceName);
        SERVICE_TABLE_ENTRYW table[] = {{name, ServiceMain}, {nullptr, nullptr}};
        return StartServiceCtrlDispatcherW(table) ? 0 : 1;
    }
    return 1;
}
