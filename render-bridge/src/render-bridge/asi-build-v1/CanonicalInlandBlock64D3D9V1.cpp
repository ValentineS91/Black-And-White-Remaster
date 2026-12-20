// Keep the D3D9 SDK separate from RenderBridge.cpp's legacy D3D7 headers.
#include <d3d9.h>
#include <cstring>
#include <new>
#include "CanonicalInlandBlock64AtlasV1.h"
#include "CanonicalInlandBlock64FallbackV1.h"

namespace bw_inland_block64_fallback_v1 {
namespace atlas = bw_inland_block64_atlas_v1;
namespace topology = bw_canonical_inland_terrain_topology_v1;
namespace wire = bw_primary_terrain_v2;

namespace {
template<class T> struct Held {
    Held() = default;
    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;
    ~Held() { if (value) value->Release(); }
    T* value = nullptr;
};

constexpr DWORD VertexFormat = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1;

HRESULT Upload(IDirect3DDevice9& device, Held<IDirect3DTexture9>& texture) noexcept {
    HRESULT hr = device.CreateTexture(atlas::TextureSide, atlas::TextureSide, 1, 0,
                                      D3DFMT_DXT3, D3DPOOL_MANAGED, &texture.value, nullptr);
    if (hr != S_OK || !texture.value) return hr == S_OK ? E_UNEXPECTED : hr;
    D3DLOCKED_RECT locked = {};
    hr = texture.value->LockRect(0, &locked, nullptr, 0);
    if (hr != S_OK) return hr;
    const bool writable = locked.pBits && locked.Pitch >= static_cast<INT>(atlas::RowBytes);
    if (writable) {
        auto* destination = static_cast<unsigned char*>(locked.pBits);
        for (unsigned row = 0; row < atlas::BlockRows; ++row)
            std::memcpy(destination + static_cast<std::size_t>(row) * locked.Pitch,
                        atlas::Color.data() + row * atlas::RowBytes, atlas::RowBytes);
    }
    hr = texture.value->UnlockRect(0);
    return writable ? hr : E_UNEXPECTED;
}
} // namespace

struct Donor {
    Held<IDirect3DDevice9> device;
    Held<IDirect3DSurface9> target;
    Held<IDirect3DSurface9> depth;
    Held<IDirect3DTexture9> liveAtlas;
    Held<IDirect3DStateBlock9> state;
};

namespace {
bool HoldBoundAtlas(IDirect3DDevice9& device, IDirect3DTexture9* verifiedTexture,
                    Held<IDirect3DTexture9>& liveAtlas) noexcept {
    Held<IDirect3DBaseTexture9> stage0;
    if (device.GetTexture(0, &stage0.value) != S_OK || stage0.value != verifiedTexture)
        return false;
    // Transfer the GetTexture reference to the exact interface supplied by the bridge.
    liveAtlas.value = verifiedTexture;
    stage0.value = nullptr;
    return true;
}

Donor* CaptureDonor(IDirect3DTexture9* verifiedTexture, bool holdAtlas) noexcept {
    if (!verifiedTexture) return nullptr;
    auto* donor = new (std::nothrow) Donor;
    if (!donor) return nullptr;
    auto& device = donor->device.value;
    DWORD fvf = 0;
    if (verifiedTexture->GetDevice(&device) == S_OK && device &&
        device->GetFVF(&fvf) == S_OK && fvf == VertexFormat &&
        device->GetRenderTarget(0, &donor->target.value) == S_OK && donor->target.value &&
        device->GetDepthStencilSurface(&donor->depth.value) == S_OK && donor->depth.value &&
        (!holdAtlas || HoldBoundAtlas(*device, verifiedTexture, donor->liveAtlas)) &&
        device->CreateStateBlock(D3DSBT_ALL, &donor->state.value) == S_OK && donor->state.value)
        return donor;
    delete donor;
    return nullptr;
}

Result SubmitWithAtlas(const Donor& donor, const Vertex* vertices, const std::uint16_t* indices,
                       Begin begin, End end, const wire::Context& context,
                       IDirect3DTexture9* texture) noexcept {
    if (!vertices || !indices || !begin || !end) return {"arguments", E_INVALIDARG};
    auto& device = *donor.device.value;
    Held<IDirect3DSurface9> target, depth;
    if (device.GetRenderTarget(0, &target.value) != S_OK || target.value != donor.target.value ||
        device.GetDepthStencilSurface(&depth.value) != S_OK || depth.value != donor.depth.value)
        return {"scene-target-changed", S_FALSE};

    Held<IDirect3DTexture9> uploaded;
    if (!texture) {
        const HRESULT upload = Upload(device, uploaded);
        if (upload != S_OK) return {"atlas-upload", upload};
        texture = uploaded.value;
    }
    Held<IDirect3DStateBlock9> prior;
    const HRESULT capture = device.CreateStateBlock(D3DSBT_ALL, &prior.value);
    if (capture != S_OK || !prior.value)
        return {"original-state-capture", capture == S_OK ? E_UNEXPECTED : capture};

    // The state block restores the source declaration and terrain camera.
    // Do not call SetFVF here: the bridge's separate FVF cache is not captured.
    Result result = {"terrain-state-apply", donor.state.value->Apply()};
    if (result.operation == S_OK) {
        result.phase = "atlas-stage-bind";
        result.operation = device.SetTexture(0, texture);
    }
    if (result.operation == S_OK) {
        std::uint64_t token = 0;
        result.phase = "owned-scope-begin";
        result.operation = begin(texture, &context, &token);
        if (result.operation == S_OK && !token) result.operation = E_UNEXPECTED;
        if (result.operation == S_OK) {
            result.phase = "draw-indexed-up";
            result.drawCalled = true;
            result.operation = device.DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0,
                static_cast<UINT>(topology::CornerCount), static_cast<UINT>(topology::MaxIndices / 3),
                indices, D3DFMT_INDEX16, vertices, static_cast<UINT>(sizeof(Vertex)));
        }
        if (token) {
            result.endCalled = true;
            result.end = end(token);
        }
    }
    result.restoreCalled = true;
    result.restore = prior.value->Apply();
    return result;
}

} // namespace

Donor* Capture(IDirect3DTexture9* verifiedTexture) noexcept {
    return CaptureDonor(verifiedTexture, false);
}

Donor* CaptureAtlas(IDirect3DTexture9* verifiedTexture) noexcept {
    return CaptureDonor(verifiedTexture, true);
}

void Release(Donor* donor) noexcept { delete donor; }

Result Submit(const Donor& donor, const Vertex* vertices, const std::uint16_t* indices,
              Begin begin, End end) noexcept {
    constexpr wire::Context context = {sizeof(wire::Context), wire::Version, wire::OrdinaryBasePass,
        wire::DrawContext | wire::AtlasContext, atlas::Block, float(atlas::GridX * 160u),
        float(atlas::GridZ * 160u), atlas::GridX, atlas::GridZ, 0, 1, .75f, .75f, 0, 0, 0, 0, 0};
    return SubmitWithAtlas(donor, vertices, indices, begin, end, context, nullptr);
}

Result SubmitAtlas(const Donor& donor, const Vertex* vertices, const std::uint16_t* indices,
                   Begin begin, End end) noexcept {
    if (!donor.liveAtlas.value) return {"atlas-donor", E_INVALIDARG};
    constexpr wire::Context context = {sizeof(wire::Context), wire::Version, wire::OrdinaryBasePass,
        wire::DrawContext | wire::AtlasContext, 54u, 2240.f, 2240.f, 14, 14, 0, 1,
        .25f, .25f, 0, 0, 0, 0, 0};
    return SubmitWithAtlas(donor, vertices, indices, begin, end, context, donor.liveAtlas.value);
}

} // namespace bw_inland_block64_fallback_v1
