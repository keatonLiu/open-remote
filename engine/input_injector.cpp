#include "input_injector.h"
#include "logger.h"
#include "secure_desktop.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwmapi.h>

#include <algorithm>

namespace openremote {

namespace {

void MapNormalizedToPixel(uint16_t nx, uint16_t ny, const DisplayRect& target, int& out_px, int& out_py) {
    if (target.width > 0 && target.height > 0) {
        out_px = target.left + static_cast<int>((static_cast<double>(nx) / 65535.0) * static_cast<double>(target.width - 1));
        out_py = target.top  + static_cast<int>((static_cast<double>(ny) / 65535.0) * static_cast<double>(target.height - 1));
    } else {
        int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        int vw = std::max(1, GetSystemMetrics(SM_CXVIRTUALSCREEN));
        int vh = std::max(1, GetSystemMetrics(SM_CYVIRTUALSCREEN));
        out_px = vx + static_cast<int>((static_cast<double>(nx) / 65535.0) * static_cast<double>(vw - 1));
        out_py = vy + static_cast<int>((static_cast<double>(ny) / 65535.0) * static_cast<double>(vh - 1));
    }
}

struct FrontWindowSearch {
    HMONITOR monitor = nullptr;
    HWND found = nullptr;
};

BOOL CALLBACK FindFrontWindowOnMonitor(HWND hwnd, LPARAM lp) {
    auto* s = reinterpret_cast<FrontWindowSearch*>(lp);
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || !IsWindowEnabled(hwnd)) return TRUE;
    if (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId()) return TRUE;
    DWORD cloaked = 0; // suspended store apps and windows on other virtual desktops
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
    RECT r{};
    if (!GetWindowRect(hwnd, &r) || r.right - r.left < 60 || r.bottom - r.top < 40) return TRUE;
    if (MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL) != s->monitor) return TRUE;
    s->found = hwnd;
    return FALSE;
}

} // namespace

void InputInjector::FocusDisplay(const DisplayRect& target) {
    if (target.width == 0 || target.height == 0) return;
    if (SecureDesktopLink::Instance().Send(SEC_FOCUS_DISPLAY, target)) return;
    RECT r{target.left, target.top, target.left + static_cast<LONG>(target.width),
           target.top + static_cast<LONG>(target.height)};
    FrontWindowSearch s;
    s.monitor = MonitorFromRect(&r, MONITOR_DEFAULTTONULL);
    if (!s.monitor) return;
    EnumWindows(FindFrontWindowOnMonitor, reinterpret_cast<LPARAM>(&s)); // front-to-back order
    if (!s.found) {
        Logf("Input", "FocusDisplay: no window on that display");
        return;
    }
    if (GetForegroundWindow() == s.found) return;
    // Windows only lets the process behind the latest input change the foreground window: send an empty event
    INPUT nudge{};
    nudge.type = INPUT_MOUSE;
    SendInput(1, &nudge, sizeof(INPUT));
    BOOL ok = SetForegroundWindow(s.found);
    Logf("Input", "FocusDisplay: activate window ok=%d", ok ? 1 : 0);
}

void InputInjector::Inject(const InputEventPayload& ev, const DisplayRect& target_display) {
    // The service can also reach the lock screen and windows of administrator programs, which ignore us
    if (SecureDesktopLink::Instance().Input(ev, target_display)) return;
    INPUT inp{};

    switch (ev.event_type) {
    case INPUT_MOUSE_MOVE: {
        // SetCursorPos lands on the exact physical pixel across mixed-DPI multi-monitor setups!
        int px = 0, py = 0;
        MapNormalizedToPixel(ev.x, ev.y, target_display, px, py);
        SetCursorPos(px, py);
        break;
    }
    case INPUT_MOUSE_DOWN: {
        int px = 0, py = 0;
        MapNormalizedToPixel(ev.x, ev.y, target_display, px, py);
        SetCursorPos(px, py);
        inp.type = INPUT_MOUSE;
        if (ev.button == 1) inp.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        else if (ev.button == 2) inp.mi.dwFlags = MOUSEEVENTF_RIGHTDOWN;
        else if (ev.button == 3) inp.mi.dwFlags = MOUSEEVENTF_MIDDLEDOWN;
        else return;
        SendInput(1, &inp, sizeof(INPUT));
        break;
    }
    case INPUT_MOUSE_UP: {
        int px = 0, py = 0;
        MapNormalizedToPixel(ev.x, ev.y, target_display, px, py);
        SetCursorPos(px, py);
        inp.type = INPUT_MOUSE;
        if (ev.button == 1) inp.mi.dwFlags = MOUSEEVENTF_LEFTUP;
        else if (ev.button == 2) inp.mi.dwFlags = MOUSEEVENTF_RIGHTUP;
        else if (ev.button == 3) inp.mi.dwFlags = MOUSEEVENTF_MIDDLEUP;
        else return;
        SendInput(1, &inp, sizeof(INPUT));
        break;
    }
    case INPUT_MOUSE_WHEEL: {
        inp.type = INPUT_MOUSE;
        inp.mi.mouseData = static_cast<DWORD>(static_cast<int32_t>(ev.wheel_delta));
        inp.mi.dwFlags = MOUSEEVENTF_WHEEL;
        SendInput(1, &inp, sizeof(INPUT));
        break;
    }
    case INPUT_KEY_DOWN:
    case INPUT_KEY_UP: {
        inp.type = INPUT_KEYBOARD;
        inp.ki.wVk = static_cast<WORD>(ev.vk_code);
        inp.ki.wScan = static_cast<WORD>(ev.scan_code ? ev.scan_code : MapVirtualKeyW(ev.vk_code, MAPVK_VK_TO_VSC));
        inp.ki.dwFlags = (ev.event_type == INPUT_KEY_UP) ? KEYEVENTF_KEYUP : 0;
        if (ev.flags & 0x01) inp.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        SendInput(1, &inp, sizeof(INPUT));
        break;
    }
    case INPUT_SECURE_ATTENTION: // the service did not take it
    case INPUT_SPECIAL_CAD: {
        INPUT seq[6]{};
        WORD keys[3] = {VK_CONTROL, VK_SHIFT, VK_ESCAPE};
        for (int i = 0; i < 3; ++i) {
            seq[i].type = INPUT_KEYBOARD;
            seq[i].ki.wVk = keys[i];
        }
        for (int i = 0; i < 3; ++i) {
            seq[3 + i].type = INPUT_KEYBOARD;
            seq[3 + i].ki.wVk = keys[2 - i];
            seq[3 + i].ki.dwFlags = KEYEVENTF_KEYUP;
        }
        SendInput(6, seq, sizeof(INPUT));
        break;
    }
    default:
        break;
    }
}

void InputInjector::ReleaseAll() {
    if (SecureDesktopLink::Instance().Send(SEC_RELEASE_ALL)) return;
    INPUT rel[7]{};
    int n = 0;
    if (GetAsyncKeyState(VK_LBUTTON) & 0x8000) {
        rel[n].type = INPUT_MOUSE; rel[n].mi.dwFlags = MOUSEEVENTF_LEFTUP; ++n;
    }
    if (GetAsyncKeyState(VK_RBUTTON) & 0x8000) {
        rel[n].type = INPUT_MOUSE; rel[n].mi.dwFlags = MOUSEEVENTF_RIGHTUP; ++n;
    }
    if (GetAsyncKeyState(VK_MBUTTON) & 0x8000) {
        rel[n].type = INPUT_MOUSE; rel[n].mi.dwFlags = MOUSEEVENTF_MIDDLEUP; ++n;
    }
    WORD mods[4] = {VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN};
    for (WORD vk : mods) {
        if (GetAsyncKeyState(vk) & 0x8000) {
            rel[n].type = INPUT_KEYBOARD;
            rel[n].ki.wVk = vk;
            rel[n].ki.dwFlags = KEYEVENTF_KEYUP;
            ++n;
        }
    }
    if (n > 0) SendInput(static_cast<UINT>(n), rel, sizeof(INPUT));
}

} // namespace openremote
