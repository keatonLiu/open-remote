// How sharp and how fast is a big Retina picture in a smaller window? Coloured text goes through the real encoder and
// decoder: in full size and scaled for the window by the viewer, against scaled by the host before encoding.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>

#include "mf_h264_codec.h"

using namespace openremote;
using Pic = std::vector<uint8_t>;

static Pic Draw(uint32_t w, uint32_t h, uint32_t shift) { // coloured strokes on dark, like an editor
    static const uint8_t ink[6][3] = {{220, 160, 90}, {120, 200, 250}, {90, 110, 240}, {130, 210, 130}, {230, 230, 230}, {200, 120, 220}};
    Pic p(size_t(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y) for (uint32_t x = 0; x < w; ++x) {
        uint32_t v = (x / 3) * 2654435761u ^ ((y + shift) / 3) * 40503u; v ^= v >> 15; v *= 2246822519u; v ^= v >> 13;
        const bool on = (y + shift) % 36 < 22 && x % 20 < 16 && v % 3 == 0;
        const uint8_t* c = ink[(x / 160 + (y + shift) / 36) % 6];
        for (int k = 0; k < 3; ++k) p[(size_t(y) * w + x) * 4 + k] = on ? c[k] : 30;
        p[(size_t(y) * w + x) * 4 + 3] = 255;
    }
    return p;
}
static Pic Reduce(const Pic& s, uint32_t w, uint32_t h, uint32_t dw, uint32_t dh) { // exact area average
    Pic d(size_t(dw) * dh * 4, 255);
    const double sx = double(w) / dw, sy = double(h) / dh;
    for (uint32_t y = 0; y < dh; ++y) for (uint32_t x = 0; x < dw; ++x) {
        double sum[3] = {}, tot = 0;
        for (uint32_t j = uint32_t(y * sy); j < std::min<double>(h, (y + 1) * sy); ++j) for (uint32_t i = uint32_t(x * sx); i < std::min<double>(w, (x + 1) * sx); ++i) {
            const double a = (std::min(j + 1.0, (y + 1) * sy) - std::max<double>(j, y * sy)) * (std::min(i + 1.0, (x + 1) * sx) - std::max<double>(i, x * sx));
            for (int k = 0; k < 3; ++k) sum[k] += a * s[(size_t(j) * w + i) * 4 + k];
            tot += a;
        }
        for (int k = 0; k < 3; ++k) d[(size_t(y) * dw + x) * 4 + k] = uint8_t(sum[k] / tot + 0.5);
    }
    return d;
}
static double Psnr(const Pic& a, const Pic& b) {
    if (a.size() != b.size()) return 0;
    double e = 0;
    for (size_t i = 0; i < a.size(); ++i) if (i % 4 != 3) e += (double(a[i]) - b[i]) * (double(a[i]) - b[i]);
    return 10 * std::log10(65025.0 / std::max(e / (a.size() * 0.75), 1e-3));
}
struct Result { double psnr = 0, ms = 0; uint32_t w = 0, h = 0; };
static Result Through(const Pic& p, const Pic& moved, uint32_t w, uint32_t h, uint32_t vw, uint32_t vh, const Pic& want) {
    Result r;
    MfH264Encoder enc; MfH264Decoder dec;
    if (!enc.Initialize(w, h, 60, 30000, 2) || !dec.Initialize(w, h, enc.CodecType())) { std::printf("FAIL codec init\n"); return r; }
    if (vw) dec.SetViewSize(vw, vh);
    Pic out, bgra;
    std::vector<double> ms;
    auto one = [&](const Pic& f, bool idr) {
        bool kf = false;
        if (!enc.EncodeBgra(f.data(), w, h, w * 4, idr, out, kf)) return;
        const auto t = std::chrono::steady_clock::now();
        if (dec.DecodeAnnexB(out.data(), out.size(), bgra, r.w, r.h, kf, false)) ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count());
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    };
    for (int i = 0; i < 30; ++i) one(i % 2 ? moved : p, i == 0);
    std::sort(ms.begin(), ms.end());
    r.ms = ms.empty() ? 0 : ms[ms.size() / 2];
    for (int i = 0; i < 40; ++i) one(p, false); // stands still, gets sharp
    if (vw && r.w == w) return r;
    r.psnr = Psnr(want, bgra);
    return r;
}
int main() {
    const uint32_t w = 3456, h = 2234, vw = 2560, vh = 1332, dh = vh, dw = uint32_t(std::lround(double(dh) * w / h));
    const Pic full = Draw(w, h, 0), moved = Draw(w, h, 12), want = Reduce(full, w, h, dw, dh);
    const uint32_t hw = dw & ~15u;
    const Pic half = Reduce(full, w, h, hw, dh), half2 = Reduce(moved, w, h, hw, dh);
    const Result all = Through(full, moved, w, h, 0, 0, full);
    const Result fit = Through(full, moved, w, h, vw, vh, want);
    const Result host = Through(half, half2, hw, dh, 0, 0, half);
    std::printf("full size, converted by the CPU : %ux%u %.1f ms per picture\n", all.w, all.h, all.ms);
    std::printf("full size, fitted by the viewer : %ux%u %.1f ms, %.1f dB\n", fit.w, fit.h, fit.ms, fit.psnr);
    std::printf("reduced by the host             : %ux%u %.1f ms, %.1f dB\n", host.w, host.h, host.ms, host.psnr);
    const bool ok = fit.w == dw && fit.h == dh && fit.psnr > host.psnr;
    std::printf("%s\n", ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}
