#pragma once

#include "SynchronousGenerationJoinV1.h"

struct IDirect3DTexture9;

namespace bw_live_metadata {

using GenerationBackendQuery = HRESULT (WINAPI*)(IDirect3DDevice7*, IDirectDrawSurface7*, IDirect3DTexture9**);

// Supply the already verified B237 owned-texture accessor after bootstrap.
// The producer callback proves and snapshots active Land1 inputs.
bool configureSynchronousGeneration(GenerationBackendQuery query) noexcept;

// The caller holds the stage-zero surface and backend returned by that
// accessor. Lookup and linking each read fresh host authority.
bool readSynchronousGeneration(IDirect3DDevice7* device, IDirectDrawSurface7* surface,
                               IDirect3DTexture9* backend, std::uintptr_t canonicalBlock,
                               bw_primary_generation_v1::Recipe& owned,
                               bw_primary_generation_v1::LandInputs* land = nullptr) noexcept;
bool linkSynchronousGeneration(IDirect3DDevice7* device, IDirectDrawSurface7* surface,
                               IDirect3DTexture9* backend, std::uintptr_t canonicalBlock,
                               bw_primary_generation_v1::GenerationIdentity registered,
                               bw_primary_terrain_v2::Context& context) noexcept;

} // namespace bw_live_metadata
