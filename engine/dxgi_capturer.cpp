#include "dxgi_capturer.h"

#include <chrono>
#include <cstring>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")

namespace uuremote {

namespace {
uint64_t NowUs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
} // namespace

DxgiScreenCapturer::DxgiScreenCapturer() = default;

DxgiScreenCapturer::~DxgiScreenCapturer() {
    Shutdown();
}

void DxgiScreenCapturer::ReleaseDxgi() {
    staging_tex_.Reset();
    duplication_.Reset();
    context_.Reset();
    device_.Reset();
    dxgi_ready_ = false;
}

void DxgiScreenCapturer::Shutdown() {
    ReleaseDxgi();
    last_bgra_.clear();
    width_ = 0;
    height_ = 0;
}

bool DxgiScreenCapturer::InitDxgi(int output_index) {
    ReleaseDxgi();

    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL obtained{};
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        levels, 2, D3D11_SDK_VERSION,
        &device_, &obtained, &context_);
    if (FAILED(hr)) return false;

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_dev;
    hr = device_.As(&dxgi_dev);
    if (FAILED(hr)) return false;

    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    hr = dxgi_dev->GetParent(__uuidof(IDXGIAdapter), reinterpret_cast<void**>(adapter.GetAddressOf()));
    if (FAILED(hr)) return false;

    Microsoft::WRL::ComPtr<IDXGIOutput> output;
    hr = adapter->EnumOutputs(static_cast<UINT>(output_index), &output);
    if (FAILED(hr)) {
        hr = adapter->EnumOutputs(0, &output);
        if (FAILED(hr)) return false;
    }

    Microsoft::WRL::ComPtr<IDXGIOutput1> output1;
    hr = output.As(&output1);
    if (FAILED(hr)) return false;

    hr = output1->DuplicateOutput(device_.Get(), &duplication_);
    if (FAILED(hr)) return false;

    DXGI_OUTDUPL_DESC desc{};
    duplication_->GetDesc(&desc);
    width_ = desc.ModeDesc.Width;
    height_ = desc.ModeDesc.Height;
    if (width_ == 0 || height_ == 0) return false;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = width_;
    td.Height = height_;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device_->CreateTexture2D(&td, nullptr, &staging_tex_);
    if (FAILED(hr)) return false;

    dxgi_ready_ = true;
    return true;
}

bool DxgiScreenCapturer::Initialize(int output_index) {
    output_index_ = output_index;
    if (InitDxgi(output_index)) {
        return true;
    }
    // Fallback metrics from primary screen for GDI
    width_ = static_cast<uint32_t>(GetSystemMetrics(SM_CXSCREEN));
    height_ = static_cast<uint32_t>(GetSystemMetrics(SM_CYSCREEN));
    return (width_ > 0 && height_ > 0);
}

bool DxgiScreenCapturer::CaptureGdi(CapturedFrame& out_frame) {
    int w = GetSystemMetrics(SM_CXSCREEN);
    int h = GetSystemMetrics(SM_CYSCREEN);
    if (w <= 0 || h <= 0) return false;

    width_ = static_cast<uint32_t>(w);
    height_ = static_cast<uint32_t>(h);

    HDC hScreen = GetDC(nullptr);
    HDC hMem = CreateCompatibleDC(hScreen);
    HBITMAP hBmp = CreateCompatibleBitmap(hScreen, w, h);
    HGDIOBJ oldObj = SelectObject(hMem, hBmp);
    BitBlt(hMem, 0, 0, w, h, hScreen, 0, 0, SRCCOPY);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    out_frame.width = width_;
    out_frame.height = height_;
    out_frame.stride = width_ * 4;
    out_frame.capture_ts_us = NowUs();
    out_frame.changed = true;
    out_frame.bgra.resize(static_cast<size_t>(width_) * height_ * 4);

    GetDIBits(hMem, hBmp, 0, static_cast<UINT>(h), out_frame.bgra.data(), &bmi, DIB_RGB_COLORS);

    SelectObject(hMem, oldObj);
    DeleteObject(hBmp);
    DeleteDC(hMem);
    ReleaseDC(nullptr, hScreen);

    last_bgra_ = out_frame.bgra;
    return true;
}

bool DxgiScreenCapturer::Capture(CapturedFrame& out_frame, int timeout_ms, bool force_frame) {
    if (!dxgi_ready_) {
        // Periodically try to re-acquire DXGI; otherwise use GDI fallback
        if (!InitDxgi(output_index_)) {
            return CaptureGdi(out_frame);
        }
    }

    DXGI_OUTDUPL_FRAME_INFO info{};
    Microsoft::WRL::ComPtr<IDXGIResource> res;
    HRESULT hr = duplication_->AcquireNextFrame(static_cast<UINT>(timeout_ms), &info, &res);

    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        if (force_frame) {
            if (!last_bgra_.empty()) {
                out_frame.width = width_;
                out_frame.height = height_;
                out_frame.stride = width_ * 4;
                out_frame.capture_ts_us = NowUs();
                out_frame.changed = false;
                out_frame.bgra = last_bgra_;
                return true;
            }
            return CaptureGdi(out_frame);
        }
        out_frame.changed = false;
        return false;
    }

    if (hr == DXGI_ERROR_ACCESS_LOST || FAILED(hr)) {
        ReleaseDxgi();
        return CaptureGdi(out_frame);
    }

    Microsoft::WRL::ComPtr<ID3D11Texture2D> gpu_tex;
    hr = res.As(&gpu_tex);
    if (SUCCEEDED(hr) && gpu_tex) {
        context_->CopyResource(staging_tex_.Get(), gpu_tex.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        hr = context_->Map(staging_tex_.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (SUCCEEDED(hr)) {
            out_frame.width = width_;
            out_frame.height = height_;
            out_frame.stride = width_ * 4;
            out_frame.capture_ts_us = NowUs();
            out_frame.changed = true;
            out_frame.bgra.resize(static_cast<size_t>(width_) * height_ * 4);

            const uint8_t* src = reinterpret_cast<const uint8_t*>(mapped.pData);
            uint8_t* dst = out_frame.bgra.data();
            const size_t row_bytes = static_cast<size_t>(width_) * 4;
            for (uint32_t y = 0; y < height_; ++y) {
                std::memcpy(dst + y * row_bytes, src + y * mapped.RowPitch, row_bytes);
            }
            context_->Unmap(staging_tex_.Get(), 0);
            last_bgra_ = out_frame.bgra;
        }
    }

    duplication_->ReleaseFrame();
    return !out_frame.bgra.empty();
}

} // namespace uuremote
