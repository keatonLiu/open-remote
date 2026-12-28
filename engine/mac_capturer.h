#pragma once

#include <cstdint>
#include <vector>

#include "privacy_screen.h"

namespace openremote {

struct CapturedFrame {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0; // bytes per row (BGRA32)
    uint64_t capture_ts_us = 0;
    bool changed = false;
    std::vector<uint8_t> bgra;
};

// macOS native multi-display capturer using ScreenCaptureKit (SCStream):
// - Hardware CGDirectDisplayID is the single immutable identity for every display.
// - Pre-warms one dedicated SCStream per physical/virtual display (60 FPS active, 2 FPS idle)
//   for instant ~0ms tab switching with zero cross-display frame bleed.
// - Listens to CGDisplayRegisterReconfigurationCallback for hot-plug / resolution / wake changes.
class MacScreenCapturer {
public:
    MacScreenCapturer();
    ~MacScreenCapturer();

    bool Initialize(int output_index = 0);
    bool SwitchOutput(int output_index);
    bool SwitchOutputById(uint32_t display_id, int fallback_index = 0);
    void SetMaxCaptureSize(uint32_t max_w, uint32_t max_h);
    void RefreshPrivacyFilter();
    bool ConsumeTopologyChanged();
    void Shutdown();

    bool Capture(CapturedFrame& out_frame, int timeout_ms = 16, bool force_frame = false);

    std::vector<DisplayRect> EnumerateDisplays() const;
    DisplayRect ActiveDisplayRect() const { return active_rect_; }
    int ActiveOutputIndex() const { return output_index_; }
    uint32_t ActiveDisplayId() const { return active_rect_.display_id; }
    uint32_t Width() const { return width_; }
    uint32_t Height() const { return height_; }
    bool UsingDxgi() const { return false; }

private:
    struct Impl;
    Impl* impl_ = nullptr;
    int output_index_ = 0;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    DisplayRect active_rect_{};
};

} // namespace openremote
