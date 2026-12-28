#pragma once

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <cstdint>
#include <vector>

namespace uuremote {

struct CapturedFrame {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0; // bytes per row (BGRA32)
    uint64_t capture_ts_us = 0;
    bool changed = false;
    std::vector<uint8_t> bgra;
};

// Low-latency Windows screen capturer:
//   Primary  : D3D11 + DXGI Desktop Duplication (IDXGIOutputDuplication)
//   Fallback : GDI BitBlt (automatically used if DXGI session is lost or unavailable)
class DxgiScreenCapturer {
public:
    DxgiScreenCapturer();
    ~DxgiScreenCapturer();

    bool Initialize(int output_index = 0);
    void Shutdown();

    // Captures a frame into out_frame. Returns true if a frame is available.
    // If timeout_ms expires with no screen update, returns true with out_frame.changed = false
    // (or repeats last frame if force_frame = true).
    bool Capture(CapturedFrame& out_frame, int timeout_ms = 16, bool force_frame = false);

    uint32_t Width() const { return width_; }
    uint32_t Height() const { return height_; }
    bool UsingDxgi() const { return dxgi_ready_; }

private:
    bool InitDxgi(int output_index);
    bool CaptureGdi(CapturedFrame& out_frame);
    void ReleaseDxgi();

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> duplication_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_tex_;

    int output_index_ = 0;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    bool dxgi_ready_ = false;
    std::vector<uint8_t> last_bgra_;
};

} // namespace uuremote
