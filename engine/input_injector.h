#pragma once

#include "privacy_screen.h"
#include "protocol.h"

namespace openremote {

class InputInjector {
public:
    // Maps normalized [0..65535] mouse coordinates to target_display (if width/height > 0)
    // or falls back to primary virtual desktop.
    static void Inject(const InputEventPayload& ev, const DisplayRect& target_display = {});

    // Safely releases any held mouse buttons or modifier keys (on disconnect or display switch).
    static void ReleaseAll();

    // Activates the front-most application window on target_display without clicking anything, so the keyboard
    // follows a display switch. Does nothing when that display shows no window.
    static void FocusDisplay(const DisplayRect& target_display);
};

} // namespace openremote
