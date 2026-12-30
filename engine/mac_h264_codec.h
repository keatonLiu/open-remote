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

    // pixel_buffer: CVPixelBufferRef, NV12 full range BT.709 (what MacScreenCapturer delivers); scaled if it has
    // another size than the encoder
    bool EncodePixelBuffer(
        void* pixel_buffer,
        bool force_keyframe,
        std::vector<uint8_t>& out_annexb,
        bool& out_is_keyframe);

    void UpdateBitrate(uint32_t bitrate_kbps);
    // The quality hint only matters to the Windows encoders; here the rate control picks the quality
    void SetDynamicRate(uint32_t bitrate_kbps, uint32_t quality_0_100);
    bool LowLatencyRateControl() const { return low_latency_rc_; }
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
    bool low_latency_rc_ = false;
    int64_t last_pts_us_ = 0;
};

// macOS Apple VideoToolbox Hardware-Accelerated Low-Latency H.264 / H.265 (HEVC) Decoder
// Decodes standard Annex-B H.264 or H.265 directly into BGRA32 frames.
class MacH264Decoder {
public:
    MacH264Decoder();
    ~MacH264Decoder();

    bool Initialize(uint32_t init_width = 1920, uint32_t init_height = 1080, uint8_t codec_type = 1);
    void ResetForStreamChange() {}
    void SetViewSize(uint32_t, uint32_t) {} // the window scales
    void Shutdown();

    bool DecodeAnnexB(
        const uint8_t* data, size_t len,
        std::vector<uint8_t>& out_bgra,
        uint32_t& out_width, uint32_t& out_height,
        bool is_keyframe = false,
        bool is_full_range = true);

    // The same in two steps, see MfH264Decoder. This one has everything done after the first.
    struct Pending {
        std::vector<uint8_t> bgra;
        uint32_t width = 0, height = 0;
    };
    bool Begin(const uint8_t* data, size_t len, Pending& out, bool is_keyframe, bool is_full_range) {
        return DecodeAnnexB(data, len, out.bgra, out.width, out.height, is_keyframe, is_full_range);
    }
    static bool Finish(Pending& picture, std::vector<uint8_t>& out_bgra) {
        out_bgra.swap(picture.bgra);
        return !out_bgra.empty();
    }

    uint8_t CodecType() const { return codec_type_; }
    bool IsHardware() const { return true; }
    static bool IsHevcDecoderAvailable() { return true; }

private:
    struct Impl;
    Impl* impl_ = nullptr;
    uint8_t codec_type_ = 1;
};

} // namespace openremote
