#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <vector>

namespace openremote {

// Decoded picture (NV12 on the GPU) -> BGRA in the size it is shown in, in one step. For a big Retina picture in a
// smaller window this reads back a third of the data and leaves nothing to scale for the GUI thread; the filter
// takes all source pixels into account, so small text stays clear.
class Nv12Scaler {
public:
    // False: not possible here, convert it the usual way
    bool Convert(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* tex, UINT subresource,
                 uint32_t src_w, uint32_t src_h, uint32_t dst_w, uint32_t dst_h, bool full_range, std::vector<uint8_t>& out_bgra);
    void Reset();

private:
    bool Prepare(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC& src, uint32_t dst_w, uint32_t dst_h);

    template <class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    ID3D11Device* dev_ = nullptr; // whose objects these are
    bool failed_ = false;
    Ptr<ID3D11VertexShader> vs_;
    Ptr<ID3D11PixelShader> ps_;
    Ptr<ID3D11Buffer> cb_;
    Ptr<ID3D11SamplerState> linear_;
    Ptr<ID3D11Texture2D> src_, dst_, read_;
    Ptr<ID3D11ShaderResourceView> y_, uv_;
    Ptr<ID3D11RenderTargetView> rtv_;
    uint32_t tex_w_ = 0, tex_h_ = 0, dst_w_ = 0, dst_h_ = 0;
};

} // namespace openremote
