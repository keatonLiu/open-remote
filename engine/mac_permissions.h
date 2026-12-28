#pragma once

namespace openremote {

// macOS permission check & System Settings deep-link helpers (no-op returning true on non-macOS)
bool HasMacScreenRecordingPermission();
bool HasMacAccessibilityPermission();
void RequestMacScreenRecordingPermission();
void RequestMacAccessibilityPermission();
void ResetMacStaleTccPermissions();

} // namespace openremote
