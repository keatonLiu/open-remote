#pragma once

#include "capture_size.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <cstdint>
#include <vector>

#include "privacy_screen.h"

namespace openremote {

struct CapturedFrame {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0; // bytes per row (BGRA32)
    uint64_t capture_ts_us = 0;
    bool changed = false;
    uint64_t source_seq = 0; // frames delivered by the system so far (0 = unknown)
    std::vector<uint8_t> bgra;

    bool Empty() const { return bgra.empty(); }
    void Clear() { bgra.clear(); }
};

// Low-latency Windows multi-display screen capturer:
//   Primary  : D3D11 + DXGI Desktop Duplication (IDXGIOutputDuplication)
//   Fallback : GDI BitBlt (automatically used if DXGI session is lost or unavailable)
class DxgiScreenCapturer {
public:
    DxgiScreenCapturer();
    ~DxgiScreenCapturer();

    bool Initialize(int output_index = 0);
    bool SwitchOutput(int output_index);
    bool SwitchOutputById(uint32_t display_id, int fallback_index = 0);
    void SetPictureLimits(const PictureLimits&) {} // always full size; the encoder scales
    void Shutdown();

    bool Capture(CapturedFrame& out_frame, int timeout_ms = 16, bool force_frame = false);
    bool ConsumeTopologyChanged() { return false; }

    // Capture recovery hooks (see MacScreenCapturer). DXGI already recovers in place and falls back to GDI.
    void PrepareSession() { output_index_ = 0; } // every session starts on the primary display
    bool Recover(uint32_t /*preferred_display_id*/ = 0) { return Initialize(output_index_); }
    bool NeedsRecovery() const { return false; }
    void RequestRestart() {}
    static bool IsDisplayUnavailable() { return false; }
    static bool HasPermission() { return true; }

    std::vector<DisplayRect> EnumerateDisplays() const;
    DisplayRect ActiveDisplayRect() const { return active_rect_; }
    int ActiveOutputIndex() const { return output_index_; }
    uint32_t ActiveDisplayId() const { return active_rect_.display_id; }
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
    DisplayRect active_rect_{};
    bool dxgi_ready_ = false;
    std::vector<uint8_t> last_bgra_;
};

} // namespace openremote
