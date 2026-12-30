#include "input_injector.h"
#include "logger.h"

#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#import <IOKit/hidsystem/IOLLEvent.h>

#include <chrono>
#include <algorithm>
#include <cmath>
#include <mutex>

#include <dispatch/dispatch.h>
#include <unistd.h>

namespace openremote {

namespace {

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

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
    // Full Numpad keys (VK_NUMPAD0..9, *, +, -, ., /, NumLock)
    case 0x60: return kVK_ANSI_Keypad0;
    case 0x61: return kVK_ANSI_Keypad1;
    case 0x62: return kVK_ANSI_Keypad2;
    case 0x63: return kVK_ANSI_Keypad3;
    case 0x64: return kVK_ANSI_Keypad4;
    case 0x65: return kVK_ANSI_Keypad5;
    case 0x66: return kVK_ANSI_Keypad6;
    case 0x67: return kVK_ANSI_Keypad7;
    case 0x68: return kVK_ANSI_Keypad8;
    case 0x69: return kVK_ANSI_Keypad9;
    case 0x6A: return kVK_ANSI_KeypadMultiply;
    case 0x6B: return kVK_ANSI_KeypadPlus;
    case 0x6D: return kVK_ANSI_KeypadMinus;
    case 0x6E: return kVK_ANSI_KeypadDecimal;
    case 0x6F: return kVK_ANSI_KeypadDivide;
    case 0x90: return kVK_ANSI_KeypadClear;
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

bool IsMacKeypadKey(int mac_kc) {
    switch (mac_kc) {
    case kVK_ANSI_Keypad0:
    case kVK_ANSI_Keypad1:
    case kVK_ANSI_Keypad2:
    case kVK_ANSI_Keypad3:
    case kVK_ANSI_Keypad4:
    case kVK_ANSI_Keypad5:
    case kVK_ANSI_Keypad6:
    case kVK_ANSI_Keypad7:
    case kVK_ANSI_Keypad8:
    case kVK_ANSI_Keypad9:
    case kVK_ANSI_KeypadDecimal:
    case kVK_ANSI_KeypadMultiply:
    case kVK_ANSI_KeypadPlus:
    case kVK_ANSI_KeypadClear:
    case kVK_ANSI_KeypadDivide:
    case kVK_ANSI_KeypadEnter:
    case kVK_ANSI_KeypadMinus:
    case kVK_ANSI_KeypadEquals:
        return true;
    default:
        return false;
    }
}

bool IsMacArrowOrNavKey(int mac_kc) {
    switch (mac_kc) {
    case kVK_LeftArrow:
    case kVK_RightArrow:
    case kVK_UpArrow:
    case kVK_DownArrow:
    case kVK_Home:
    case kVK_End:
    case kVK_PageUp:
    case kVK_PageDown:
    case kVK_ForwardDelete:
        return true;
    default:
        return false;
    }
}

struct ModState {
    bool l_shift = false;
    bool r_shift = false;
    bool l_ctrl  = false;
    bool r_ctrl  = false;
    bool l_alt   = false;
    bool r_alt   = false;
    bool l_cmd   = false;
    bool r_cmd   = false;

    bool SetFromMacKey(int mac_kc, bool down) {
        switch (mac_kc) {
        case kVK_Shift:        l_shift = down; return true;
        case kVK_RightShift:   r_shift = down; return true;
        case kVK_Control:      l_ctrl  = down; return true;
        case kVK_RightControl: r_ctrl  = down; return true;
        case kVK_Option:       l_alt   = down; return true;
        case kVK_RightOption:  r_alt   = down; return true;
        case kVK_Command:      l_cmd   = down; return true;
        case kVK_RightCommand: r_cmd   = down; return true;
        default:               return false;
        }
    }

    CGEventFlags Flags() const {
        CGEventFlags f = kCGEventFlagMaskNonCoalesced;
        if (l_shift || r_shift) {
            f |= kCGEventFlagMaskShift;
            if (l_shift) f |= NX_DEVICELSHIFTKEYMASK;
            if (r_shift) f |= NX_DEVICERSHIFTKEYMASK;
        }
        if (l_ctrl || r_ctrl) {
            f |= kCGEventFlagMaskControl;
            if (l_ctrl) f |= NX_DEVICELCTLKEYMASK;
            if (r_ctrl) f |= NX_DEVICERCTLKEYMASK;
        }
        if (l_alt || r_alt) {
            f |= kCGEventFlagMaskAlternate;
            if (l_alt) f |= NX_DEVICELALTKEYMASK;
            if (r_alt) f |= NX_DEVICERALTKEYMASK;
        }
        if (l_cmd || r_cmd) {
            f |= kCGEventFlagMaskCommand;
            if (l_cmd) f |= NX_DEVICELCMDKEYMASK;
            if (r_cmd) f |= NX_DEVICERCMDKEYMASK;
        }
        return f;
    }

    bool AnyHeld() const {
        return l_shift || r_shift || l_ctrl || r_ctrl || l_alt || r_alt || l_cmd || r_cmd;
    }
};

CGPoint NormalizedToMacPoint(uint16_t nx, uint16_t ny, const DisplayRect& target) {
    if (target.width > 0 && target.height > 0) {
        double px = static_cast<double>(target.left) + (static_cast<double>(nx) / 65535.0) * static_cast<double>(target.width - 1);
        double py = static_cast<double>(target.top)  + (static_cast<double>(ny) / 65535.0) * static_cast<double>(target.height - 1);
        // MouseEdgePointCompensator: inset 1pt inside display bounds so macOS WindowServer
        // never misroutes clicks/drags along the seam of two adjacent displays onto the neighbor!
        if (target.width > 4 && target.height > 4) {
            double min_x = static_cast<double>(target.left) + 1.0;
            double max_x = static_cast<double>(target.left) + static_cast<double>(target.width) - 1.0;
            double min_y = static_cast<double>(target.top) + 1.0;
            double max_y = static_cast<double>(target.top) + static_cast<double>(target.height) - 1.0;
            if (px < min_x) px = min_x;
            if (px > max_x) px = max_x;
            if (py < min_y) py = min_y;
            if (py > max_y) py = max_y;
        }
        return CGPointMake(px, py);
    }
    CGRect bounds = CGDisplayBounds(CGMainDisplayID());
    double px = bounds.origin.x + (static_cast<double>(nx) / 65535.0) * (bounds.size.width - 1.0);
    double py = bounds.origin.y + (static_cast<double>(ny) / 65535.0) * (bounds.size.height - 1.0);
    return CGPointMake(px, py);
}

struct MacInputState {
    std::mutex mtx;
    CGEventSourceRef source = nullptr;
    bool left_down = false;
    bool right_down = false;
    bool middle_down = false;
    bool has_last_pt = false;
    CGPoint last_pt = CGPointMake(0, 0);
    int64_t last_down_ms = 0;
    uint8_t last_down_btn = 0;
    CGPoint last_down_pt = CGPointMake(0, 0);
    int64_t click_state = 1;
    ModState mods;

    CGEventSourceRef EnsureSource() {
        if (!source) {
            // Use Private state so local physical macOS modifier keys never clobber our synthetic flags!
            source = CGEventSourceCreate(kCGEventSourceStatePrivate);
            if (!source) {
                source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
            }
        }
        return source;
    }
};

MacInputState& State() {
    static MacInputState s;
    return s;
}

bool AxWindowMatches(AXUIElementRef win, const CGRect& want) {
    CFTypeRef pos_v = nullptr, size_v = nullptr;
    CGPoint pos = CGPointZero;
    CGSize size = CGSizeZero;
    bool ok = AXUIElementCopyAttributeValue(win, kAXPositionAttribute, &pos_v) == kAXErrorSuccess &&
              AXUIElementCopyAttributeValue(win, kAXSizeAttribute, &size_v) == kAXErrorSuccess &&
              AXValueGetValue(static_cast<AXValueRef>(pos_v), static_cast<AXValueType>(kAXValueCGPointType), &pos) &&
              AXValueGetValue(static_cast<AXValueRef>(size_v), static_cast<AXValueType>(kAXValueCGSizeType), &size);
    if (pos_v) CFRelease(pos_v);
    if (size_v) CFRelease(size_v);
    return ok && std::fabs(pos.x - want.origin.x) < 3 && std::fabs(pos.y - want.origin.y) < 3 &&
           std::fabs(size.width - want.size.width) < 3 && std::fabs(size.height - want.size.height) < 3;
}

// Front-most normal window that lies mostly on the given display
bool FindFrontWindowOn(const CGRect& display, pid_t& out_pid, CGRect& out_bounds) {
    CFArrayRef list = CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
    if (!list) return false;
    bool found = false;
    for (CFIndex i = 0; i < CFArrayGetCount(list) && !found; ++i) { // front-to-back order
        auto info = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(list, i));
        int layer = -1, pid = 0;
        double alpha = 1.0;
        CGRect b = CGRectZero;
        auto layer_n = static_cast<CFNumberRef>(CFDictionaryGetValue(info, kCGWindowLayer));
        auto pid_n = static_cast<CFNumberRef>(CFDictionaryGetValue(info, kCGWindowOwnerPID));
        auto alpha_n = static_cast<CFNumberRef>(CFDictionaryGetValue(info, kCGWindowAlpha));
        auto bounds_d = static_cast<CFDictionaryRef>(CFDictionaryGetValue(info, kCGWindowBounds));
        if (!layer_n || !pid_n || !bounds_d) continue;
        CFNumberGetValue(layer_n, kCFNumberIntType, &layer);
        CFNumberGetValue(pid_n, kCFNumberIntType, &pid);
        if (alpha_n) CFNumberGetValue(alpha_n, kCFNumberDoubleType, &alpha);
        if (layer != 0 || pid == getpid() || alpha < 0.05) continue;
        if (!CGRectMakeWithDictionaryRepresentation(bounds_d, &b)) continue;
        if (b.size.width < 60 || b.size.height < 40) continue;
        CGRect on = CGRectIntersection(b, display);
        if (CGRectIsNull(on) || on.size.width * on.size.height < 0.5 * b.size.width * b.size.height) continue;
        out_pid = static_cast<pid_t>(pid);
        out_bounds = b;
        found = true;
    }
    CFRelease(list);
    return found;
}

void FocusFrontWindowOn(const CGRect& display) {
    pid_t pid = 0;
    CGRect bounds = CGRectZero;
    if (!FindFrontWindowOn(display, pid, bounds)) {
        Logf("MacInput", "FocusDisplay: no window on that display");
        return;
    }
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    if (!app) return;
    AXUIElementSetMessagingTimeout(app, 0.5f); // a hung app must not hold up later switches
    // Pick the exact window first: the app may have others on the previous display
    bool raised = false;
    CFTypeRef wins = nullptr;
    if (AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, &wins) == kAXErrorSuccess && wins) {
        auto arr = static_cast<CFArrayRef>(wins);
        for (CFIndex i = 0; i < CFArrayGetCount(arr); ++i) {
            auto win = static_cast<AXUIElementRef>(CFArrayGetValueAtIndex(arr, i));
            if (!AxWindowMatches(win, bounds)) continue;
            AXUIElementSetAttributeValue(win, kAXMainAttribute, kCFBooleanTrue);
            raised = AXUIElementPerformAction(win, kAXRaiseAction) == kAXErrorSuccess;
            break;
        }
    }
    if (wins) CFRelease(wins);
    AXError err = AXUIElementSetAttributeValue(app, kAXFrontmostAttribute, kCFBooleanTrue);
    Logf("MacInput", "FocusDisplay: pid=%d raised=%d frontmost err=%d", static_cast<int>(pid), raised ? 1 : 0,
         static_cast<int>(err));
    CFRelease(app);
}

} // namespace

void InputInjector::FocusDisplay(const DisplayRect& target) {
    if (target.width == 0 || target.height == 0) return;
    CGRect display = CGRectMake(target.left, target.top, target.width, target.height);
    // Accessibility calls wait on the other app, so keep them off the video thread; serial = last switch wins
    static dispatch_queue_t queue = dispatch_queue_create("openremote.focus", DISPATCH_QUEUE_SERIAL);
    dispatch_async(queue, ^{ FocusFrontWindowOn(display); });
}

void InputInjector::Inject(const InputEventPayload& ev, const DisplayRect& target_display) {
    auto& st = State();
    std::lock_guard<std::mutex> lk(st.mtx);
    CGEventSourceRef src = st.EnsureSource();

    switch (ev.event_type) {
    case INPUT_MOUSE_MOVE: {
        CGPoint pt = NormalizedToMacPoint(ev.x, ev.y, target_display);
        double dx = st.has_last_pt ? (pt.x - st.last_pt.x) : 0.0;
        double dy = st.has_last_pt ? (pt.y - st.last_pt.y) : 0.0;
        st.last_pt = pt;
        st.has_last_pt = true;

        // CRITICAL for macOS WindowServer: while a mouse button is held, MUST post *MouseDragged
        // (never kCGEventMouseMoved), otherwise macOS refuses to drag window titlebars, tabs, or text!
        CGEventType type = kCGEventMouseMoved;
        CGMouseButton btn = kCGMouseButtonLeft;
        if (st.left_down) {
            type = kCGEventLeftMouseDragged;
            btn = kCGMouseButtonLeft;
        } else if (st.right_down) {
            type = kCGEventRightMouseDragged;
            btn = kCGMouseButtonRight;
        } else if (st.middle_down) {
            type = kCGEventOtherMouseDragged;
            btn = kCGMouseButtonCenter;
        }

        CGEventRef e = CGEventCreateMouseEvent(src, type, pt, btn);
        if (e) {
            CGEventSetDoubleValueField(e, kCGMouseEventDeltaX, dx);
            CGEventSetDoubleValueField(e, kCGMouseEventDeltaY, dy);
            if (st.left_down || st.right_down || st.middle_down) {
                CGEventSetIntegerValueField(e, kCGMouseEventClickState, st.click_state);
            }
            if (st.mods.AnyHeld()) {
                CGEventSetFlags(e, st.mods.Flags());
            }
            CGEventPost(kCGHIDEventTap, e);
            CFRelease(e);
        }
        break;
    }
    case INPUT_MOUSE_DOWN: {
        CGPoint pt = NormalizedToMacPoint(ev.x, ev.y, target_display);
        Logf("MacInput", "MouseDown btn=%u norm=(%u,%u) targetRect=(%d,%d,%ux%u) -> macPt=(%.1f,%.1f)",
             ev.button, ev.x, ev.y, target_display.left, target_display.top,
             target_display.width, target_display.height, pt.x, pt.y);

        // Move cursor onto target first so hover-activated macOS controls (traffic-light minimize/close buttons!)
        // enter hover state cleanly before MouseDown arrives.
        if (!st.has_last_pt || std::fabs(pt.x - st.last_pt.x) > 1.0 || std::fabs(pt.y - st.last_pt.y) > 1.0) {
            CGEventRef mv = CGEventCreateMouseEvent(src, kCGEventMouseMoved, pt, kCGMouseButtonLeft);
            if (mv) {
                CGEventPost(kCGHIDEventTap, mv);
                CFRelease(mv);
            }
        }
        st.last_pt = pt;
        st.has_last_pt = true;

        int64_t now = NowMs();
        double dist = std::hypot(pt.x - st.last_down_pt.x, pt.y - st.last_down_pt.y);
        if (ev.button == st.last_down_btn && (now - st.last_down_ms) <= 420 && dist <= 5.0) {
            st.click_state = (st.click_state >= 3) ? 1 : (st.click_state + 1);
        } else {
            st.click_state = 1;
        }
        st.last_down_ms = now;
        st.last_down_btn = ev.button;
        st.last_down_pt = pt;

        CGEventType type = kCGEventLeftMouseDown;
        CGMouseButton btn = kCGMouseButtonLeft;
        int64_t btn_num = 0;
        if (ev.button == 2) {
            type = kCGEventRightMouseDown;
            btn = kCGMouseButtonRight;
            btn_num = 1;
            st.right_down = true;
        } else if (ev.button == 3) {
            type = kCGEventOtherMouseDown;
            btn = kCGMouseButtonCenter;
            btn_num = 2;
            st.middle_down = true;
        } else {
            st.left_down = true;
        }

        CGEventRef e = CGEventCreateMouseEvent(src, type, pt, btn);
        if (e) {
            CGEventSetIntegerValueField(e, kCGMouseEventClickState, st.click_state);
            CGEventSetIntegerValueField(e, kCGMouseEventButtonNumber, btn_num);
            if (st.mods.AnyHeld()) {
                CGEventSetFlags(e, st.mods.Flags());
            }
            CGEventPost(kCGHIDEventTap, e);
            CFRelease(e);
        }
        break;
    }
    case INPUT_MOUSE_UP: {
        CGPoint pt = NormalizedToMacPoint(ev.x, ev.y, target_display);
        st.last_pt = pt;
        st.has_last_pt = true;

        CGEventType type = kCGEventLeftMouseUp;
        CGMouseButton btn = kCGMouseButtonLeft;
        int64_t btn_num = 0;
        if (ev.button == 2) {
            type = kCGEventRightMouseUp;
            btn = kCGMouseButtonRight;
            btn_num = 1;
            st.right_down = false;
        } else if (ev.button == 3) {
            type = kCGEventOtherMouseUp;
            btn = kCGMouseButtonCenter;
            btn_num = 2;
            st.middle_down = false;
        } else {
            st.left_down = false;
        }

        CGEventRef e = CGEventCreateMouseEvent(src, type, pt, btn);
        if (e) {
            CGEventSetIntegerValueField(e, kCGMouseEventClickState, st.click_state);
            CGEventSetIntegerValueField(e, kCGMouseEventButtonNumber, btn_num);
            if (st.mods.AnyHeld()) {
                CGEventSetFlags(e, st.mods.Flags());
            }
            CGEventPost(kCGHIDEventTap, e);
            CFRelease(e);
        }
        break;
    }
    case INPUT_MOUSE_WHEEL: {
        int32_t pixels = static_cast<int32_t>(ev.wheel_delta) / 3;
        if (pixels == 0 && ev.wheel_delta != 0) pixels = (ev.wheel_delta > 0) ? 10 : -10;
        CGEventRef e = CGEventCreateScrollWheelEvent(src, kCGScrollEventUnitPixel, 1, pixels);
        if (e) {
            if (st.has_last_pt) {
                CGEventSetLocation(e, st.last_pt);
            }
            if (st.mods.AnyHeld()) {
                CGEventSetFlags(e, st.mods.Flags());
            }
            CGEventPost(kCGHIDEventTap, e);
            CFRelease(e);
        }
        break;
    }
    case INPUT_KEY_DOWN:
    case INPUT_KEY_UP: {
        int mac_kc = WinVkToMacKeyCode(ev.vk_code);
        if (mac_kc < 0) break;
        bool down = (ev.event_type == INPUT_KEY_DOWN);

        if (st.mods.SetFromMacKey(mac_kc, down)) {
            CGEventFlags flags = st.mods.Flags();
            Logf("MacInput", "ModKey vk=0x%02X mac_kc=%d down=%d flags=0x%llx",
                 ev.vk_code, mac_kc, down ? 1 : 0, static_cast<unsigned long long>(flags));
            CGEventRef e = CGEventCreateKeyboardEvent(src, static_cast<CGKeyCode>(mac_kc), down);
            if (e) {
                CGEventSetType(e, kCGEventFlagsChanged);
                CGEventSetFlags(e, flags);
                CGEventPost(kCGHIDEventTap, e);
                CFRelease(e);
            }
        } else {
            CGEventFlags flags = st.mods.Flags();
            if (IsMacArrowOrNavKey(mac_kc)) {
                flags |= (kCGEventFlagMaskNumericPad | kCGEventFlagMaskSecondaryFn);
            } else if (IsMacKeypadKey(mac_kc)) {
                flags |= kCGEventFlagMaskNumericPad;
            }
            if (st.mods.AnyHeld()) {
                Logf("MacInput", "ComboKey vk=0x%02X mac_kc=%d down=%d flags=0x%llx",
                     ev.vk_code, mac_kc, down ? 1 : 0, static_cast<unsigned long long>(flags));
            }
            CGEventRef e = CGEventCreateKeyboardEvent(src, static_cast<CGKeyCode>(mac_kc), down);
            if (e) {
                CGEventSetFlags(e, flags);
                CGEventPost(kCGHIDEventTap, e);
                CFRelease(e);
            }
        }
        break;
    }
    case INPUT_SECURE_ATTENTION:
    case INPUT_SPECIAL_CAD: {
        CGEventRef down = CGEventCreateKeyboardEvent(src, kVK_Escape, true);
        CGEventRef up = CGEventCreateKeyboardEvent(src, kVK_Escape, false);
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

void InputInjector::ReleaseAll() {
    auto& st = State();
    std::lock_guard<std::mutex> lk(st.mtx);
    CGEventSourceRef src = st.EnsureSource();
    CGPoint pt = st.has_last_pt ? st.last_pt : CGPointMake(0, 0);

    if (st.left_down) {
        if (CGEventRef e = CGEventCreateMouseEvent(src, kCGEventLeftMouseUp, pt, kCGMouseButtonLeft)) {
            CGEventPost(kCGHIDEventTap, e);
            CFRelease(e);
        }
        st.left_down = false;
    }
    if (st.right_down) {
        if (CGEventRef e = CGEventCreateMouseEvent(src, kCGEventRightMouseUp, pt, kCGMouseButtonRight)) {
            CGEventPost(kCGHIDEventTap, e);
            CFRelease(e);
        }
        st.right_down = false;
    }
    if (st.middle_down) {
        if (CGEventRef e = CGEventCreateMouseEvent(src, kCGEventOtherMouseUp, pt, kCGMouseButtonCenter)) {
            CGEventPost(kCGHIDEventTap, e);
            CFRelease(e);
        }
        st.middle_down = false;
    }
    if (st.mods.AnyHeld()) {
        const struct { bool* flag; CGKeyCode kc; } kMods[] = {
            {&st.mods.l_shift, kVK_Shift},
            {&st.mods.r_shift, kVK_RightShift},
            {&st.mods.l_ctrl,  kVK_Control},
            {&st.mods.r_ctrl,  kVK_RightControl},
            {&st.mods.l_alt,   kVK_Option},
            {&st.mods.r_alt,   kVK_RightOption},
            {&st.mods.l_cmd,   kVK_Command},
            {&st.mods.r_cmd,   kVK_RightCommand},
        };
        for (const auto& m : kMods) {
            if (*m.flag) {
                *m.flag = false;
                if (CGEventRef e = CGEventCreateKeyboardEvent(src, m.kc, false)) {
                    CGEventSetType(e, kCGEventFlagsChanged);
                    CGEventSetFlags(e, st.mods.Flags());
                    CGEventPost(kCGHIDEventTap, e);
                    CFRelease(e);
                }
            }
        }
    }
}

} // namespace openremote
