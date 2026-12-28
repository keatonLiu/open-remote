#pragma once

#include <cstdint>
#include <vector>

namespace openremote {

// Reads the macOS primary desktop wallpaper image (supports .heic/.jpg/.png/.tiff)
// and returns a scaled JPEG (<= max_w x max_h) for the viewer's device cover card.
std::vector<uint8_t> CaptureMacDesktopWallpaperJpeg(int max_w = 960, int max_h = 540);

} // namespace openremote
