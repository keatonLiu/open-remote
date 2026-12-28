#include "input_injector.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>

namespace openremote {

namespace {

void MapNormalizedToVirtualDesktop(uint16_t nx, uint16_t ny, const DisplayRect& target, LONG& out_dx, LONG& out_dy) {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);

    if (target.width > 0 && target.height > 0 && vw > 1 && vh > 1) {
        double px = static_cast<double>(target.left) + (static_cast<double>(nx) / 65535.0) * static_cast<double>(target.width - 1);
        double py = static_cast<double>(target.top)  + (static_cast<double>(ny) / 65535.0) * static_cast<double>(target.height - 1);
        double vx_norm = (px - vx) / static_cast<double>(vw - 1);
        double vy_norm = (py - vy) / static_cast<double>(vh - 1);
        vx_norm = std::clamp(vx_norm, 0.0, 1.0);
        vy_norm = std::clamp(vy_norm, 0.0, 1.0);
        out_dx = static_cast<LONG>(vx_norm * 65535.0);
        out_dy = static_cast<LONG>(vy_norm * 65535.0);
    } else {
        out_dx = static_cast<LONG>(nx);
        out_dy = static_cast<LONG>(ny);
    }
}

} // namespace

void InputInjector::Inject(const InputEventPayload& ev, const DisplayRect& target_display) {
    INPUT inp{};

    switch (ev.event_type) {
    case INPUT_MOUSE_MOVE: {
        inp.type = INPUT_MOUSE;
        MapNormalizedToVirtualDesktop(ev.x, ev.y, target_display, inp.mi.dx, inp.mi.dy);
        inp.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        SendInput(1, &inp, sizeof(INPUT));
        break;
    }
    case INPUT_MOUSE_DOWN: {
        inp.type = INPUT_MOUSE;
        MapNormalizedToVirtualDesktop(ev.x, ev.y, target_display, inp.mi.dx, inp.mi.dy);
        inp.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        if (ev.button == 1) inp.mi.dwFlags |= MOUSEEVENTF_LEFTDOWN;
        else if (ev.button == 2) inp.mi.dwFlags |= MOUSEEVENTF_RIGHTDOWN;
        else if (ev.button == 3) inp.mi.dwFlags |= MOUSEEVENTF_MIDDLEDOWN;
        SendInput(1, &inp, sizeof(INPUT));
        break;
    }
    case INPUT_MOUSE_UP: {
        inp.type = INPUT_MOUSE;
        MapNormalizedToVirtualDesktop(ev.x, ev.y, target_display, inp.mi.dx, inp.mi.dy);
        inp.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        if (ev.button == 1) inp.mi.dwFlags |= MOUSEEVENTF_LEFTUP;
        else if (ev.button == 2) inp.mi.dwFlags |= MOUSEEVENTF_RIGHTUP;
        else if (ev.button == 3) inp.mi.dwFlags |= MOUSEEVENTF_MIDDLEUP;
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

} // namespace openremote
