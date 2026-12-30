// App and agent talking to each other, both as the normal user and with the ordinary desktop standing in for the lock
// screen (OPENREMOTE_SECURE_TEST). What needs SYSTEM rights can only be tried with the service installed.
#include <cstdio>
#include <string>

#include "../service/agent.h"
#include "input_injector.h"
#include "logger.h"
#include "secure_desktop.h"

using namespace openremote;

static HANDLE StartAgent() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --agent";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return nullptr;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}
template <class F> static bool WaitFor(F f, int ms) {
    for (int i = 0; i < ms / 20; ++i) { if (f()) return true; Sleep(20); }
    return f();
}
static int g_fail = 0;
static void Check(const char* what, bool ok) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) g_fail = 1; }

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--agent") return RunAgent();
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto& link = SecureDesktopLink::Instance();
    link.Start();
    Sleep(300);
    Check("without a service nothing is taken over", !link.Connected() && !link.Send(SEC_PING));
    HANDLE agent = StartAgent();
    Check("connects by itself", WaitFor([&] { return link.Secure(); }, 5000));

    DxgiScreenCapturer cap;
    cap.Initialize(0);
    CapturedFrame f;
    int frames = 0;
    const ULONGLONG t0 = GetTickCount64();
    POINT p{};
    GetCursorPos(&p);
    const DisplayRect r = cap.ActiveDisplayRect();
    while (GetTickCount64() - t0 < 1500) if (cap.Capture(f, 16, frames == 0)) frames++;
    std::printf("     %d pictures, %ux%u, display %ux%u\n", frames, f.width, f.height, r.width, r.height);
    Check("picture of the right size", frames > 0 && f.width == r.width && f.height == r.height);
    size_t lit = 0;
    for (size_t i = 0; i < f.bgra.size(); i += 4004) lit += (f.bgra[i] | f.bgra[i + 1] | f.bgra[i + 2]) > 8;
    Check("picture is not black", lit > 0);
    CapturedFrame still;
    Check("last picture again on request", cap.Capture(still, 0, true) && still.width == f.width);

    InputEventPayload ev{}; // to where the mouse is anyway
    ev.event_type = INPUT_MOUSE_MOVE;
    ev.x = static_cast<uint16_t>((p.x - r.left) * 65535.0 / (r.width - 1));
    ev.y = static_cast<uint16_t>((p.y - r.top) * 65535.0 / (r.height - 1));
    LARGE_INTEGER a, b, hz;
    QueryPerformanceFrequency(&hz);
    QueryPerformanceCounter(&a);
    bool sent = true;
    for (int i = 0; i < 200; ++i) sent = link.Input(ev, r) && sent;
    QueryPerformanceCounter(&b);
    std::printf("     input: %.0f us each\n", (b.QuadPart - a.QuadPart) * 1e6 / hz.QuadPart / 200);
    Check("input accepted", sent);

    TerminateProcess(agent, 0);
    CloseHandle(agent);
    Check("notices a dead agent", WaitFor([&] { return !link.Connected(); }, 3000));
    Check("captures by itself again", cap.Capture(f, 100, true) && !f.Empty());
    agent = StartAgent();
    Check("connects again", WaitFor([&] { return link.Secure(); }, 5000));
    link.Stop();
    Check("stops", !link.Connected());
    TerminateProcess(agent, 0);
    return g_fail;
}
