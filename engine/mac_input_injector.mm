#include "input_injector.h"

#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>

namespace openremote {

namespace {

// Map standard Windows VK_* virtual key codes to macOS CGKeyCode (ANSI layout)
int WinVkToMacKeyCode(uint32_t vk) {
    switch (vk) {
    case 0x41: return kVK_ANSI_A; case 0x42: return kVK_ANSI_B; case 0x43: return kVK_ANSI_C;
    case 0x44: return kVK_ANSI_D; case 0x45: return kVK_ANSI_E; case 0x46: return kVK_ANSI_F;
    case 0x47: return kVK_ANSI_G; case 0x48: return kVK_ANSI_H; case 0x49: return kVK_ANSI_I;
    case 0x4A: return kVK_ANSI_J; case 0x4B: return kVK_ANSI_K; case 0x4C: return kVK_ANSI_L;
    case 0x4D: return kVK_ANSI_M; case 0x4E: return kVK_ANSI_N; case 0x4F: return kVK_ANSI_O;
    case 0x50: return kVK_ANSI_P; case 0x51: return kVK_ANSI_Q; case 0x52: return kVK_ANSI_R;
    case 0x53: return kVK_ANSI_S; case 0x54: return kVK_ANSI_T; case 0x55: return kVK_ANSI_U;
    case 0x56: return kVK_ANSI_V; case 0x57: return kVK_ANSI_W; case 0x58: return kVK_ANSI_X;
    case 0x59: return kVK_ANSI_Y; case 0x5A: return kVK_ANSI_Z;
    case 0x30: return kVK_ANSI_0; case 0x31: return kVK_ANSI_1; case 0x32: return kVK_ANSI_2;
    case 0x33: return kVK_ANSI_3; case 0x34: return kVK_ANSI_4; case 0x35: return kVK_ANSI_5;
    case 0x36: return kVK_ANSI_6; case 0x37: return kVK_ANSI_7; case 0x38: return kVK_ANSI_8;
    case 0x39: return kVK_ANSI_9;
    case 0x0D: return kVK_Return;
    case 0x1B: return kVK_Escape;
    case 0x08: return kVK_Delete;
    case 0x09: return kVK_Tab;
    case 0x20: return kVK_Space;
    case 0xBD: return kVK_ANSI_Minus;
    case 0xBB: return kVK_ANSI_Equal;
    case 0xDB: return kVK_ANSI_LeftBracket;
    case 0xDD: return kVK_ANSI_RightBracket;
    case 0xDC: return kVK_ANSI_Backslash;
    case 0xBA: return kVK_ANSI_Semicolon;
    case 0xDE: return kVK_ANSI_Quote;
    case 0xC0: return kVK_ANSI_Grave;
    case 0xBC: return kVK_ANSI_Comma;
    case 0xBE: return kVK_ANSI_Period;
    case 0xBF: return kVK_ANSI_Slash;
    case 0x14: return kVK_CapsLock;
    case 0x70: return kVK_F1;  case 0x71: return kVK_F2;  case 0x72: return kVK_F3;  case 0x73: return kVK_F4;
    case 0x74: return kVK_F5;  case 0x75: return kVK_F6;  case 0x76: return kVK_F7;  case 0x77: return kVK_F8;
    case 0x78: return kVK_F9;  case 0x79: return kVK_F10; case 0x7A: return kVK_F11; case 0x7B: return kVK_F12;
    case 0x2E: return kVK_ForwardDelete;
    case 0x24: return kVK_Home;
    case 0x23: return kVK_End;
    case 0x21: return kVK_PageUp;
    case 0x22: return kVK_PageDown;
    case 0x25: return kVK_LeftArrow;
    case 0x26: return kVK_UpArrow;
    case 0x27: return kVK_RightArrow;
    case 0x28: return kVK_DownArrow;
    case 0x10: case 0xA0: return kVK_Shift;
    case 0xA1: return kVK_RightShift;
    case 0x11: case 0xA2: return kVK_Control;
    case 0xA3: return kVK_RightControl;
    case 0x12: case 0xA4: return kVK_Option;
    case 0xA5: return kVK_RightOption;
    case 0x5B: return kVK_Command;
    case 0x5C: return kVK_RightCommand;
    default: return -1;
    }
}

CGPoint NormalizedToMacPoint(uint16_t nx, uint16_t ny, const DisplayRect& target) {
    if (target.width > 0 && target.height > 0) {
        double px = static_cast<double>(target.left) + (static_cast<double>(nx) / 65535.0) * static_cast<double>(target.width);
        double py = static_cast<double>(target.top)  + (static_cast<double>(ny) / 65535.0) * static_cast<double>(target.height);
        return CGPointMake(px, py);
    }
    CGRect bounds = CGDisplayBounds(CGMainDisplayID());
    double px = bounds.origin.x + (static_cast<double>(nx) / 65535.0) * bounds.size.width;
    double py = bounds.origin.y + (static_cast<double>(ny) / 65535.0) * bounds.size.height;
    return CGPointMake(px, py);
}

} // namespace

void InputInjector::Inject(const InputEventPayload& ev, const DisplayRect& target_display) {
    switch (ev.event_type) {
    case INPUT_MOUSE_MOVE: {
        CGPoint pt = NormalizedToMacPoint(ev.x, ev.y, target_display);
        CGEventRef e = CGEventCreateMouseEvent(nullptr, kCGEventMouseMoved, pt, kCGMouseButtonLeft);
        if (e) { CGEventPost(kCGHIDEventTap, e); CFRelease(e); }
        break;
    }
    case INPUT_MOUSE_DOWN: {
        CGPoint pt = NormalizedToMacPoint(ev.x, ev.y, target_display);
        CGEventType type = kCGEventLeftMouseDown;
        CGMouseButton btn = kCGMouseButtonLeft;
        if (ev.button == 2) { type = kCGEventRightMouseDown; btn = kCGMouseButtonRight; }
        else if (ev.button == 3) { type = kCGEventOtherMouseDown; btn = kCGMouseButtonCenter; }
        CGEventRef e = CGEventCreateMouseEvent(nullptr, type, pt, btn);
        if (e) { CGEventPost(kCGHIDEventTap, e); CFRelease(e); }
        break;
    }
    case INPUT_MOUSE_UP: {
        CGPoint pt = NormalizedToMacPoint(ev.x, ev.y, target_display);
        CGEventType type = kCGEventLeftMouseUp;
        CGMouseButton btn = kCGMouseButtonLeft;
        if (ev.button == 2) { type = kCGEventRightMouseUp; btn = kCGMouseButtonRight; }
        else if (ev.button == 3) { type = kCGEventOtherMouseUp; btn = kCGMouseButtonCenter; }
        CGEventRef e = CGEventCreateMouseEvent(nullptr, type, pt, btn);
        if (e) { CGEventPost(kCGHIDEventTap, e); CFRelease(e); }
        break;
    }
    case INPUT_MOUSE_WHEEL: {
        int32_t lines = static_cast<int32_t>(ev.wheel_delta) / 40;
        if (lines == 0 && ev.wheel_delta != 0) lines = (ev.wheel_delta > 0) ? 1 : -1;
        CGEventRef e = CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitLine, 1, lines);
        if (e) { CGEventPost(kCGHIDEventTap, e); CFRelease(e); }
        break;
    }
    case INPUT_KEY_DOWN:
    case INPUT_KEY_UP: {
        int mac_kc = WinVkToMacKeyCode(ev.vk_code);
        if (mac_kc < 0) break;
        bool down = (ev.event_type == INPUT_KEY_DOWN);
        CGEventRef e = CGEventCreateKeyboardEvent(nullptr, static_cast<CGKeyCode>(mac_kc), down);
        if (e) { CGEventPost(kCGHIDEventTap, e); CFRelease(e); }
        break;
    }
    case INPUT_SPECIAL_CAD: {
        // Trigger macOS Force Quit dialog (Cmd+Option+Esc)
        CGEventRef down = CGEventCreateKeyboardEvent(nullptr, kVK_Escape, true);
        CGEventRef up = CGEventCreateKeyboardEvent(nullptr, kVK_Escape, false);
        if (down && up) {
            CGEventSetFlags(down, kCGEventFlagMaskCommand | kCGEventFlagMaskAlternate);
            CGEventSetFlags(up, kCGEventFlagMaskCommand | kCGEventFlagMaskAlternate);
            CGEventPost(kCGHIDEventTap, down);
            CGEventPost(kCGHIDEventTap, up);
        }
        if (down) CFRelease(down);
        if (up) CFRelease(up);
        break;
    }
    default:
        break;
    }
}

} // namespace openremote
