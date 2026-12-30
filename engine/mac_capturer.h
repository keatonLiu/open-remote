#pragma once

#include "capture_size.h"
#include <cstdint>
#include <memory>
#include <vector>

#include "privacy_screen.h"

namespace openremote {

struct CapturedFrame {
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t capture_ts_us = 0;
    bool changed = false;
    uint64_t source_seq = 0; // frames delivered by the system so far (0 = unknown)
    std::shared_ptr<void> native; // retained CVPixelBufferRef (NV12), straight from ScreenCaptureKit without a copy

    bool Empty() const { return !native; }
    void Clear() { native.reset(); }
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
    void SetPictureLimits(const PictureLimits& limits);
    void RefreshPrivacyFilter();
    bool ConsumeTopologyChanged();
    void Shutdown();

    // Main thread, before the stream thread starts: asks for permission and registers the display observer.
    void PrepareSession();
    // Re-reads the display list and restarts the stream (preferred id, else the previous display, else primary).
    bool Recover(uint32_t preferred_display_id = 0);
    // True when there is no stream, it stopped with an error, or it never delivered a first frame.
    bool NeedsRecovery() const;
    // Thread-safe: restart the stream on the next ConsumeTopologyChanged(), e.g. after the displays woke up.
    void RequestRestart();
    static bool IsDisplayUnavailable(); // no active display, or the main display is asleep
    static bool HasPermission();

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
