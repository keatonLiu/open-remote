// Real VideoToolbox encoder on moving, then still 4K content: frames must stay small while the picture changes,
// and repeated passes over the still picture must sharpen it.
#import <CoreVideo/CoreVideo.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "mac_h264_codec.h"

using namespace openremote;

namespace {

constexpr uint32_t kW = 3840, kH = 2160;

// Text-like picture: rows of random dark strokes on white; every seed is a different page
void Draw(CVPixelBufferRef pb, uint32_t seed, std::vector<uint8_t>& luma) {
    luma.assign(static_cast<size_t>(kW) * kH, 245);
    uint32_t s = seed * 2654435761u + 1;
    auto rnd = [&]() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; };
    for (uint32_t row = 20; row + 24 < kH; row += 36) {
        for (uint32_t x = 40; x + 16 < kW * 2 / 3; x += 14) {
            if (rnd() % 6 == 0) continue; // space
            const uint32_t bits = rnd();
            for (uint32_t y = 0; y < 20; ++y)
                for (uint32_t i = 0; i < 10; ++i)
                    if ((bits >> ((y / 4) * 5 + i / 2)) & 1) luma[static_cast<size_t>(row + y) * kW + x + i] = 25;
        }
    }
    CVPixelBufferLockBaseAddress(pb, 0);
    auto* y = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
    auto* uv = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
    for (uint32_t r = 0; r < kH; ++r)
        std::memcpy(y + r * CVPixelBufferGetBytesPerRowOfPlane(pb, 0), &luma[static_cast<size_t>(r) * kW], kW);
    for (uint32_t r = 0; r < kH / 2; ++r) std::memset(uv + r * CVPixelBufferGetBytesPerRowOfPlane(pb, 1), 128, kW);
    CVPixelBufferUnlockBaseAddress(pb, 0);
}

double Psnr(const std::vector<uint8_t>& luma, const std::vector<uint8_t>& bgra) {
    double err = 0;
    for (size_t i = 0; i < luma.size(); ++i) {
        const double d = static_cast<double>(luma[i]) - bgra[i * 4 + 1];
        err += d * d;
    }
    err /= luma.size();
    return err < 1e-6 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / err);
}

bool Run(uint8_t codec, uint32_t kbps) {
    MacH264Encoder enc;
    MacH264Decoder dec;
    if (!enc.Initialize(kW, kH, 60, kbps, codec) || !dec.Initialize(kW, kH, enc.CodecType())) {
        std::printf("FAIL encoder/decoder init codec=%u\n", codec);
        return false;
    }
    NSDictionary* attrs = @{(id)kCVPixelBufferIOSurfacePropertiesKey : @{}};
    CVPixelBufferRef pb = nullptr;
    CVPixelBufferCreate(nullptr, kW, kH, kCVPixelFormatType_420YpCbCr8BiPlanarFullRange,
                        (__bridge CFDictionaryRef)attrs, &pb);
    if (!pb) return false;

    std::vector<uint8_t> luma, out, bgra;
    uint32_t w = 0, h = 0;
    size_t motion_bytes = 0, max_motion = 0, first_kf = 0, last_size = 0;
    double enc_ms = 0;
    int skipped = 0, motion_frames = 0;
    bool decoded = false;
    auto encode = [&](bool idr) {
        bool kf = false;
        auto t0 = std::chrono::steady_clock::now();
        bool ok = enc.EncodePixelBuffer(pb, idr, out, kf);
        enc_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (!ok) { skipped++; return false; }
        decoded = dec.DecodeAnnexB(out.data(), out.size(), bgra, w, h, kf, true);
        return true;
    };
    double enc_sum = 0;
    for (int i = 0; i < 45; ++i) {
        Draw(pb, 1 + i / 2, luma); // a completely new page every second frame
        if (!encode(i == 0)) continue;
        if (i == 0) { first_kf = out.size(); continue; }
        motion_frames++;
        motion_bytes += out.size();
        max_motion = std::max(max_motion, out.size());
        enc_sum += enc_ms;
    }
    if (!decoded || w != kW || h != kH) { std::printf("FAIL nothing decoded codec=%u\n", codec); return false; }
    const double soft = Psnr(luma, bgra);
    int passes = 0;
    for (; passes < 14; ++passes) if (encode(false)) last_size = out.size();
    const double sharp = Psnr(luma, bgra);
    CVPixelBufferRelease(pb);

    const double motion_kbps = motion_frames ? motion_bytes * 8.0 * 60 / motion_frames / 1000 : 0;
    const bool ok = motion_frames >= 20 && motion_kbps < kbps * 2.0 && sharp > soft + 1.0;
    std::printf("%s codec=%u llrc=%d target=%u kbps: motion %.0f kbps (at 60 fps) largest=%zu KB keyframe=%zu KB "
                "encode=%.1f ms skipped=%d | sharpness %.1f dB -> %.1f dB after %d passes, last pass %zu KB\n",
                ok ? "ok  " : "FAIL", enc.CodecType(), enc.LowLatencyRateControl(), kbps, motion_kbps,
                max_motion / 1024, first_kf / 1024, motion_frames ? enc_sum / motion_frames : 0, skipped, soft, sharp,
                passes, last_size / 1024);
    return ok;
}

} // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    bool ok = true;
    for (uint8_t codec : {uint8_t(2), uint8_t(1)})
        for (uint32_t kbps : {10000u, 30000u}) ok = Run(codec, kbps) && ok;
    return ok ? 0 : 1;
}
