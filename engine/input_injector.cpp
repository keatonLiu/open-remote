#include "input_injector.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace uuremote {

void InputInjector::Inject(const InputEventPayload& ev) {
    INPUT inp{};

    switch (ev.event_type) {
    case INPUT_MOUSE_MOVE: {
        inp.type = INPUT_MOUSE;
        inp.mi.dx = static_cast<LONG>(ev.x);
        inp.mi.dy = static_cast<LONG>(ev.y);
        inp.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        SendInput(1, &inp, sizeof(INPUT));
        break;
    }
    case INPUT_MOUSE_DOWN: {
        inp.type = INPUT_MOUSE;
        inp.mi.dx = static_cast<LONG>(ev.x);
        inp.mi.dy = static_cast<LONG>(ev.y);
        inp.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        if (ev.button == 1) inp.mi.dwFlags |= MOUSEEVENTF_LEFTDOWN;
        else if (ev.button == 2) inp.mi.dwFlags |= MOUSEEVENTF_RIGHTDOWN;
        else if (ev.button == 3) inp.mi.dwFlags |= MOUSEEVENTF_MIDDLEDOWN;
        SendInput(1, &inp, sizeof(INPUT));
        break;
    }
    case INPUT_MOUSE_UP: {
        inp.type = INPUT_MOUSE;
        inp.mi.dx = static_cast<LONG>(ev.x);
        inp.mi.dy = static_cast<LONG>(ev.y);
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
        // Trigger Task Manager via Ctrl+Shift+Esc (safe user-mode equivalent of CAD shortcut)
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

} // namespace uuremote
