#include "self_heal.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "logger.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <execinfo.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <time.h>
#include <unistd.h>
extern char** environ;
#endif

namespace openremote::self_heal {

namespace {

Options g_opt;
std::atomic<unsigned> g_beat{0};
std::atomic<bool> g_visible{false}, g_quitting{false}, g_started{false}, g_restarting{false};
std::chrono::steady_clock::time_point g_start;

bool OldEnough() {
    return std::chrono::steady_clock::now() - g_start >= std::chrono::milliseconds(g_opt.min_uptime_ms);
}

#ifdef _WIN32

std::wstring g_line[2]; // command lines for the hidden and the open window, ready before anything goes wrong

void Spawn() {
    std::wstring& line = g_line[g_visible.load() ? 1 : 0];
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

[[noreturn]] void Die(int code) {
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
    std::abort();
}

LONG WINAPI OnCrash(EXCEPTION_POINTERS* e) {
    if (!g_restarting.exchange(true) && !g_quitting.load()) {
        HMODULE mod = nullptr;
        char name[MAX_PATH] = "?";
        void* at = e->ExceptionRecord->ExceptionAddress;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(at), &mod)) {
            GetModuleFileNameA(mod, name, MAX_PATH);
        }
        const char* base = std::strrchr(name, '\\');
        Logf("Heal", "Crashed: %08lx at %s+0x%llx", e->ExceptionRecord->ExceptionCode, base ? base + 1 : name,
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(at) - reinterpret_cast<uintptr_t>(mod)));
        if (OldEnough()) Spawn();
        if (g_opt.crash_quietly) Die(3);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void Prepare() {
    for (int i = 0; i < 2; ++i) {
        const std::string& c = i && !g_opt.command_visible.empty() ? g_opt.command_visible : g_opt.command;
        std::wstring w(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, c.c_str(), static_cast<int>(c.size()), nullptr, 0)), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, c.c_str(), static_cast<int>(c.size()), w.data(), static_cast<int>(w.size()));
        g_line[i] = L"cmd.exe /d /s /c \"" + w + L"\"";
    }
    SetUnhandledExceptionFilter(OnCrash);
}

void LogMainStack() {}

#else

std::string g_log;
pthread_t g_main;

void Spawn() {
    const std::string& c = g_visible.load() && !g_opt.command_visible.empty() ? g_opt.command_visible : g_opt.command;
    char* const args[] = {const_cast<char*>("/bin/sh"), const_cast<char*>("-c"), const_cast<char*>(c.c_str()), nullptr};
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    sigset_t none, all;
    sigemptyset(&none);
    sigfillset(&all);
    posix_spawnattr_setsigmask(&attr, &none); // this may run inside a signal handler
    posix_spawnattr_setsigdefault(&attr, &all);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    pid_t pid = 0;
    posix_spawn(&pid, "/bin/sh", nullptr, &attr, args, environ);
}

[[noreturn]] void Die(int code) { _exit(code); }

// Only calls that are allowed in a signal handler, except for the first use of backtrace(), which Prepare() makes
void WriteStack(const char* title) {
    const int fd = open(g_log.c_str(), O_WRONLY | O_APPEND | O_CREAT, 0644);
    if (fd < 0) return;
    void* frames[64];
    const int n = backtrace(frames, 64);
    (void)!write(fd, title, std::strlen(title));
    backtrace_symbols_fd(frames, n, fd);
    close(fd);
}

void OnStackWanted(int) { WriteStack("[Heal] The main thread is here:\n"); }

void OnCrash(int sig) {
    if (!g_restarting.exchange(true) && !g_quitting.load()) {
        char title[] = "[Heal] Crashed, signal 00:\n";
        title[23] = static_cast<char>('0' + sig / 10 % 10);
        title[24] = static_cast<char>('0' + sig % 10);
        WriteStack(title);
        if (OldEnough()) Spawn();
        if (g_opt.crash_quietly) _exit(3);
    }
    signal(sig, SIG_DFL); // it happens again on return, and the system writes its report
}

void Prepare() {
    g_log = GetLogFilePath();
    g_main = pthread_self();
    void* warm_up[2];
    backtrace(warm_up, 2);
    struct sigaction sa {};
    sigemptyset(&sa.sa_mask);
    sa.sa_handler = OnStackWanted;
    sa.sa_flags = SA_RESTART;
    sigaction(SIGUSR2, &sa, nullptr);
    sa.sa_handler = OnCrash;
    sa.sa_flags = 0;
    for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP}) sigaction(s, &sa, nullptr);
}

void LogMainStack() {
    pthread_kill(g_main, SIGUSR2);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
}

#endif

void Watch() {
    // Counted in rounds of this thread, not in time: while the computer sleeps, neither of the two gets on
    unsigned last = g_beat.load();
    int still = 0, quitting = 0;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(g_opt.round_ms));
        if (g_quitting.load()) {
            if (++quitting > g_opt.quit_rounds) {
                Logf("Heal", "Closing the program takes too long, ending it");
                LogMainStack();
                Die(0);
            }
            continue;
        }
        const unsigned now = g_beat.load();
        still = now == last ? still + 1 : 0;
        last = now;
        if (still >= g_opt.rounds) Restart("the main thread does not respond");
    }
}

} // namespace

void Start(const Options& options) {
    if (g_started.exchange(true)) return;
    g_opt = options;
    g_start = std::chrono::steady_clock::now();
    Prepare();
    std::thread(Watch).detach();
}

void Beat(bool window_visible) {
    g_visible.store(window_visible);
    g_beat.fetch_add(1);
}

void Quitting() { g_quitting.store(true); }

void Restart(const char* why) {
    Logf("Heal", "Restarting: %s", why);
    LogMainStack();
    if (g_started.load() && !g_restarting.exchange(true)) Spawn();
    Die(1);
}

} // namespace openremote::self_heal
