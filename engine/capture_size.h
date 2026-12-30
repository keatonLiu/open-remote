#pragma once

#include <algorithm>
#include <cstdint>

namespace openremote {

// What a viewer asks for; 0 = no limit
struct PictureLimits {
    uint32_t max_w = 0, max_h = 0;   // of the quality preset, for a landscape display (turned around for a portrait one)
    uint32_t view_w = 0, view_h = 0; // the viewer's picture area in pixels
};

// Displays with more pixels than this are scaled down to the viewer's window, except for the best preset
constexpr uint32_t kFullSizePixels = 4500000;
// Presets that allow this width get every pixel: an M4 Pro takes 17-21 ms for one, about 50 fps, and reducing the
// picture here halves its colour resolution once more, which shows in coloured text
constexpr uint32_t kEveryPixelWidth = 3840;

// Size to capture a display in. Larger ones than kFullSizePixels are scaled exactly to the area the viewer shows them
// in: scaled once, here, and then drawn pixel for pixel, text stays sharp. Nothing is ever scaled up.
inline void ComputeCaptureSize(uint32_t raw_w, uint32_t raw_h, const PictureLimits& lim, uint32_t& out_w, uint32_t& out_h) {
    uint32_t w = raw_w, h = raw_h;
    auto fit = [&](uint32_t mw, uint32_t mh) {
        if (mw > 0 && w > mw) { h = static_cast<uint32_t>(static_cast<uint64_t>(h) * mw / w); w = mw; }
        if (mh > 0 && h > mh) { w = static_cast<uint32_t>(static_cast<uint64_t>(w) * mh / h); h = mh; }
    };
    const bool turned = lim.max_w > 0 && lim.max_h > 0 && (raw_h > raw_w) != (lim.max_h > lim.max_w);
    fit(turned ? lim.max_h : lim.max_w, turned ? lim.max_w : lim.max_h);
    if (static_cast<uint64_t>(raw_w) * raw_h > kFullSizePixels && std::max(lim.max_w, lim.max_h) < kEveryPixelWidth) fit(lim.view_w, lim.view_h);
    // The encoder takes a width that is a multiple of 16 as it is; any other costs it an extra copy (4 ms at 4K).
    // Only when scaling anyway: a native-size picture must stay pixel for pixel.
    if (w != raw_w) w &= ~15u;
    out_w = std::max<uint32_t>(64, w & ~1u);
    out_h = std::max<uint32_t>(64, h & ~1u);
}

} // namespace openremote
