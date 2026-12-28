#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace openremote {

// macOS Apple VideoToolbox Hardware-Accelerated Low-Latency H.264 Encoder
// Outputs standard Annex-B H.264 stream (SPS/PPS + IDR/Slice) 100% compatible with Windows Media Foundation.
class MacH264Encoder {
public:
    MacH264Encoder();
    ~MacH264Encoder();

    bool Initialize(uint32_t width, uint32_t height, uint32_t fps, uint32_t bitrate_kbps);
    void Shutdown();

    bool EncodeBgra(
        const uint8_t* bgra, uint32_t src_w, uint32_t src_h, uint32_t src_stride,
        bool force_keyframe,
        std::vector<uint8_t>& out_annexb,
        bool& out_is_keyframe);

    void UpdateBitrate(uint32_t bitrate_kbps);
    // Dynamic rate/quality control for scroll-blur -> stop-sharpen progressive refinement
    void SetDynamicRate(uint32_t bitrate_kbps, uint32_t quality_0_100);
    uint32_t Width() const { return width_; }
    uint32_t Height() const { return height_; }
    std::string EncoderName() const { return "Apple VideoToolbox H.264 HW"; }
    bool IsHardware() const { return true; }

private:
    struct Impl;
    Impl* impl_ = nullptr;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t fps_ = 60;
    uint32_t bitrate_kbps_ = 8000;
    uint64_t frame_index_ = 0;
};

// macOS Apple VideoToolbox Hardware-Accelerated Low-Latency H.264 Decoder
// Decodes standard Annex-B H.264 directly into BGRA32 frames.
class MacH264Decoder {
public:
    MacH264Decoder();
    ~MacH264Decoder();

    bool Initialize(uint32_t init_width = 1920, uint32_t init_height = 1080);
    void ResetForStreamChange() {}
    void Shutdown();

    bool DecodeAnnexB(
        const uint8_t* data, size_t len,
        std::vector<uint8_t>& out_bgra,
        uint32_t& out_width, uint32_t& out_height,
        bool is_keyframe = false);

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace openremote
