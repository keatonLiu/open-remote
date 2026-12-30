#pragma once

#include <atomic>
#include "nv12_scaler.h"
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <strmif.h>
#include <codecapi.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace openremote {

// Color space helpers (BT.709 fast integer conversion, supports Full Range 0..255 and Limited Range 16..235)
void ConvertBgraToNv12(
    const uint8_t* bgra, uint32_t src_w, uint32_t src_h, uint32_t src_stride,
    uint8_t* nv12_out, uint32_t dst_w, uint32_t dst_h,
    bool full_range = false);

void ConvertNv12PlanesToBgra(
    const uint8_t* y_plane, const uint8_t* uv_plane,
    uint32_t width, uint32_t height, uint32_t y_stride, uint32_t uv_stride,
    uint8_t* bgra_out,
    bool full_range = false);

void ConvertNv12ToBgra(
    const uint8_t* nv12, uint32_t width, uint32_t height, uint32_t y_stride,
    uint8_t* bgra_out,
    bool full_range = false);

// Windows Media Foundation Low-Latency H.264 / H.265 (HEVC) Encoder
// Automatically prefers Hardware MFT (NVENC / AMF / Intel QSV), falls back to Software MFT / H.264.
class MfH264Encoder {
public:
    MfH264Encoder();
    ~MfH264Encoder();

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
    bool IsFullRange() const { return false; }
    std::string EncoderName() const { return encoder_name_; }
    bool IsHardware() const { return is_hardware_; }
    static bool IsHevcEncoderAvailable();

private:
    bool CreateEncoderMft(bool try_hardware, bool want_hevc);
    bool ConfigureTypes(uint32_t width, uint32_t height, uint32_t fps, uint32_t bitrate_kbps, bool want_hevc);
    bool DrainOutput(std::vector<uint8_t>& out_annexb, bool& out_is_keyframe);
    bool EncodeAsyncMft(IMFSample* in_sample, std::vector<uint8_t>& out_annexb, bool& out_is_keyframe);

    Microsoft::WRL::ComPtr<ID3D11Device> d3d_dev_;
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> dxgi_mgr_;
    Microsoft::WRL::ComPtr<IMFTransform> mft_;
    Microsoft::WRL::ComPtr<IMFMediaEventGenerator> event_gen_;
    Microsoft::WRL::ComPtr<ICodecAPI> codec_api_;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t fps_ = 60;
    uint32_t bitrate_kbps_ = 8000;
    uint8_t codec_type_ = 1;
    uint64_t frame_index_ = 0;
    bool is_hardware_ = false;
    bool is_async_ = false;
    bool output_provides_samples_ = false;
    DWORD output_buf_size_ = 0;
    std::string encoder_name_;
    std::vector<uint8_t> nv12_scratch_;
};

// Windows Media Foundation Low-Latency H.264 / H.265 (HEVC) Decoder (supports GPU D3D11 DXVA decode!)
class MfH264Decoder {
public:
    MfH264Decoder();
    ~MfH264Decoder();

    bool Initialize(uint32_t init_width = 1920, uint32_t init_height = 1080, uint8_t codec_type = 1);
    void ResetForStreamChange();
    void Shutdown();

    bool DecodeAnnexB(
        const uint8_t* data, size_t len,
        std::vector<uint8_t>& out_bgra,
        uint32_t& out_width, uint32_t& out_height,
        bool is_keyframe = false,
        bool is_full_range = false);

    // The same in two steps, so that the next picture can be decoded while the GPU still finishes this one. Begin()
    // always on the same thread, Finish() on any other, in the same order.
    struct Pending {
        std::shared_ptr<Nv12Scaler::Result> on_gpu;
        std::vector<uint8_t> bgra; // if it did not go through the GPU
        uint32_t width = 0, height = 0;
    };
    bool Begin(const uint8_t* data, size_t len, Pending& out, bool is_keyframe, bool is_full_range);
    static bool Finish(Pending& picture, std::vector<uint8_t>& out_bgra);

    // The area pictures are shown in, in pixels (any thread). Bigger ones come out scaled to fit into it.
    void SetViewSize(uint32_t w, uint32_t h) { view_size_.store(static_cast<uint64_t>(w) << 32 | h); }

    uint8_t CodecType() const { return codec_type_; }
    bool IsHardware() const { return is_hardware_; }
    static bool IsHevcDecoderAvailable();

private:
    bool ConfigureOutputType();
    bool ExtractSample(IMFSample* out_sample, Pending& out, bool use_full_range);

    Microsoft::WRL::ComPtr<ID3D11Device> d3d_dev_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3d_ctx_;
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> dxgi_mgr_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_tex_;
    Nv12Scaler scaler_;
    std::atomic<uint64_t> view_size_{0};
    uint32_t staging_w_ = 0;
    uint32_t staging_h_ = 0;
    Microsoft::WRL::ComPtr<IMFTransform> mft_;
    uint32_t width_ = 0;       // coded width
    uint32_t height_ = 0;      // coded height
    uint32_t vis_width_ = 0;   // visible aperture width (e.g. 1920)
    uint32_t vis_height_ = 0;  // visible aperture height (e.g. 1080 instead of 1088)
    uint32_t stride_ = 0;
    uint8_t codec_type_ = 1;
    bool is_hardware_ = false;
    bool mf_reports_full_range_ = false;
    bool output_provides_samples_ = false;
    DWORD output_buf_size_ = 0;
    uint64_t sample_index_ = 0;
};

} // namespace openremote
