#pragma once

#ifdef _WIN32
#include "dxgi_capturer.h"
#include "mf_h264_codec.h"
namespace openremote {
using PlatformCapturer = DxgiScreenCapturer;
using PlatformH264Encoder = MfH264Encoder;
using PlatformH264Decoder = MfH264Decoder;
}
#elif defined(__APPLE__)
#include "mac_capturer.h"
#include "mac_h264_codec.h"
namespace openremote {
using PlatformCapturer = MacScreenCapturer;
using PlatformH264Encoder = MacH264Encoder;
using PlatformH264Decoder = MacH264Decoder;
}
#else
#error "Unsupported client platform (Windows and macOS are supported)."
#endif
