#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace openremote {

// macOS Apple VideoToolbox Hardware-Accelerated Low-Latency H.264 / H.265 (HEVC) Encoder
// Outputs standard Annex-B stream (SPS/PPS or VPS/SPS/PPS + IDR/Slice) compatible with Windows MF.
class MacH264Encoder {
public:
    MacH264Encoder();
    ~MacH264Encoder();

    bool Initialize(uint32_t width, uint32_t height, uint32_t fps, uint32_t bitrate_kbps, uint8_t codec_type = 1);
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
    uint8_t CodecType() const { return codec_type_; }
    bool IsFullRange() const { return true; }
    std::string EncoderName() const {
        return codec_type_ == 2 ? "Apple VideoToolbox H.265 HW" : "Apple VideoToolbox H.264 HW";
    }
    bool IsHardware() const { return true; }
    static bool IsHevcEncoderAvailable() { return true; }

private:
    struct Impl;
    Impl* impl_ = nullptr;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t fps_ = 60;
    uint32_t bitrate_kbps_ = 8000;
    uint8_t codec_type_ = 1;
    uint64_t frame_index_ = 0;
};

// macOS Apple VideoToolbox Hardware-Accelerated Low-Latency H.264 / H.265 (HEVC) Decoder
// Decodes standard Annex-B H.264 or H.265 directly into BGRA32 frames.
class MacH264Decoder {
public:
    MacH264Decoder();
    ~MacH264Decoder();

    bool Initialize(uint32_t init_width = 1920, uint32_t init_height = 1080, uint8_t codec_type = 1);
    void ResetForStreamChange() {}
    void Shutdown();

    bool DecodeAnnexB(
        const uint8_t* data, size_t len,
        std::vector<uint8_t>& out_bgra,
        uint32_t& out_width, uint32_t& out_height,
        bool is_keyframe = false,
        bool is_full_range = true);

    uint8_t CodecType() const { return codec_type_; }
    bool IsHardware() const { return true; }
    static bool IsHevcDecoderAvailable() { return true; }

private:
    struct Impl;
    Impl* impl_ = nullptr;
    uint8_t codec_type_ = 1;
};

} // namespace openremote
