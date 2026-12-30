#pragma once

#include <d3d11_4.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace openremote {

// Decoded picture (NV12 on the GPU) -> BGRA in the size it is shown in, in one step. For a big Retina picture in a
// smaller window this reads back a third of the data and leaves nothing to scale for the GUI thread; the filter
// takes all source pixels into account, so small text stays clear.
class Nv12Scaler {
public:
    // A picture the GPU is still working on. Belongs to whoever has it, even after the scaler is gone.
    struct Result {
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        Microsoft::WRL::ComPtr<ID3D11Fence> fence;
        std::shared_ptr<void> done_event;
        uint64_t fence_value = 0;
        uint32_t width = 0, height = 0;

        bool Read(std::vector<uint8_t>& out_bgra) const; // waits for it; any thread
    };
    // Returns at once. Null: not possible here, convert it the usual way
    std::shared_ptr<Result> Start(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* tex, UINT subresource,
                                  uint32_t src_w, uint32_t src_h, uint32_t dst_w, uint32_t dst_h, bool full_range);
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
    Ptr<ID3D11Texture2D> src_, dst_;
    std::vector<std::shared_ptr<Result>> results_; // used again as soon as nobody else has them
    Ptr<ID3D11Fence> fence_;
    uint64_t fence_value_ = 0;
    Ptr<ID3D11ShaderResourceView> y_, uv_;
    Ptr<ID3D11RenderTargetView> rtv_;
    uint32_t tex_w_ = 0, tex_h_ = 0, dst_w_ = 0, dst_h_ = 0;
};

} // namespace openremote
