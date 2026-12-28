#include "mac_capturer.h"

#import <CoreGraphics/CoreGraphics.h>
#import <CoreFoundation/CoreFoundation.h>

#include <chrono>
#include <cstring>

namespace uuremote {

namespace {
uint64_t NowUs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
} // namespace

MacScreenCapturer::MacScreenCapturer() = default;
MacScreenCapturer::~MacScreenCapturer() { Shutdown(); }

bool MacScreenCapturer::Initialize(int output_index) {
    CGDirectDisplayID displays[8]{};
    uint32_t count = 0;
    CGGetActiveDisplayList(8, displays, &count);
    if (count > 0 && output_index >= 0 && static_cast<uint32_t>(output_index) < count) {
        display_id_ = displays[output_index];
    } else {
        display_id_ = CGMainDisplayID();
    }

    // Request screen capture access prompt if not yet granted
    if (!CGPreflightScreenCaptureAccess()) {
        CGRequestScreenCaptureAccess();
    }

    CGImageRef probe = CGDisplayCreateImage(display_id_);
    if (probe) {
        width_ = static_cast<uint32_t>(CGImageGetWidth(probe));
        height_ = static_cast<uint32_t>(CGImageGetHeight(probe));
        CGImageRelease(probe);
    } else {
        width_ = static_cast<uint32_t>(CGDisplayPixelsWide(display_id_));
        height_ = static_cast<uint32_t>(CGDisplayPixelsHigh(display_id_));
    }
    return (width_ > 0 && height_ > 0);
}

void MacScreenCapturer::Shutdown() {
    width_ = 0;
    height_ = 0;
}

bool MacScreenCapturer::Capture(CapturedFrame& out_frame, int /*timeout_ms*/, bool /*force_frame*/) {
    if (display_id_ == 0) display_id_ = CGMainDisplayID();
    CGImageRef img = CGDisplayCreateImage(display_id_);
    if (!img) return false;

    uint32_t w = static_cast<uint32_t>(CGImageGetWidth(img));
    uint32_t h = static_cast<uint32_t>(CGImageGetHeight(img));
    if (w == 0 || h == 0) {
        CGImageRelease(img);
        return false;
    }

    width_ = w;
    height_ = h;
    out_frame.width = w;
    out_frame.height = h;
    out_frame.stride = w * 4;
    out_frame.capture_ts_us = NowUs();
    out_frame.changed = true;
    out_frame.bgra.resize(static_cast<size_t>(w) * h * 4);

    // Fast path if CGImage is already 32-bit BGRA (premultiplied first, little endian)
    CGBitmapInfo bi = CGImageGetBitmapInfo(img);
    bool is_bgra = (CGImageGetBitsPerPixel(img) == 32) &&
                   ((bi & kCGBitmapByteOrderMask) == kCGBitmapByteOrder32Little) &&
                   (((bi & kCGBitmapAlphaInfoMask) == kCGImageAlphaPremultipliedFirst) ||
                    ((bi & kCGBitmapAlphaInfoMask) == kCGImageAlphaNoneSkipFirst));

    if (is_bgra) {
        CFDataRef raw = CGDataProviderCopyData(CGImageGetDataProvider(img));
        if (raw) {
            const uint8_t* src = CFDataGetBytePtr(raw);
            size_t src_stride = CGImageGetBytesPerRow(img);
            size_t row_bytes = static_cast<size_t>(w) * 4;
            size_t total_raw = static_cast<size_t>(CFDataGetLength(raw));
            if (src && total_raw >= src_stride * h) {
                for (uint32_t y = 0; y < h; ++y) {
                    std::memcpy(out_frame.bgra.data() + y * row_bytes, src + y * src_stride, row_bytes);
                }
            }
            CFRelease(raw);
            CGImageRelease(img);
            return true;
        }
    }

    // Universal fallback: render into BGRA32 CGBitmapContext
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(
        out_frame.bgra.data(), w, h, 8, w * 4, cs,
        kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
    if (ctx) {
        CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), img);
        CGContextRelease(ctx);
    }
    CGColorSpaceRelease(cs);
    CGImageRelease(img);
    return ctx != nullptr;
}

} // namespace uuremote
