#pragma once

#include <cstdint>
#include <vector>

namespace uuremote {

struct CapturedFrame {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0; // bytes per row (BGRA32)
    uint64_t capture_ts_us = 0;
    bool changed = false;
    std::vector<uint8_t> bgra;
};

// macOS native screen capturer using CoreGraphics (CGDisplayCreateImage).
// Requires "Screen Recording" permission in macOS System Settings -> Privacy & Security.
class MacScreenCapturer {
public:
    MacScreenCapturer();
    ~MacScreenCapturer();

    bool Initialize(int output_index = 0);
    void Shutdown();

    bool Capture(CapturedFrame& out_frame, int timeout_ms = 16, bool force_frame = false);

    uint32_t Width() const { return width_; }
    uint32_t Height() const { return height_; }
    bool UsingDxgi() const { return false; }

private:
    struct Impl;
    Impl* impl_ = nullptr;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
};

} // namespace uuremote
