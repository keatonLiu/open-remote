#pragma once

#include <atomic>
#include <cstdint>
#include <string>

namespace openremote {

struct DisplayRect {
    int32_t left = 0;
    int32_t top = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    bool is_primary = false;
    uint32_t display_id = 0; // Hardware display ID (CGDirectDisplayID on macOS, stable monitor ID on Windows)
    std::string name;        // Hardware display model name (UTF-8)
};

// Privacy Screen controller:
// Covers physical displays with a black anti-peep overlay that is excluded from
// screen capture (WDA_EXCLUDEFROMCAPTURE on Windows / SCContentFilter on macOS)
// and click-through so the remote viewer continues controlling the real desktop.
class PrivacyScreenController {
public:
    PrivacyScreenController();
    ~PrivacyScreenController();

    bool SetEnabled(bool enable);
    bool IsEnabled() const { return enabled_.load(); }
    bool IsSupported() const { return supported_; }

private:
    struct Impl;
    Impl* impl_ = nullptr;
    std::atomic<bool> enabled_{false};
    bool supported_ = true;
};

} // namespace openremote
