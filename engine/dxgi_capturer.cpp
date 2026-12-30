#include "dxgi_capturer.h"
#include "secure_desktop.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")

namespace openremote {

namespace {
uint64_t NowUs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

std::string WideToUtf8(const wchar_t* wstr) {
    if (!wstr || !wstr[0]) return {};
    int need = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (need <= 1) return {};
    std::string out(static_cast<size_t>(need - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), need, nullptr, nullptr);
    return out;
}

// Queries friendly EDID monitor model names (e.g. "DELL U2723QE") keyed by GDI device name (e.g. "\\.\DISPLAY1").
std::map<std::wstring, std::string> QueryWinMonitorFriendlyNames() {
    std::map<std::wstring, std::string> names;
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS || pathCount == 0) {
        return names;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS) {
        return names;
    }
    for (UINT32 i = 0; i < pathCount; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME srcName{};
        srcName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        srcName.header.size = sizeof(srcName);
        srcName.header.adapterId = paths[i].sourceInfo.adapterId;
        srcName.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&srcName.header) != ERROR_SUCCESS) continue;

        DISPLAYCONFIG_TARGET_DEVICE_NAME tgtName{};
        tgtName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        tgtName.header.size = sizeof(tgtName);
        tgtName.header.adapterId = paths[i].targetInfo.adapterId;
        tgtName.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&tgtName.header) != ERROR_SUCCESS) continue;

        std::string friendly = WideToUtf8(tgtName.monitorFriendlyDeviceName);
        if (!friendly.empty()) {
            names[srcName.viewGdiDeviceName] = friendly;
        }
    }
    return names;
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

std::vector<DisplayRect> DxgiScreenCapturer::EnumerateDisplays() const {
    std::vector<DisplayRect> list;
    auto friendly_names = QueryWinMonitorFriendlyNames();
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.GetAddressOf()))) && factory) {
        for (UINT ai = 0; ; ++ai) {
            Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
            if (factory->EnumAdapters1(ai, &adapter) == DXGI_ERROR_NOT_FOUND) break;
            for (UINT oi = 0; ; ++oi) {
                Microsoft::WRL::ComPtr<IDXGIOutput> output;
                if (adapter->EnumOutputs(oi, &output) == DXGI_ERROR_NOT_FOUND) break;
                DXGI_OUTPUT_DESC desc{};
                if (SUCCEEDED(output->GetDesc(&desc)) && desc.AttachedToDesktop) {
                    DisplayRect r{};
                    r.left = desc.DesktopCoordinates.left;
                    r.top = desc.DesktopCoordinates.top;
                    r.width = static_cast<uint32_t>(desc.DesktopCoordinates.right - desc.DesktopCoordinates.left);
                    r.height = static_cast<uint32_t>(desc.DesktopCoordinates.bottom - desc.DesktopCoordinates.top);
                    r.is_primary = (r.left == 0 && r.top == 0);
                    // Deterministic stable ID from DeviceName (e.g. \\.\DISPLAY1)
                    uint32_t h = 2166136261u;
                    for (size_t k = 0; k < 32 && desc.DeviceName[k] != 0; ++k) {
                        h ^= static_cast<uint32_t>(desc.DeviceName[k]);
                        h *= 16777619u;
                    }
                    r.display_id = (h == 0) ? 1u : h;
                    auto it = friendly_names.find(desc.DeviceName);
                    if (it != friendly_names.end() && !it->second.empty()) {
                        r.name = it->second;
                    } else {
                        r.name = WideToUtf8(desc.DeviceName);
                    }
                    if (r.width > 0 && r.height > 0) {
                        bool dup = false;
                        for (const auto& ex : list) {
                            if (ex.left == r.left && ex.top == r.top && ex.width == r.width && ex.height == r.height) {
                                dup = true;
                                break;
                            }
                        }
                        if (!dup) list.push_back(r);
                    }
                }
            }
        }
    }
    // Sort deterministically: Primary monitor always index 0 (Tab 1), then left-to-right
    std::sort(list.begin(), list.end(), [](const DisplayRect& a, const DisplayRect& b) {
        if (a.is_primary != b.is_primary) return a.is_primary > b.is_primary;
        if (a.left != b.left) return a.left < b.left;
        return a.top < b.top;
    });
    if (list.empty()) {
        DisplayRect r{};
        r.left = 0; r.top = 0;
        r.width = static_cast<uint32_t>(GetSystemMetrics(SM_CXSCREEN));
        r.height = static_cast<uint32_t>(GetSystemMetrics(SM_CYSCREEN));
        r.is_primary = true;
        r.display_id = 1;
        if (r.width > 0 && r.height > 0) list.push_back(r);
    }
    return list;
}

bool DxgiScreenCapturer::InitDxgi(int output_index) {
    ReleaseDxgi();

    auto ordered = EnumerateDisplays();
    if (ordered.empty()) return false;
    int chosen_idx = (output_index >= 0 && static_cast<size_t>(output_index) < ordered.size()) ? output_index : 0;
    const DisplayRect target_rect = ordered[static_cast<size_t>(chosen_idx)];

    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.GetAddressOf()))) || !factory) {
        return false;
    }

    // Match the exact DXGI output whose DesktopCoordinates equals ordered[chosen_idx]!
    Microsoft::WRL::ComPtr<IDXGIAdapter1> chosen_adapter;
    Microsoft::WRL::ComPtr<IDXGIOutput> chosen_output;
    bool exact_found = false;
    for (UINT ai = 0; !exact_found; ++ai) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(ai, &adapter) == DXGI_ERROR_NOT_FOUND) break;
        for (UINT oi = 0; ; ++oi) {
            Microsoft::WRL::ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(oi, &output) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_OUTPUT_DESC desc{};
            if (SUCCEEDED(output->GetDesc(&desc)) && desc.AttachedToDesktop) {
                uint32_t rw = static_cast<uint32_t>(desc.DesktopCoordinates.right - desc.DesktopCoordinates.left);
                uint32_t rh = static_cast<uint32_t>(desc.DesktopCoordinates.bottom - desc.DesktopCoordinates.top);
                if (desc.DesktopCoordinates.left == target_rect.left &&
                    desc.DesktopCoordinates.top == target_rect.top &&
                    rw == target_rect.width && rh == target_rect.height) {
                    chosen_adapter = adapter;
                    chosen_output = output;
                    active_rect_ = target_rect;
                    exact_found = true;
                    break;
                }
            }
        }
    }

    if (!chosen_adapter || !chosen_output) return false;
    output_index = chosen_idx;

    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL obtained{};
    HRESULT hr = D3D11CreateDevice(
        chosen_adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        levels, 2, D3D11_SDK_VERSION,
        &device_, &obtained, &context_);
    if (FAILED(hr)) return false;

    Microsoft::WRL::ComPtr<IDXGIOutput1> output1;
    hr = chosen_output.As(&output1);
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

    output_index_ = output_index;
    dxgi_ready_ = true;
    return true;
}

bool DxgiScreenCapturer::Initialize(int output_index) {
    output_index_ = output_index;
    if (InitDxgi(output_index)) {
        return true;
    }
    auto list = EnumerateDisplays();
    if (!list.empty()) {
        size_t idx = (output_index >= 0 && static_cast<size_t>(output_index) < list.size()) ? static_cast<size_t>(output_index) : 0;
        active_rect_ = list[idx];
        width_ = active_rect_.width;
        height_ = active_rect_.height;
        output_index_ = static_cast<int>(idx);
        return true;
    }
    width_ = static_cast<uint32_t>(GetSystemMetrics(SM_CXSCREEN));
    height_ = static_cast<uint32_t>(GetSystemMetrics(SM_CYSCREEN));
    active_rect_ = {0, 0, width_, height_, true};
    return (width_ > 0 && height_ > 0);
}

bool DxgiScreenCapturer::SwitchOutput(int output_index) {
    last_bgra_.clear();
    return Initialize(output_index);
}

bool DxgiScreenCapturer::SwitchOutputById(uint32_t display_id, int fallback_index) {
    if (display_id != 0) {
        auto list = EnumerateDisplays();
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].display_id == display_id) {
                return SwitchOutput(static_cast<int>(i));
            }
        }
    }
    return SwitchOutput(fallback_index);
}

bool DxgiScreenCapturer::CaptureGdi(CapturedFrame& out_frame) {
    int left = active_rect_.left;
    int top = active_rect_.top;
    int w = static_cast<int>(active_rect_.width > 0 ? active_rect_.width : GetSystemMetrics(SM_CXSCREEN));
    int h = static_cast<int>(active_rect_.height > 0 ? active_rect_.height : GetSystemMetrics(SM_CYSCREEN));
    if (w <= 0 || h <= 0) return false;

    width_ = static_cast<uint32_t>(w);
    height_ = static_cast<uint32_t>(h);

    HDC hScreen = GetDC(nullptr);
    HDC hMem = CreateCompatibleDC(hScreen);
    HBITMAP hBmp = CreateCompatibleBitmap(hScreen, w, h);
    HGDIOBJ oldObj = SelectObject(hMem, hBmp);
    BitBlt(hMem, 0, 0, w, h, hScreen, left, top, SRCCOPY);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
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
    auto& link = SecureDesktopLink::Instance();
    if (link.Secure()) { // lock screen or UAC prompt: only the service can see it
        ReleaseDxgi();
        return link.Capture(out_frame, timeout_ms, force_frame, active_rect_);
    }
    if (!dxgi_ready_) {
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

} // namespace openremote
