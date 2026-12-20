#pragma once

#include <windows.h>
#include "PrimaryTerrainContextV2.h"

struct IDirect3DTexture9;

namespace bw_inland_block64_fallback_v1 {

struct Vertex {
    float x, y, z;
    std::uint32_t diffuse, specular;
    float u, v;
};
static_assert(sizeof(Vertex) == 28);

using Begin = HRESULT (WINAPI*)(IDirect3DTexture9*, const bw_primary_terrain_v2::Context*, std::uint64_t*);
using End = HRESULT (WINAPI*)(std::uint64_t);

// The owning thread holds this only within the original D3D7 scene.
struct Donor;
Donor* Capture(IDirect3DTexture9* verifiedTexture) noexcept;
Donor* CaptureAtlas(IDirect3DTexture9* verifiedTexture) noexcept;
void Release(Donor*) noexcept;

struct Result {
    const char* phase;
    HRESULT operation;
    HRESULT end = S_FALSE;
    HRESULT restore = S_FALSE;
    bool drawCalled = false;
    bool endCalled = false;
    bool restoreCalled = false;
};

Result Submit(const Donor&, const Vertex*, const std::uint16_t*, Begin, End) noexcept;
Result SubmitAtlas(const Donor&, const Vertex*, const std::uint16_t*, Begin, End) noexcept;

} // namespace bw_inland_block64_fallback_v1
