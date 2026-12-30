#include "nv12_scaler.h"

#include <d3dcompiler.h>

#include <cstring>

#include "logger.h"

#pragma comment(lib, "d3dcompiler.lib")

namespace openremote {

namespace {

const char kShader[] = R"(
Texture2D<float>  Y  : register(t0);
Texture2D<float2> UV : register(t1);
SamplerState Linear : register(s0);
cbuffer C : register(b0) { float2 src; float2 dst; float2 tex; float full; float pad; };

float4 vs(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1); }

float Cubic(float x) { // Catmull-Rom
    x = abs(x);
    return x < 1 ? (1.5 * x - 2.5) * x * x + 1 : x < 2 ? ((-0.5 * x + 2.5) * x - 4) * x + 2 : 0;
}

float4 ps(float4 pos : SV_Position) : SV_Target {
    float2 step = src / dst;               // > 1: the filter grows with the reduction
    float2 c = pos.xy * step - 0.5;        // centre in source pixels
    int2 a = (int2)ceil(c - 2 * step), b = (int2)floor(c + 2 * step), last = (int2)src - 1;
    float sum = 0, total = 0;
    [loop] for (int y = a.y; y <= b.y; ++y) {
        float wy = Cubic((y - c.y) / step.y), row = 0, rw = 0;
        [loop] for (int x = a.x; x <= b.x; ++x) {
            float w = Cubic((x - c.x) / step.x);
            row += w * Y.Load(int3(clamp(int2(x, y), 0, last), 0));
            rw += w;
        }
        sum += wy * row;
        total += wy * rw;
    }
    float l = sum / total;
    // Colour has half the size; four samples cover the area of one output pixel
    float2 at = pos.xy * step, q = step * 0.25, lo = 1, hi = src - 1;
    float2 uv = (UV.SampleLevel(Linear, clamp(at + q * float2(-1, -1), lo, hi) / tex, 0) + UV.SampleLevel(Linear, clamp(at + q * float2(1, -1), lo, hi) / tex, 0) +
                 UV.SampleLevel(Linear, clamp(at + q * float2(-1, 1), lo, hi) / tex, 0) + UV.SampleLevel(Linear, clamp(at + q, lo, hi) / tex, 0)) * 0.25 - 128.0 / 255;
    if (full < 0.5) { l = (l - 16.0 / 255) * 255 / 219; uv *= 255.0 / 224; }
    return float4(saturate(float3(l + 1.5748 * uv.y, l - 0.1873 * uv.x - 0.4681 * uv.y, l + 1.8556 * uv.x)), 1);
}
)";

struct Constants {
    float src[2], dst[2], tex[2], full, pad;
};

} // namespace

void Nv12Scaler::Reset() { *this = Nv12Scaler(); }

bool Nv12Scaler::Prepare(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC& src, uint32_t dst_w, uint32_t dst_h) {
    if (dev != dev_) {
        Reset();
        dev_ = dev;
        Ptr<ID3D11Device5> dev5; // Windows 10 1703 and later
        if (SUCCEEDED(dev->QueryInterface(IID_PPV_ARGS(&dev5)))) dev5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_));
    }
    if (failed_) return false;
    failed_ = true; // until everything below worked
    if (!ps_) {
        Ptr<ID3DBlob> vs, ps, err;
        if (FAILED(D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, "vs", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err)) ||
            FAILED(D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, "ps", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err))) {
            Logf("Scaler", "Shader: %s", err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
            return false;
        }
        D3D11_BUFFER_DESC bd{sizeof(Constants), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        if (FAILED(dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vs_)) ||
            FAILED(dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &ps_)) ||
            FAILED(dev->CreateBuffer(&bd, nullptr, &cb_)) || FAILED(dev->CreateSamplerState(&sd, &linear_))) return false;
    }
    if (!src_ || tex_w_ != src.Width || tex_h_ != src.Height) { // the decoder's own textures cannot be read by shaders
        y_.Reset(); uv_.Reset(); src_.Reset();
        D3D11_TEXTURE2D_DESC td{};
        td.Width = tex_w_ = src.Width;
        td.Height = tex_h_ = src.Height;
        td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_NV12;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MipLevels = 1;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &src_))) return false;
        vd.Format = DXGI_FORMAT_R8_UNORM;
        if (FAILED(dev->CreateShaderResourceView(src_.Get(), &vd, &y_))) return false;
        vd.Format = DXGI_FORMAT_R8G8_UNORM;
        if (FAILED(dev->CreateShaderResourceView(src_.Get(), &vd, &uv_))) return false;
    }
    if (!dst_ || dst_w_ != dst_w || dst_h_ != dst_h) {
        rtv_.Reset(); dst_.Reset(); results_.clear();
        D3D11_TEXTURE2D_DESC td{};
        td.Width = dst_w_ = dst_w;
        td.Height = dst_h_ = dst_h;
        td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &dst_)) || FAILED(dev->CreateRenderTargetView(dst_.Get(), nullptr, &rtv_))) return false;
    }
    failed_ = false;
    return true;
}

std::shared_ptr<Nv12Scaler::Result> Nv12Scaler::Start(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* tex, UINT subresource,
                                                      uint32_t src_w, uint32_t src_h, uint32_t dst_w, uint32_t dst_h, bool full_range) {
    D3D11_TEXTURE2D_DESC td{};
    tex->GetDesc(&td);
    if (td.Format != DXGI_FORMAT_NV12 || src_w > td.Width || src_h > td.Height || dst_w == 0 || dst_h == 0) return nullptr;
    if (!Prepare(dev, td, dst_w, dst_h)) return nullptr;

    std::shared_ptr<Result> r;
    for (const auto& known : results_) if (known.use_count() == 1) r = known; // only this list has it
    if (!r) {
        r = std::make_shared<Result>();
        D3D11_TEXTURE2D_DESC rd{};
        rd.Width = r->width = dst_w;
        rd.Height = r->height = dst_h;
        rd.MipLevels = rd.ArraySize = rd.SampleDesc.Count = 1;
        rd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        rd.Usage = D3D11_USAGE_STAGING;
        rd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev->CreateTexture2D(&rd, nullptr, &r->tex))) return nullptr;
        r->ctx = ctx;
        r->fence = fence_;
        if (HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr)) r->done_event.reset(e, CloseHandle);
        results_.push_back(r);
    }

    ctx->CopySubresourceRegion(src_.Get(), 0, 0, 0, 0, tex, subresource, nullptr);
    const Constants c{{float(src_w), float(src_h)}, {float(dst_w), float(dst_h)}, {float(td.Width), float(td.Height)}, full_range ? 1.f : 0.f, 0.f};
    ctx->UpdateSubresource(cb_.Get(), 0, nullptr, &c, 0, 0);
    const D3D11_VIEWPORT vp{0, 0, float(dst_w), float(dst_h), 0, 1};
    ID3D11ShaderResourceView* views[] = {y_.Get(), uv_.Get()};
    ctx->RSSetViewports(1, &vp);
    ctx->OMSetRenderTargets(1, rtv_.GetAddressOf(), nullptr);
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs_.Get(), nullptr, 0);
    ctx->PSSetShader(ps_.Get(), nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, cb_.GetAddressOf());
    ctx->PSSetSamplers(0, 1, linear_.GetAddressOf());
    ctx->PSSetShaderResources(0, 2, views);
    ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none[] = {nullptr, nullptr};
    ctx->PSSetShaderResources(0, 2, none); // or it cannot be copied to again
    ctx->CopyResource(r->tex.Get(), dst_.Get());
    Ptr<ID3D11DeviceContext4> ctx4;
    r->fence_value = 0;
    if (fence_ && SUCCEEDED(ctx->QueryInterface(IID_PPV_ARGS(&ctx4))) && SUCCEEDED(ctx4->Signal(fence_.Get(), fence_value_ + 1))) r->fence_value = ++fence_value_;
    ctx->Flush();
    return r;
}

bool Nv12Scaler::Result::Read(std::vector<uint8_t>& out_bgra) const {
    // Waiting in Map() would keep everybody else from using the GPU, the decoder above all
    if (fence_value != 0 && done_event && fence->GetCompletedValue() < fence_value &&
        SUCCEEDED(fence->SetEventOnCompletion(fence_value, done_event.get()))) {
        WaitForSingleObject(done_event.get(), 1000);
    }
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(tex.Get(), 0, D3D11_MAP_READ, 0, &m)) || !m.pData) return false;
    const size_t row = static_cast<size_t>(width) * 4;
    out_bgra.resize(row * height);
    for (uint32_t y = 0; y < height; ++y) std::memcpy(out_bgra.data() + y * row, static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch, row);
    ctx->Unmap(tex.Get(), 0);
    return true;
}

} // namespace openremote
