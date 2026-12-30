// Real VideoToolbox encoder on moving, then still 4K content: frames must stay small while the picture changes,
// and repeated passes over the still picture must sharpen it.
#import <CoreVideo/CoreVideo.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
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
    MacH264Encoder full;
    MacH264Decoder dec;
    if (!full.Initialize(kW, kH, 60, kbps, codec) ||
        !dec.Initialize(kW, kH, full.CodecType())) {
        std::printf("FAIL encoder/decoder init codec=%u\n", codec);
        return false;
    }
    MacH264Encoder* enc = &full;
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
        bool ok = enc->EncodePixelBuffer(pb, idr, out, kf);
        enc_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (!ok) { skipped++; return false; }
        decoded = dec.DecodeAnnexB(out.data(), out.size(), bgra, w, h, kf, true);
        return true;
    };
    double enc_sum = 0;
    auto tick = std::chrono::steady_clock::now();
    auto wait = [&](int ms) { tick += std::chrono::milliseconds(ms); std::this_thread::sleep_until(tick); tick = std::max(tick, std::chrono::steady_clock::now()); };
    enc->SetDynamicRate(kbps, 64); // as RemoteHost does while the picture changes, and 88 when it stands still
    for (int i = 0; i < 45; ++i) {
        wait(16);
        Draw(pb, 1 + i / 2, luma); // a completely new page every second frame
        if (!encode(i == 0)) continue;
        if (i == 0) { first_kf = out.size(); continue; }
        motion_frames++;
        motion_bytes += out.size();
        max_motion = std::max(max_motion, out.size());
        enc_sum += enc_ms;
    }
    if (!decoded || w != enc->Width() || h != enc->Height()) {
        std::printf("FAIL nothing decoded codec=%u\n", codec);
        return false;
    }
    const double soft = Psnr(luma, bgra);
    int passes = 0, clear = 0;
    enc->SetDynamicRate(kbps, 88);
    for (; passes < 30; ++passes) {
        wait(33);
        if (encode(false)) last_size = out.size();
        if (clear == 0 && Psnr(luma, bgra) >= 30.0) clear = passes + 1;
    }
    const double sharp = Psnr(luma, bgra);
    CVPixelBufferRelease(pb);

    const double motion_kbps = motion_frames ? motion_bytes * 8.0 * 60 / motion_frames / 1000 : 0;
    // At a low rate complete new 4K pages are expected to skip frames
    const bool ok = sharp > 36.0 && clear > 0 && clear <= 20 && (motion_frames >= 40 || kbps < 30000);
    std::printf("%s %-10s motion %d of 44 frames codec=%u llrc=%d target=%u kbps: motion %.0f kbps (at 60 fps) largest=%zu KB keyframe=%zu KB "
                "encode=%.1f ms skipped=%d | sharpness %.1f dB -> %.1f dB after %d passes (30 dB after %d), last pass %zu KB\n",
                ok ? "ok  " : "FAIL", "new pages", motion_frames, enc->CodecType(), enc->LowLatencyRateControl(), kbps, motion_kbps,
                max_motion / 1024, first_kf / 1024, motion_frames ? enc_sum / motion_frames : 0, skipped, soft, sharp,
                passes, clear, last_size / 1024);
    return ok;
}

// A window with text is dragged over a page of text: only the window may look soft meanwhile, the rest stays sharp
bool Drag(uint32_t w, uint32_t h, uint8_t codec, uint32_t kbps) {
    MacH264Encoder enc;
    MacH264Decoder dec;
    if (!enc.Initialize(w, h, 60, kbps, codec) || !dec.Initialize(w, h, enc.CodecType())) return false;
    const uint32_t ww = w * 2 / 5, wh = h / 2, wy = h / 4;
    auto ink = [](uint32_t x, uint32_t y, uint32_t salt) { // 2 px strokes, lines of text
        uint32_t v = (x / 2) * 2654435761u ^ (y / 2) * 40503u ^ salt;
        v ^= v >> 15; v *= 2246822519u; v ^= v >> 13;
        return y % 24 < 14 && v % 3 == 0;
    };
    constexpr int kFrames = 24; // positions, there and back
    std::vector<CVPixelBufferRef> pbs;
    std::vector<std::vector<uint8_t>> want;
    for (int k = 0; k < kFrames; ++k) {
        const uint32_t wx = 40 + (k < kFrames / 2 ? k : kFrames - k) * 12;
        CVPixelBufferRef pb = nullptr;
        CVPixelBufferCreate(nullptr, w, h, kCVPixelFormatType_420YpCbCr8BiPlanarFullRange,
                            (__bridge CFDictionaryRef)@{(id)kCVPixelBufferIOSurfacePropertiesKey : @{}}, &pb);
        if (!pb) return false;
        std::vector<uint8_t> l(static_cast<size_t>(w) * h);
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                const bool in = x >= wx && x < wx + ww && y >= wy && y < wy + wh;
                l[static_cast<size_t>(y) * w + x] = in ? (ink(x - wx, y - wy, 77) ? 30 : 225) : (ink(x, y, 5) ? 40 : 245);
            }
        CVPixelBufferLockBaseAddress(pb, 0);
        for (uint32_t y = 0; y < h; ++y)
            std::memcpy(static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pb, 0)) + y * CVPixelBufferGetBytesPerRowOfPlane(pb, 0), &l[static_cast<size_t>(y) * w], w);
        std::memset(CVPixelBufferGetBaseAddressOfPlane(pb, 1), 128, CVPixelBufferGetBytesPerRowOfPlane(pb, 1) * (h / 2));
        CVPixelBufferUnlockBaseAddress(pb, 0);
        pbs.push_back(pb);
        want.push_back(std::move(l));
    }
    std::vector<uint8_t> out, bgra;
    uint32_t dw = 0, dh = 0;
    auto psnr = [&](int k, uint32_t x0, uint32_t x1, uint32_t y0, uint32_t y1) {
        double err = 0; size_t n = 0;
        for (uint32_t y = y0; y < y1; y += 2) for (uint32_t x = x0; x < x1; ++x, ++n) {
            const double d = double(want[k][size_t(y) * w + x]) - bgra[(size_t(y) * w + x) * 4 + 1];
            err += d * d;
        }
        return 10 * std::log10(65025.0 / std::max(err / n, 0.01));
    };
    auto tick = std::chrono::steady_clock::now();
    bool kf = false;
    double enc_ms = 0;
    auto send = [&](int k, bool idr, int ms) {
        tick += std::chrono::milliseconds(ms);
        std::this_thread::sleep_until(tick);
        tick = std::max(tick, std::chrono::steady_clock::now());
        const auto t0 = std::chrono::steady_clock::now();
        const bool sent = enc.EncodePixelBuffer(pbs[k], idr, out, kf);
        enc_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return sent && dec.DecodeAnnexB(out.data(), out.size(), bgra, dw, dh, kf, true) && dw == w;
    };
    for (int i = 0; i < 30; ++i) send(0, i == 0, 33); // sharp to begin with
    if (dw != w) { std::printf("FAIL drag: nothing decoded\n"); return false; }
    std::vector<double> still, moving, took;
    size_t bytes = 0;
    enc.SetDynamicRate(kbps, 64);
    int skipped = 0;
    constexpr int kSent = 120;
    int k = 0;
    for (int i = 1; i <= kSent; ++i) {
        k = i % kFrames;
        const bool shown = send(k, false, 16);
        took.push_back(enc_ms);
        if (!shown) { skipped++; continue; }
        bytes += out.size();
        if (i < 20) continue;
        still.push_back(psnr(k, w * 3 / 4, w - 16, 16, h - 16));
        const uint32_t wx = 40 + (k < kFrames / 2 ? k : kFrames - k) * 12;
        moving.push_back(psnr(k, wx + 16, wx + ww - 16, wy + 16, wy + wh - 16));
    }
    enc.SetDynamicRate(kbps, 88);
    int passes = 0;
    double after = 0;
    for (; passes < 30 && after < 32; ++passes) if (send(k, false, 33)) after = psnr(k, 16, w - 16, 16, h - 16);
    for (auto b : pbs) CVPixelBufferRelease(b);
    std::sort(still.begin(), still.end());
    std::sort(moving.begin(), moving.end());
    const double st = still.empty() ? 0 : still[still.size() / 10], mv = moving.empty() ? 0 : moving[moving.size() / 2];
    std::sort(took.begin(), took.end());
    const double med = took[took.size() / 2]; // 60 pictures a second need less than 16 ms; some room for a busy Mac
    const bool ok = st > 28 && skipped <= kSent / 5 && after >= 28 && (enc.CodecType() != 2 || med < 20);
    std::printf("%s drag %ux%u codec=%u %u kbps: encode %.1f ms (95%% %.1f), %d of %d frames skipped, %.0f kbps used | still text %.1f dB (worst %.1f), "
                "moving text %.1f dB, whole picture %.1f dB after %d passes\n", ok ? "ok  " : "FAIL", w, h, codec, kbps, med, took[took.size() * 95 / 100], skipped, kSent,
                bytes * 8.0 * 60 / kSent / 1000, st, still.empty() ? 0 : still[0], mv, after, passes);
    return ok;
}

} // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    bool ok = true;
    for (uint8_t codec : {uint8_t(2), uint8_t(1)})
        for (uint32_t kbps : {10000u, 30000u})
            ok = Run(codec, kbps) && ok;
    for (uint8_t codec : {uint8_t(2), uint8_t(1)}) {
        ok = Drag(1664, 1080, codec, 4000) && ok; // sizes of a Retina display at the presets
        ok = Drag(1664, 1080, codec, 8000) && ok;
        ok = Drag(2080, 1344, codec, 15000) && ok;
        ok = Drag(2080, 1344, codec, 30000) && ok;
        ok = Drag(3456, 2234, codec, 30000) && ok; // every pixel, the best preset
    }
    return ok ? 0 : 1;
}
