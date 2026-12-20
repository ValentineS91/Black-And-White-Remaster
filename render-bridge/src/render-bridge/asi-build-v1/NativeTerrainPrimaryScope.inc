// Additive current-a7 pass2 primary ownership. No native instruction is patched.
#include "PrimaryTerrainContextV2.h"
#include "NativeTerrainPrimaryBodyPins.h"
#include "NativeTerrainPrimaryComponentPins.h"
#include "NativeTerrainPrimaryContext.inc"
#include "CombinedWeightBridgeV1.h"
#include "PrimaryTerrainWeightDrawV1.h"
#include "TerrainWeightTextureV1.h"
#include "CanonicalMaskV1.h"
#include "CanonicalLandInputsV1.h"
#include "SharedTerrainSlopeV1.h"
#include "NativeSharedSlopeFieldV1.h"

namespace native_terrain_primary_v1 {
namespace wire = bw_primary_terrain_v2;
using QueryFn = HRESULT (WINAPI*)(IDirect3DDevice7*, IDirectDrawSurface7*, IDirect3DTexture9**);
using BeginFn = HRESULT (WINAPI*)(IDirect3DTexture9*, const wire::Context*, uint64_t*);
static bool enabled = false, ready = false, landscapeBodyValid = false, ordinaryBodyValid = false;
static QueryFn query = nullptr;
static BeginFn begin = nullptr;
using RegisterWeightsFn = HRESULT (WINAPI*)(IDirect3DTexture9*, const wire::Context*, const void*, uint32_t, uint32_t*);
using BeginWeightedFn = HRESULT (WINAPI*)(IDirect3DTexture9*, const wire::Context*, uint32_t, uint64_t*);
static RegisterWeightsFn registerWeights = nullptr;
static BeginWeightedFn beginWeighted = nullptr;
static RegisterWeightsFn registerCanonicalMask = nullptr;
static BeginWeightedFn beginCanonicalMask = nullptr;
using RegisterSlopeFn = HRESULT (WINAPI*)(IDirect3DTexture9*, const wire::Context*,
    uint32_t, uint64_t, const void*, uint32_t, uint32_t*);
using BeginSlopeFn = HRESULT (WINAPI*)(IDirect3DTexture9*, const wire::Context*,
    uint32_t, uint64_t, uint32_t, uint64_t*);
static RegisterSlopeFn registerSharedSlope = nullptr;
static BeginSlopeFn beginSharedSlope = nullptr;
static DWORD canonicalMaskThread = 0;
static ShadowRoleBeginFn suppress = nullptr;
static ShadowRoleEndFn end = nullptr;
static HMODULE heldWrapper = nullptr, heldClient = nullptr;
static thread_local unsigned depth = 0;
static volatile LONG logged[5] = {};

static bool ExactBody(const NativeTerrainPrimaryBodyPin& pin) {
    unsigned char bytes[4531], digest[32];
    if (!pin.bytes || pin.bytes > sizeof(bytes)
        || !nl::SafeRead(bytes, reinterpret_cast<const void*>(pin.address), pin.bytes)) return false;
    BCRYPT_ALG_HANDLE algorithm = nullptr; BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0;
    if (ok) ok = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    if (ok) ok = BCryptHashData(hash, bytes, static_cast<ULONG>(pin.bytes), 0) >= 0;
    if (ok) ok = BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!ok) return false;
    char actual[65];
    for (unsigned i = 0; i < sizeof(digest); ++i) sprintf_s(actual + 2*i, 3, "%02x", digest[i]);
    actual[64] = 0;
    return strcmp(actual, pin.sha256) == 0;
}
static void Configure(const wchar_t* configuration) {
    enabled = GetPrivateProfileIntW(L"diagnostics", L"terrain_primary_material", 0, configuration) == 1;
}
static void Initialize() {
    if (!enabled) return;
    ShadowOwnerGuard guard;
    const uintptr_t image = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    nl::Configure(true, image);
    landscapeBodyValid = image == 0x00400000 && native_terrain_owned_v1::LoadedBodyMatches();
    ordinaryBodyValid = image == 0x00400000;
    for (const auto& pin : NativeTerrainPrimaryBodies) ordinaryBodyValid = ordinaryBodyValid && ExactBody(pin);
    HMODULE wrapper = nullptr, client = nullptr;
    bool ok = nl::bodyValid && landscapeBodyValid && ordinaryBodyValid
        && GetModuleHandleExW(0, L"dxwrapper.dll", &wrapper) != 0;
    if (ok) ok = GetModuleHandleExW(0, L"d3d9.dll", &client) != 0;
    if (ok) ok = ShadowRoleModuleMatches(wrapper, NativeTerrainPrimaryWrapperSHA256)
        && ShadowRoleModuleMatches(client, NativeTerrainPrimaryClientSHA256);
    ShadowRoleAbiFn abi = nullptr;
    if (ok) {
        query = reinterpret_cast<QueryFn>(GetProcAddress(wrapper, "BWGetOwnedPrimaryTerrainSurface7Texture9V2"));
        abi = reinterpret_cast<ShadowRoleAbiFn>(GetProcAddress(client, "RemixBridgeOwnedTerrainAbiV2"));
        begin = reinterpret_cast<BeginFn>(GetProcAddress(client, "RemixBridgeBeginOwnedTerrainDrawV2"));
        suppress = reinterpret_cast<ShadowRoleBeginFn>(GetProcAddress(client, "RemixBridgeBeginOwnedDrawV1"));
        end = reinterpret_cast<ShadowRoleEndFn>(GetProcAddress(client, "RemixBridgeEndOwnedDrawV1"));
        ok = query && abi && begin && suppress && end && abi() == wire::Abi;
    }
    if (ok) {
        registerWeights = reinterpret_cast<RegisterWeightsFn>(GetProcAddress(client, "RemixBridgeRegisterTerrainWeightsV1"));
        beginWeighted = reinterpret_cast<BeginWeightedFn>(GetProcAddress(client, "RemixBridgeBeginWeightedTerrainDrawV1"));
        registerCanonicalMask = reinterpret_cast<RegisterWeightsFn>(GetProcAddress(client,
            "RemixBridgeRegisterCanonicalTerrainMaskV1"));
        beginCanonicalMask = reinterpret_cast<BeginWeightedFn>(GetProcAddress(client,
            "RemixBridgeBeginCanonicalTerrainMaskDrawV1"));
        registerSharedSlope = reinterpret_cast<RegisterSlopeFn>(GetProcAddress(client,
            "RemixBridgeRegisterSharedTerrainSlopeV1"));
        beginSharedSlope = reinterpret_cast<BeginSlopeFn>(GetProcAddress(client,
            "RemixBridgeBeginSharedTerrainSlopeDrawV1"));
        canonicalMaskThread = GetCurrentThreadId();
        heldWrapper = wrapper; heldClient = client; ready = true;
    }
    else {
        query = nullptr; begin = nullptr; suppress = nullptr; end = nullptr;
        if (client) FreeLibrary(client);
        if (wrapper) FreeLibrary(wrapper);
    }
}
struct Context {
    IDirectDrawSurface7* surface;
    IDirect3DTexture9* texture;
    uint64_t token;
    bool ownsDepth, admitted, suppressed, deferredAtlas;
    wire::Context metadata;
    uint64_t weightGeneration;
    uint32_t weightRecipe, weightRegistration;
    InlandTerrainDraw inland;
};
static void Record(const char* reason, const Context& c, HRESULT result) {
    if (!LogFile) return;
    const bool linked = (c.metadata.flags & wire::GenerationLinked) != 0;
    const bool weightEvent = strncmp(reason, "weight", 6) == 0;
    const unsigned bin = linked ? 3u : (weightEvent ? 4u : (c.admitted ? 2u : (c.metadata.flags ? 1u : 0u)));
    LONG ordinal = logged[bin];
    for (;;) {
        if (ordinal >= 16) return;
        const LONG observed = InterlockedCompareExchange(&logged[bin], ordinal + 1, ordinal);
        if (observed == ordinal) break;
        ordinal = observed;
    }
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"terrain-primary-native\",\"reason\":\"%s\",\"frame\":%ld,\"role\":8,\"block_index\":%u,\"native_pass\":%u,\"context_flags\":%u,\"generation_linked\":%s,\"weight_generation\":%llu,\"weight_recipe\":%u,\"weight_registration\":%u,\"token\":%llu,\"result\":%ld}\n",
        reason, Frames, c.metadata.blockIndex, c.metadata.nativePass, c.metadata.flags, linked ? "true" : "false",
        c.weightGeneration, c.weightRecipe, c.weightRegistration, c.token, result);
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
}
#include "NativeWeightedTerrainScopeV1.inc"
#include "NativeCanonicalTerrainMaskScopeV1.inc"
static bool Descriptor(const DDSURFACEDESC2& d) {
    const auto& p = d.ddpfPixelFormat;
    return d.dwSize == sizeof(d) && (d.dwWidth == 128 || d.dwWidth == 256)
        && d.dwHeight == d.dwWidth && p.dwSize == sizeof(p)
        && p.dwFlags == (DDPF_RGB | DDPF_ALPHAPIXELS) && p.dwRGBBitCount == 16
        && p.dwRBitMask == 0x0f00 && p.dwGBitMask == 0x00f0
        && p.dwBBitMask == 0x000f && p.dwRGBAlphaBitMask == 0xf000;
}
static wire::Context TransportContext(const DrawContext& draw) {
    wire::Context result = {};
    result.cbSize = sizeof(result); result.version = wire::Version;
    result.nativePass = wire::OrdinaryBasePass;
    result.flags = wire::DrawContext;
    result.blockIndex = draw.draw.blockIndex;
    result.originX = draw.draw.worldX; result.originZ = draw.draw.worldZ;
    result.gridX = draw.draw.gridX; result.gridZ = draw.draw.gridZ;
    result.geometryLod = draw.draw.lod; result.nativePageMode = draw.draw.pageMode;
    // Native base0 does not consume the stored atlas offsets. Invalid unused
    // atlas bytes cannot exclude an otherwise owned ordinary base submission.
    if (wire::Finite(draw.draw.atlasU) && wire::Finite(draw.draw.atlasV)) {
        result.flags |= wire::AtlasContext;
        result.atlasU = draw.draw.atlasU; result.atlasV = draw.draw.atlasV;
    }
    // landKey/generation/recipeId deliberately remain zero. The generic primary
    // material prototype cannot claim completed biome recipes or weights.
    return result;
}
static block64_fog::Snapshot CaptureInlandBlock64Fog() {
    namespace land = bw_native_shared_slope_field_v1::detail;
    block64_fog::Snapshot fog = {};
    DWORD fogEnabled = 0, fogEnabledAfter = 0;
    if (!land::readAt(&ReadCanonicalNative, 0xC37204u, fogEnabled) || !fogEnabled ||
        !land::readAt(&ReadCanonicalNative, 0xC37214u, fog.parameters) ||
        !land::readAt(&ReadCanonicalNative, 0xE9B6D8u, fog.scene))
        return {};

    // The native terrain camera can differ from the upcoming UI camera.
    std::array<float, 12> transform;
    float heightScale = 0.f;
    const bool haveDepth = land::readAt(&ReadCanonicalNative, 0xEA9E40u, transform) &&
        land::readAt(&ReadCanonicalNative, 0xC3720Cu, heightScale) && heightScale == .67f;
    if (!land::readAt(&ReadCanonicalNative, 0xC37204u, fogEnabledAfter) || fogEnabledAfter != fogEnabled)
        return {};
    fog.constantValid = true;
    if (haveDepth) {
        fog.depthX = transform[2];
        fog.depthY = transform[5];
        fog.depthZ = transform[8];
        fog.depthBias = transform[11];
        fog.distanceValid = block64_fog::DistanceInputsValid(fog);
    }
    return fog;
}

static bool HasInlandBlock64Identity(const pp::BlockFields& block) {
    namespace atlas = block64_atlas;
    return block.blockIndex == atlas::Block && block.gridX == static_cast<std::int32_t>(atlas::GridX) &&
        block.gridZ == static_cast<std::int32_t>(atlas::GridZ) &&
        block.worldX == float(atlas::GridX * 160u) && block.worldZ == float(atlas::GridZ * 160u);
}

static bool ReadNativeInlandBlock64(const void* slot, DrawContext& draw) {
    DWORD table = 0, count = 0;
    if (!ReadStackWord(slot, pp::CanonicalBlockOffset, draw.canonicalBlock) ||
        !ReadStackWord(slot, pp::DrawBlockOffset, draw.drawBlock) ||
        !ReadCanonicalNative(pp::BlockCount, &count, sizeof(count)) ||
        !pp::BlockTableIndex(block64_atlas::Block, count) ||
        !ReadCanonicalNative(pp::BlockTable + block64_atlas::Block * sizeof(DWORD), &table, sizeof(table)) ||
        draw.canonicalBlock != table || !ReadBlockFields(draw.canonicalBlock, draw.canonical) ||
        !HasInlandBlock64Identity(draw.canonical) ||
        !pp::CanonicalJoin(draw.drawBlock, draw.canonicalBlock, table, draw.canonical.sourceMode)) return false;
    draw.scratch = draw.drawBlock == pp::ScratchBlock;
    return true;
}

static const char* ReadInlandBlock64Vertices(
        std::array<block64_fallback::Vertex, block64_atlas::Heights.size()>& vertices,
        bool& reverseWinding, int& fogMode) {
    namespace land = bw_native_shared_slope_field_v1::detail;
    namespace atlas = block64_atlas;
    std::array<std::uint8_t, atlas::LandLookup.size()> lookup;
    DWORD address = 0, winding = 0;
    pp::BlockFields block = {};
    std::array<DWORD, 2> atlasPixels;
    if (!land::scalarLand1(&ReadCanonicalNative))
        return "land1-scalars";
    if (!land::readAt(&ReadCanonicalNative, 0xE9C964u, lookup) || lookup != atlas::LandLookup)
        return "land1-lookup";
    if (!land::readAt(&ReadCanonicalNative, pp::BlockTable + atlas::Block * sizeof(DWORD), address) ||
        address == pp::ScratchBlock || !ReadBlockFields(address, block) || !HasInlandBlock64Identity(block))
        return "block64-record";
    if (block.atlasU != .75f || block.atlasV != .75f ||
        !land::readAt(&ReadCanonicalNative, address + 0x9ccu, atlasPixels) ||
        atlasPixels[0] != 192 || atlasPixels[1] != 192)
        return "block64-atlas";

    std::uint32_t mode = 0, modeNow = 0;
    if (!land::readAt(&ReadCanonicalNative, address + 0x940u, mode) || mode > 2u)
        return "block64-fog-mode";
    fogMode = static_cast<int>(mode);
    const auto& fog = InlandBlock64Scene.fog;
    if (!block64_fog::Supported(fog, mode))
        return "block64-fog-inputs";
    if (!land::readAt(&ReadCanonicalNative, 0xFA92DCu, winding))
        return "block64-winding";

    std::array<std::array<std::uint8_t, 8>, atlas::Heights.size()> corners;
    std::array<DWORD, 256> diffuse;
    DWORD tableNow = 0;
    if (!land::readAt(&ReadCanonicalNative, address, corners) ||
        !land::readAt(&ReadCanonicalNative, 0xEDD90Cu, diffuse))
        return "block64-source-read";
    if (!land::readAt(&ReadCanonicalNative, pp::BlockTable + atlas::Block * sizeof(DWORD), tableNow) ||
        tableNow != address || !land::scalarLand1(&ReadCanonicalNative) ||
        !land::readAt(&ReadCanonicalNative, address + 0x940u, modeNow) || modeNow != mode)
        return "block64-source-changed";

    namespace topology = bw_canonical_inland_terrain_topology_v1;
    constexpr auto side = topology::generation::CornerSide;
    const auto uv = [](std::size_t cell) { return 4.f / 255.f + .96875f * float(cell) / 16.f; };
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const auto& corner = corners[i];
        const auto flags = land::unpack<std::uint16_t>(corner, 6);
        if (corner[4] != atlas::Heights[i] || ((flags ^ atlas::Flags[i]) & topology::TopologyFlags))
            return "block64-topology";
        // 874AA0's reviewed scalar path. Every pinned Block64 height is greater than 3.
        auto& vertex = vertices[i];
        vertex = {float(atlas::GridX * 160u + (i / side) * 10u), float(corner[4]) * .67f,
                  float(atlas::GridZ * 160u + (i % side) * 10u), diffuse[corner[3]],
                  land::unpack<std::uint32_t>(corner, 0) | 0xff000000u, uv(i % side), uv(i / side)};
        if (!block64_fog::Apply(fog, mode, vertex.x, corner[4], vertex.z, vertex.diffuse, vertex.specular))
            return "block64-fog-color";
    }
    reverseWinding = winding != 0;
    return nullptr;
}

static const char* InlandBlock64SeamName(InlandBlock64Seam seam) {
    return seam == InlandBlock64Seam::Orthographic ? "orthographic" : "end-scene";
}

static bool SampleInlandBlock64Event(volatile LONG& count, volatile LONG& lastFrame,
                                     LONG frame, bool periodic) {
    if (!LogFile) return false;
    const bool first = InterlockedIncrement(&count) <= 4;
    if (!periodic) return first;
    const LONG prior = InterlockedCompareExchange(&lastFrame, 0, 0);
    if (frame > prior && (first || frame - prior >= 240))
        return InterlockedCompareExchange(&lastFrame, frame, prior) == prior || first;
    return first;
}

enum class InlandBlock64Skip : unsigned {
    SceneChanged, OrthographicSeen, OrdinaryPresent, DonorMissing, ScopeUnavailable, Count
};

static void RecordInlandBlock64Skip(InlandBlock64Seam seam, InlandBlock64Skip cause) {
    static constexpr const char* reasons[] = {
        "scene-frame-changed", "orthographic-already-observed", "ordinary64-present",
        "missing-donor", "scope-unavailable"
    };
    constexpr auto causes = static_cast<unsigned>(InlandBlock64Skip::Count);
    static_assert(sizeof(reasons) / sizeof(*reasons) == causes);
    static volatile LONG counts[2][causes] = {}, lastFrames[2][causes] = {};
    const auto lane = static_cast<unsigned>(seam), reason = static_cast<unsigned>(cause);
    const auto& scene = InlandBlock64Scene;
    if (SampleInlandBlock64Event(counts[lane][reason], lastFrames[lane][reason], scene.frame, true)) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"canonical-inland-block64-seam-v3\",\"block\":64,"
            "\"frame\":%ld,\"seam\":\"%s\",\"skip\":\"%s\",\"ordinary64\":%s,"
            "\"donor\":%s,\"orthographic_seen\":%s}\n",
            scene.frame, InlandBlock64SeamName(seam), reasons[reason], scene.ordinary64 ? "true" : "false",
            scene.donor ? "true" : "false", scene.orthographicSeen ? "true" : "false");
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}

static void SubmitInlandBlock64AtSeam(IDirect3DDevice7* device, InlandBlock64Seam seam) {
    auto& scene = InlandBlock64Scene;
    if (!IsInlandBlock64Scene(device)) {
        if (scene.device && scene.device == device)
            RecordInlandBlock64Skip(seam, InlandBlock64Skip::SceneChanged);
        return;
    }
    const bool orthographic = seam == InlandBlock64Seam::Orthographic;
    const bool firstOrthographic = orthographic && !scene.orthographicSeen;
    if (orthographic) scene.orthographicSeen = true;
    if (scene.attempted) return;
    if (!orthographic && scene.orthographicSeen) {
        RecordInlandBlock64Skip(seam, InlandBlock64Skip::OrthographicSeen);
        return;
    }
    if (scene.ordinary64 || !scene.donor || !enabled || !ready || depth ||
        ShadowRoleDepth || native_terrain_owned_v1::depth ||
        InterlockedCompareExchange(&InlandBlock64StateFailed, 0, 0)) {
        if (!orthographic || firstOrthographic) {
            const auto cause = scene.ordinary64 ? InlandBlock64Skip::OrdinaryPresent :
                (!scene.donor ? InlandBlock64Skip::DonorMissing : InlandBlock64Skip::ScopeUnavailable);
            RecordInlandBlock64Skip(seam, cause);
        }
        return;
    }
    ShadowOwnerGuard guard;
    InlandBlock64Scene.attempted = true;
    namespace topology = bw_canonical_inland_terrain_topology_v1;
    static constexpr auto forward = topology::build(block64_atlas::Flags, 0, false);
    static constexpr auto reversed = topology::build(block64_atlas::Flags, 0, true);
    static_assert(forward.indexCount == topology::MaxIndices && reversed.indexCount == topology::MaxIndices);
    std::array<block64_fallback::Vertex, topology::CornerCount> vertices;
    bool reverseWinding = false;
    int fogMode = -1;
    const char* refusal = ReadInlandBlock64Vertices(vertices, reverseWinding, fogMode);
    block64_fallback::Result result = {refusal, S_FALSE};
    if (!refusal) {
        const auto& mesh = reverseWinding ? reversed : forward;
        result = block64_fallback::Submit(*InlandBlock64Scene.donor, vertices.data(),
                                          mesh.indices.data(), begin, end);
    }
    block64_fallback::Release(InlandBlock64Scene.donor);
    InlandBlock64Scene.donor = nullptr;
    if ((result.restoreCalled && result.restore != S_OK) ||
        (result.endCalled && result.end != S_OK))
        InterlockedExchange(&InlandBlock64StateFailed, 1);
    static volatile LONG fallbackLogCounts[2][2] = {}, lastFrames[2][2] = {};
    const auto lane = static_cast<unsigned>(seam);
    const unsigned bucket = result.drawCalled && result.operation == S_OK ? 1u : 0u;
    if (SampleInlandBlock64Event(fallbackLogCounts[lane][bucket], lastFrames[lane][bucket],
                                scene.frame, bucket != 0u)) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"canonical-inland-block64-fallback-v3\",\"block\":64,"
            "\"frame\":%ld,\"seam\":\"%s\",\"fog_mode\":%d,\"phase\":\"%s\",\"result\":%ld,\"scope_end\":%ld,\"state_restore\":%ld,"
            "\"draw_called\":%s,\"scope_end_called\":%s,\"state_restore_called\":%s,"
            "\"vertices\":289,\"indices\":1536}\n",
            scene.frame, InlandBlock64SeamName(seam), fogMode, result.phase, result.operation, result.end, result.restore,
            result.drawCalled ? "true" : "false", result.endCalled ? "true" : "false",
            result.restoreCalled ? "true" : "false");
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}

// Land1 scalar terrain and atlas table from 8015D0/801725 and 804C60.
static bool HasInlandBlock54Identity(const pp::BlockFields& block) {
    return block.blockIndex == 54u && block.gridX == 14 && block.gridZ == 14 &&
        block.worldX == 2240.f && block.worldZ == 2240.f;
}

struct InlandBlock54Source {
    DWORD block, record, selector, recipe, surface;
};

static bool ReadInlandBlock54Source(InlandBlock54Source& source) {
    namespace land = bw_native_shared_slope_field_v1::detail;
    pp::BlockFields fields = {};
    DWORD count = 0, atlasCount = 0, atlasSlot = 0, atlasId = 0, selectorRecipe = 0, selectorType = 0, holder = 0;
    std::array<DWORD, 2> pixels;
    return land::scalarLand1(&ReadCanonicalNative) &&
        land::readAt(&ReadCanonicalNative, pp::BlockCount, count) && pp::BlockTableIndex(54u, count) &&
        land::readAt(&ReadCanonicalNative, pp::BlockTable + 54u * sizeof(DWORD), source.block) &&
        ReadBlockFields(source.block, fields) && HasInlandBlock54Identity(fields) && !fields.lod &&
        fields.atlasU == .25f && fields.atlasV == .25f &&
        land::readAt(&ReadCanonicalNative, source.block + 0x9ccu, pixels) &&
        pixels == std::array<DWORD, 2>{64u, 64u} &&
        land::readAt(&ReadCanonicalNative, source.block + 0x9c0u, source.record) &&
        source.record && !(source.record & 3u) && source.record <= UINT32_MAX - 0x10u &&
        land::readAt(&ReadCanonicalNative, 0xE9CD98u, atlasCount) && atlasCount == 7u &&
        land::readAt(&ReadCanonicalNative, 0xE9A2A4u, atlasSlot) && atlasSlot == source.record &&
        land::readAt(&ReadCanonicalNative, source.record + 0xcu, atlasId) && atlasId == 3u &&
        land::readAt(&ReadCanonicalNative, source.record, source.recipe) && source.recipe &&
        !(source.recipe & 3u) && source.recipe <= UINT32_MAX - 8u &&
        land::readAt(&ReadCanonicalNative, source.recipe + 4u, holder) && holder && !(holder & 3u) &&
        land::readAt(&ReadCanonicalNative, holder, source.surface) && source.surface &&
        land::readAt(&ReadCanonicalNative, source.record + 4u, source.selector) &&
        source.selector && !(source.selector & 3u) && source.selector <= UINT32_MAX - 0x10u &&
        land::readAt(&ReadCanonicalNative, source.selector, selectorType) && selectorType == 14u &&
        land::readAt(&ReadCanonicalNative, source.selector + 8u, selectorRecipe) && selectorRecipe == source.recipe;
}

static bool SelectedInlandBlock54Atlas(const InlandBlock54Source& source) {
    namespace land = bw_native_shared_slope_field_v1::detail;
    DWORD selected = 0, textureEnabled = 0;
    return land::readAt(&ReadCanonicalNative, 0xC38714u, textureEnabled) && textureEnabled &&
        land::readAt(&ReadCanonicalNative, 0xECA64Cu, selected) && selected == source.selector;
}

static bool ReadNativeInlandBlock54(const void* slot, DrawContext& draw) {
    namespace land = bw_native_shared_slope_field_v1::detail;
    DWORD address = 0, count = 0;
    if (!ReadStackWord(slot, pp::CanonicalBlockOffset, draw.canonicalBlock) ||
        !land::readAt(&ReadCanonicalNative, pp::BlockTable + 54u * sizeof(DWORD), address) ||
        address != draw.canonicalBlock ||
        !land::readAt(&ReadCanonicalNative, pp::BlockCount, count) || !pp::BlockTableIndex(54u, count) ||
        !ReadBlockFields(address, draw.canonical) || !HasInlandBlock54Identity(draw.canonical) ||
        !ReadStackWord(slot, pp::DrawBlockOffset, draw.drawBlock) ||
        !pp::CanonicalJoin(draw.drawBlock, draw.canonicalBlock, address, draw.canonical.sourceMode)) return false;
    draw.scratch = draw.drawBlock == pp::ScratchBlock;
    if (!draw.scratch) draw.draw = draw.canonical;
    return true;
}

static void CaptureInlandBlock54Donor(const Context& donorContext) {
    namespace land = bw_native_shared_slope_field_v1::detail;
    auto& scene = InlandBlock64Scene.block54;
    if (scene.ordinarySeen || scene.attempted || scene.orthographicSeen || scene.donor ||
        !donorContext.texture || !donorContext.surface || donorContext.metadata.nativePageMode != 1u) return;
    ShadowOwnerGuard guard;
    InlandBlock54Source source = {};
    DWORD donorRecord = 0, winding = 0;
    scene.captureRefusal = "atlas-record-refused";
    if (!ReadInlandBlock54Source(source) || !donorContext.inland.nativeBlock ||
        !land::readAt(&ReadCanonicalNative, donorContext.inland.nativeBlock + 0x9c0u, donorRecord) ||
        donorRecord != source.record) return;
    scene.captureRefusal = "atlas-stage0-refused";
    if (!SelectedInlandBlock54Atlas(source) ||
        source.surface != reinterpret_cast<std::uintptr_t>(donorContext.surface)) return;
    scene.captureRefusal = "atlas-state-refused";
    if (!land::readAt(&ReadCanonicalNative, 0xFA92DCu, winding)) return;
    scene.donor = block64_fallback::CaptureAtlas(donorContext.texture);
    if (scene.donor) {
        scene.record = source.record;
        scene.selector = source.selector;
        scene.recipe = source.recipe;
        donorContext.surface->AddRef();
        scene.surface = donorContext.surface;
        scene.reverseWinding = winding != 0;
        scene.fog = CaptureInlandBlock64Fog();
    }
}

static const char* ReadInlandAtlasVertices(const InlandTerrainTile& tile, DWORD block,
        const block64_fog::Snapshot& fog, float atlasU, float atlasV,
        std::array<block64_fallback::Vertex, bw_canonical_inland_terrain_topology_v1::CornerCount>& vertices) {
    namespace land = bw_native_shared_slope_field_v1::detail;
    namespace topology = bw_canonical_inland_terrain_topology_v1;
    DWORD lowAlpha = 0, fogMode = 0;
    std::array<std::array<std::uint8_t, 8>, topology::CornerCount> corners;
    std::array<DWORD, 256> diffuse;
    if (!land::readAt(&ReadCanonicalNative, block + 0x928u, lowAlpha) ||
        !land::readAt(&ReadCanonicalNative, block + 0x940u, fogMode) ||
        !block64_fog::Supported(fog, fogMode) ||
        !land::readAt(&ReadCanonicalNative, block, corners) ||
        !land::readAt(&ReadCanonicalNative, 0xEDD90Cu, diffuse))
        return "native-fog-or-corners";
    constexpr auto side = topology::generation::CornerSide;
    const auto uv = [](float origin, std::size_t cell) {
        return origin + 1.f / 255.f + .2421875f * float(cell) / 16.f;
    };
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const auto& corner = corners[i];
        const auto flags = land::unpack<std::uint16_t>(corner, 6);
        if (corner[4] != tile.heights[i] || ((flags ^ tile.flags[i]) & topology::TopologyFlags))
            return "native-topology";
        const int height = corner[4] < 4u ? 0 : corner[4];
        const auto specular = (land::unpack<std::uint32_t>(corner, 0) & 0x00ffffffu) |
            ((lowAlpha && corner[4] <= 1u) ? 0u : 0xff000000u);
        auto& vertex = vertices[i];
        vertex = {float(tile.gridX * 160u) + float(i / side) * 10.f, float(height) * .67f,
                  float(tile.gridZ * 160u) + float(i % side) * 10.f, diffuse[corner[3]], specular,
                  uv(atlasU, i % side), uv(atlasV, i / side)};
        if (!block64_fog::Apply(fog, fogMode, vertex.x, height, vertex.z, vertex.diffuse, vertex.specular))
            return "native-fog-color";
    }
    return nullptr;
}

static const char* ReadInlandBlock54Vertices(
        const InlandTerrainTile& tile, const InlandBlock54Frame& scene,
        std::array<block64_fallback::Vertex, bw_canonical_inland_terrain_topology_v1::CornerCount>& vertices) {
    InlandBlock54Source source = {};
    if (!ReadInlandBlock54Source(source) || source.record != scene.record || source.selector != scene.selector ||
        source.recipe != scene.recipe || source.surface != reinterpret_cast<std::uintptr_t>(scene.surface))
        return "atlas-source";
    return ReadInlandAtlasVertices(tile, source.block, scene.fog, .25f, .25f, vertices);
}

static void SubmitInlandBlock54AtSeam(IDirect3DDevice7* device, InlandBlock64Seam seam) {
    if (!IsInlandBlock64Scene(device)) return;
    auto& scene = InlandBlock64Scene.block54;
    if (scene.orthographicSeen || scene.attempted) return;
    scene.orthographicSeen = seam == InlandBlock64Seam::Orthographic;
    scene.attempted = true;
    if (!enabled || !ready || depth || ShadowRoleDepth ||
        native_terrain_owned_v1::depth || InterlockedCompareExchange(&InlandBlock64StateFailed, 0, 0)) return;

    ShadowOwnerGuard guard;
    namespace topology = bw_canonical_inland_terrain_topology_v1;
    constexpr auto* tile = bw_canonical_inland_terrain_data_v1::tile(54u);
    static_assert(tile && tile->indexCount == topology::MaxIndices);
    static constexpr auto forward = topology::build(tile->flags, 0, false);
    static constexpr auto reverse = topology::build(tile->flags, 0, true);
    static_assert(forward.indexCount == topology::MaxIndices && reverse.indexCount == topology::MaxIndices);
    std::array<block64_fallback::Vertex, topology::CornerCount> vertices;
    const char* refusal = "ordinary-draw-present";
    if (!scene.ordinarySeen)
        refusal = scene.donor ? ReadInlandBlock54Vertices(*tile, scene, vertices) :
            (scene.captureRefusal ? scene.captureRefusal : "atlas-donor-missing");
    block64_fallback::Result result = {refusal, S_FALSE};
    if (!refusal) {
        const auto& mesh = scene.reverseWinding ? reverse : forward;
        result = block64_fallback::SubmitAtlas(*scene.donor, vertices.data(), mesh.indices.data(), begin, end);
    }
    block64_fallback::Release(scene.donor);
    scene.donor = nullptr;
    if ((result.restoreCalled && result.restore != S_OK) || (result.endCalled && result.end != S_OK))
        InterlockedExchange(&InlandBlock64StateFailed, 1);

    static volatile LONG samples[2] = {}, lastFrame[2] = {};
    const bool success = result.drawCalled && result.operation == S_OK && result.end == S_OK && result.restore == S_OK;
    const auto lane = success ? 1u : 0u;
    const LONG frame = InlandBlock64Scene.frame;
    if (SampleInlandBlock64Event(samples[lane], lastFrame[lane], frame, true)) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"canonical-inland-block54-live-atlas-v1\",\"frame\":%ld,\"seam\":\"%s\","
            "\"phase\":\"%s\",\"result\":%ld,\"end\":%ld,\"restore\":%ld,\"drawn\":%s}\n",
            frame, InlandBlock64SeamName(seam), result.phase, result.operation, result.end, result.restore,
            result.drawCalled ? "true" : "false");
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
}

static constexpr bool DirectGeneratedSourceMode(DWORD mode) {
    // 877210 selects these three direct modes each frame; 1 and 3 use the scratch block.
    return mode == 0u || mode == 2u || mode == 4u;
}

namespace block16 = bw_canonical_inland_block16_dry_data_v1;
static constexpr InlandTerrainTile Block16Tile = {block16::Block, block16::GridX, block16::GridZ,
    block16::FullIndexCount, block16::FullForwardIndexDigest, block16::Heights, block16::Flags};

static constexpr InlandTerrainTile Block15Tile = {
    block15_pair::Block, block15_pair::GridX, block15_pair::GridZ, block15_pair::FullIndexCount,
    block15_pair::FullForwardIndexDigest, block15_pair::OriginalHeights, block15_pair::OriginalFlags
};

static bool Block15PairIdentity(const DrawContext& draw) {
    using namespace block15_pair;
    const auto exact = [](const pp::BlockFields& fields) {
        return fields.blockIndex == Block && fields.gridX == static_cast<int>(GridX) &&
            fields.gridZ == static_cast<int>(GridZ) && fields.worldX == OriginX && fields.worldZ == OriginZ &&
            fields.sourceMode == SourceMode && fields.pageMode == PageMode && !fields.lod &&
            fields.atlasU == AtlasU && fields.atlasV == AtlasV;
    };
    // 877210 sets the live source and page modes before 7FF610 chooses
    // the canonical record for mode 0. The retained Block 15 draw uses it directly.
    return !draw.scratch && draw.drawBlock == draw.canonicalBlock && exact(draw.canonical);
}

static InlandTerrainDraw ReadBlock15PairGrid(const DrawContext& draw, const void* vertices, DWORD count,
        const WORD* indices, DWORD indexCount, DWORD pass, const char*& refusal) {
    namespace land = bw_native_shared_slope_field_v1::detail;
    std::uint16_t liveVertices = 0;
    DWORD liveIndices = 0, stitch = 0, winding = 0;
    std::array<DWORD, 5> row;
    refusal = "block15-direct-source-identity";
    if (!Block15PairIdentity(draw) || !land::scalarLand1(&ReadCanonicalNative)) return {};
    refusal = "block15-native-grid-span";
    if (reinterpret_cast<std::uintptr_t>(vertices) != 0xE437E0u ||
        reinterpret_cast<std::uintptr_t>(indices) != 0xEA5DE0u ||
        count < block15_pair::payload::CornerCount || count > block15_pair::MaxNativeVertices ||
        !land::readAt(&ReadCanonicalNative, 0xEA9EA8u, liveVertices) || count != liveVertices ||
        !land::readAt(&ReadCanonicalNative, 0xEA9EA4u, liveIndices) || indexCount != liveIndices)
        return {};
    refusal = "block15-native-grid-topology";
    if (!land::readAt(&ReadCanonicalNative, draw.canonicalBlock + 0x93cu, stitch) || stitch ||
        !land::readAt(&ReadCanonicalNative, 0xE9A130u, row) ||
        std::any_of(row.begin(), row.end(), [](DWORD field) { return field != 0; }) ||
        !land::readAt(&ReadCanonicalNative, 0xFA92DCu, winding))
        return {};
    refusal = nullptr;
    return {&Block15Tile, draw.canonicalBlock, winding != 0, draw.drawBlock, draw.draw.pageMode, pass};
}

static const char* InlandGeneratedMode2PageRefusal(const DrawContext& draw, IDirectDrawSurface7* surface,
        const DDSURFACEDESC2& descriptor, DWORD count, DWORD indexCount) {
    namespace land = bw_native_shared_slope_field_v1::detail;
    namespace payload = bw_canonical_inland_payload_v2;
    const auto block = draw.draw.blockIndex;
    const bool target15 = block == block15_pair::Block;
    const bool target16 = block == block16::Block;
    const bool block26 = block == 26u;
    if (target15) {
        if (!surface || !Descriptor(descriptor)) return "block15-generated-page-descriptor";
        if (!Block15PairIdentity(draw)) return "block15-direct-source-identity";
    } else if (target16) {
        if (!surface || descriptor.dwWidth != 256u || draw.scratch || draw.drawBlock != draw.canonicalBlock ||
            draw.draw.lod || draw.canonical.lod || draw.draw.pageMode != 2u || draw.canonical.pageMode != 2u ||
            draw.draw.sourceMode != block16::SourceMode || draw.canonical.sourceMode != block16::SourceMode ||
            draw.draw.gridX != static_cast<int>(block16::GridX) || draw.draw.gridZ != static_cast<int>(block16::GridZ) ||
            draw.draw.atlasU != block16::AtlasU || draw.draw.atlasV != block16::AtlasV ||
            draw.canonical.atlasU != block16::AtlasU || draw.canonical.atlasV != block16::AtlasV)
            return "block16-generated-page-identity";
    } else if (!surface || descriptor.dwWidth != 256u || (block != 25u && !block26) ||
        (!block26 && (draw.scratch || draw.drawBlock != draw.canonicalBlock)) ||
        draw.draw.pageMode != 2u || draw.draw.lod || draw.canonical.lod ||
        draw.draw.gridX != 11 || draw.draw.gridZ != (block26 ? 14 : 13) ||
        draw.draw.atlasU != (block26 ? .25f : 0.f) || draw.draw.atlasV != .50f ||
        (block26 && (draw.draw.atlasU != draw.canonical.atlasU || draw.draw.atlasV != draw.canonical.atlasV ||
            draw.draw.pageMode != draw.canonical.pageMode))) return "generated-page-identity";
    const bool validSource = DirectGeneratedSourceMode(draw.canonical.sourceMode) ||
        (block26 && draw.scratch && pp::ScratchMode(draw.canonical.sourceMode));
    if (!validSource || draw.draw.sourceMode != draw.canonical.sourceMode)
        return "generated-page-source-mode";
    DWORD liveIndices = 0, pending = 0;
    if (((target15 || target16 || block26) ? count < payload::CornerCount : count != payload::CornerCount) ||
        !land::readAt(&ReadCanonicalNative, 0xEA9EA4u, liveIndices) || indexCount != liveIndices)
        return "generated-page-live-counts";
    if (!land::readAt(&ReadCanonicalNative, draw.canonicalBlock + 0x92cu, pending) || pending ||
        (draw.scratch && (!land::readAt(&ReadCanonicalNative, draw.drawBlock + 0x92cu, pending) || pending)))
        return "generated-page-pending";

    // 8015D0 constructs the per-block producer and its type-14 selector.
    // 8753AF publishes that exact selector to ECA64C before the 875627 base.
    DWORD selector = 0, active = 0, textureEnabled = 0, type = 0;
    if (!land::readAt(&ReadCanonicalNative, draw.canonicalBlock + 0x948u, selector) ||
        !selector || (selector & 3u) || selector > UINT32_MAX - 0x10u ||
        !land::readAt(&ReadCanonicalNative, 0xC38714u, textureEnabled) || !textureEnabled ||
        !land::readAt(&ReadCanonicalNative, 0xECA64Cu, active) || active != selector ||
        !land::readAt(&ReadCanonicalNative, selector, type) || type != 14u)
        return "generated-page-selector";
    // 7FF610 copies the complete record for source modes 1 and 3. Its
    // height adjustment still has to pass the detached tail's corner proof.
    DWORD scratchSelector = 0;
    if (draw.scratch && (!land::readAt(&ReadCanonicalNative, draw.drawBlock + 0x948u, scratchSelector) ||
        scratchSelector != selector))
        return "generated-page-scratch-selector";

    // 82FD30 stores the recipe at selector+8. The producer's pool slot
    // points back to its current owner (85DAC0); 85DC00 uploads to slot+0.
    DWORD recipe = 0, selectorRecipe = 0, flags = 0, ownerBlock = 0;
    if (!land::readAt(&ReadCanonicalNative, draw.canonicalBlock + 0x944u, recipe) ||
        !recipe || (recipe & 3u) || recipe > UINT32_MAX - 0x1cu ||
        !land::readAt(&ReadCanonicalNative, selector + 8u, selectorRecipe) || selectorRecipe != recipe ||
        !land::readAt(&ReadCanonicalNative, recipe + 0x10u, flags) || flags != 0x48u ||
        !land::readAt(&ReadCanonicalNative, recipe + 0x18u, ownerBlock) || ownerBlock != block)
        return "generated-page-recipe";

    DWORD slot = 0, slotOwner = 0, slotSurface = 0;
    if (!land::readAt(&ReadCanonicalNative, recipe + 4u, slot) ||
        !slot || (slot & 3u) || slot > UINT32_MAX - 8u ||
        !land::readAt(&ReadCanonicalNative, slot + 4u, slotOwner) || slotOwner != recipe ||
        !land::readAt(&ReadCanonicalNative, slot, slotSurface) ||
        slotSurface != reinterpret_cast<std::uintptr_t>(surface))
        return "generated-page-pool-owner";
    return nullptr;
}

static InlandTerrainDraw MatchInlandTile(const DrawContext& draw, const void* vertices, DWORD count,
        const WORD* indices, DWORD indexCount) {
    namespace data = bw_canonical_inland_terrain_data_v1;
    namespace payload = bw_canonical_inland_payload_v2;
    namespace land = bw_native_shared_slope_field_v1::detail;
    const auto* tile = draw.draw.blockIndex == block16::Block ? &Block16Tile : data::tile(draw.draw.blockIndex);
    const bool block54Atlas = tile && tile->block == 54u && draw.draw.pageMode == 1u;
    const bool block26 = tile && tile->block == 26u;
    if (!tile || tile->block == bw_canonical_inland_block63_v1::Block || tile->block == 62u || tile->block == 53u ||
        (draw.scratch && !block26) || draw.draw.lod ||
        (draw.draw.pageMode != 2u && !block54Atlas) ||
        (!block26 && (tile->block == 25u ? !DirectGeneratedSourceMode(draw.canonical.sourceMode) :
            draw.canonical.sourceMode != 0u))) return {};

    if (draw.draw.gridX != static_cast<int>(tile->gridX) || draw.draw.gridZ != static_cast<int>(tile->gridZ) ||
        draw.draw.worldX != static_cast<float>(tile->gridX * 160u) ||
        draw.draw.worldZ != static_cast<float>(tile->gridZ * 160u) || !land::scalarLand1(&ReadCanonicalNative)) {
        RecordInlandPayload(*tile, count, "live-land1-identity");
        return {};
    }
    // The scalar 874AA0 producer lays out 289 original 32-byte TL records at
    // this address before either triangle emitter can append clipped records.
    std::uint16_t liveCount = 0;
    if (reinterpret_cast<std::uintptr_t>(vertices) != 0xE437E0u ||
        reinterpret_cast<std::uintptr_t>(indices) != 0xEA5DE0u || count < payload::CornerCount ||
        !land::readAt(&ReadCanonicalNative, 0xEA9EA8u, liveCount) || count != liveCount) {
        RecordInlandPayload(*tile, count, "scalar-producer-layout");
        return {};
    }
    // Both scalar emitters index a six-DWORD stitch row. Row zero must
    // disable its stitch gate and all four interior trim counts.
    DWORD stitch = 0, winding = 0;
    std::array<DWORD, 5> row;
    if (!land::readAt(&ReadCanonicalNative, draw.canonicalBlock + 0x93cu, stitch) || stitch ||
        (draw.scratch && (!land::readAt(&ReadCanonicalNative, draw.drawBlock + 0x93cu, stitch) || stitch)) ||
        !land::readAt(&ReadCanonicalNative, 0xE9A130u, row) ||
        std::any_of(row.begin(), row.end(), [](DWORD field) { return field != 0; })) {
        RecordInlandPayload(*tile, count, "stitch-row");
        return {};
    }
    if (!land::readAt(&ReadCanonicalNative, 0xFA92DCu, winding)) {
        RecordInlandPayload(*tile, count, "winding-unreadable");
        return {};
    }
    if (block54Atlas) {
        InlandBlock54Source source = {};
        DWORD liveIndices = 0;
        if (!ReadInlandBlock54Source(source) || source.block != draw.canonicalBlock ||
            !SelectedInlandBlock54Atlas(source) ||
            !land::readAt(&ReadCanonicalNative, 0xEA9EA4u, liveIndices) || indexCount != liveIndices) {
            RecordInlandPayload(*tile, count, "block54-native-atlas-selection");
            return {};
        }
    }
    return {tile, draw.canonicalBlock, winding != 0, draw.drawBlock, draw.draw.pageMode};
}
static bool Block64AtlasDescriptor(const DDSURFACEDESC2& d) {
    // 804A70 blits the temporary file DXT3 to a 16-bit image and releases it.
    // Native type 14 binds the class-0 surface made from F05190 at 85DF75.
    constexpr DWORD flags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    return Descriptor(d) && d.dwWidth == 256 && (d.dwFlags & flags) == flags &&
        (d.ddsCaps.dwCaps & DDSCAPS_TEXTURE) && !(d.dwFlags & (DDSD_CKSRCBLT | DDSD_LPSURFACE));
}

static void RecordBlock64AtlasRefusal(const DDSURFACEDESC2& d, HRESULT hr, DWORD indices, bool queryFailed) {
    static volatile LONG recorded[2] = {};
    if (!LogFile || InterlockedCompareExchange(&recorded[queryFailed ? 1 : 0], 1, 0)) return;
    const auto& p = d.ddpfPixelFormat;
    const LONG frame = InterlockedCompareExchange(&Frames, 0, 0);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"canonical-inland-ordinary-block64-atlas-refusal-v5\","
        "\"frame\":%ld,\"native_indices\":%lu,\"reason\":\"%s\",\"result\":%ld,"
        "\"descriptor_size\":%lu,\"descriptor_flags\":%lu,\"width\":%lu,\"height\":%lu,"
        "\"caps\":%lu,\"caps2\":%lu,\"mip_count\":%lu,"
        "\"pixel_size\":%lu,\"pixel_flags\":%lu,\"fourcc\":%lu,\"bits\":%lu,"
        "\"red\":%lu,\"green\":%lu,\"blue\":%lu,\"alpha\":%lu}\n",
        frame, indices, queryFailed ? "backend-query-refused" : "descriptor-refused", hr,
        d.dwSize, d.dwFlags, d.dwWidth, d.dwHeight, d.ddsCaps.dwCaps, d.ddsCaps.dwCaps2, d.dwMipMapCount,
        p.dwSize, p.dwFlags, p.dwFourCC, p.dwRGBBitCount, p.dwRBitMask, p.dwGBitMask,
        p.dwBBitMask, p.dwRGBAlphaBitMask);
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
}

static InlandTerrainDraw MatchOrdinaryBlock64(const DrawContext& draw, const void* vertices, DWORD count,
        const WORD* indices, DWORD indexCount) {
    namespace atlas = block64_atlas;
    namespace land = bw_native_shared_slope_field_v1::detail;
    namespace topology = bw_canonical_inland_terrain_topology_v1;
    static constexpr InlandTerrainTile tile = {atlas::Block, atlas::GridX, atlas::GridZ,
        topology::MaxIndices, 0x12aa4a65cb93c54aull, atlas::Heights, atlas::Flags};
    std::array<std::uint8_t, atlas::LandLookup.size()> lookup;
    std::array<DWORD, 2> atlasPixels;
    std::uint16_t liveCount = 0;
    DWORD liveIndices = 0, winding = 0;
    const auto page = draw.draw.pageMode;
    const auto refused = [&](const char* reason) {
        RecordOrdinaryBlock64Payload(page, indexCount, reason);
        return InlandTerrainDraw{};
    };
    if (!land::scalarLand1(&ReadCanonicalNative) ||
        !land::readAt(&ReadCanonicalNative, 0xE9C964u, lookup) || lookup != atlas::LandLookup)
        return refused("land1-identity");
    if (draw.draw.atlasU != .75f || draw.draw.atlasV != .75f ||
        draw.canonical.atlasU != .75f || draw.canonical.atlasV != .75f ||
        !land::readAt(&ReadCanonicalNative, draw.canonicalBlock + 0x9ccu, atlasPixels) ||
        atlasPixels[0] != 192u || atlasPixels[1] != 192u)
        return refused("atlas-quadrant");
    if (reinterpret_cast<std::uintptr_t>(vertices) != 0xE437E0u ||
        reinterpret_cast<std::uintptr_t>(indices) != 0xEA5DE0u || count < topology::CornerCount ||
        !land::readAt(&ReadCanonicalNative, 0xEA9EA8u, liveCount) || count != liveCount ||
        !land::readAt(&ReadCanonicalNative, 0xEA9EA4u, liveIndices) || indexCount != liveIndices ||
        !land::readAt(&ReadCanonicalNative, 0xFA92DCu, winding))
        return refused("scalar-producer-layout");
    if (page == 1u) {
        // 875580–875609 binds the current native atlas object, then uses
        // the same E437E0/EA5DE0 packet as modes 0 and 2.
        DWORD atlasRecord = 0, atlasTexture = 0, selectedAtlas = 0, textureEnabled = 0;
        if (!land::readAt(&ReadCanonicalNative, 0xC38714u, textureEnabled) || !textureEnabled ||
            !land::readAt(&ReadCanonicalNative, draw.drawBlock + 0x9c0u, atlasRecord) ||
            !atlasRecord || (atlasRecord & 3u) || atlasRecord > 0xfffffff7u ||
            !land::readAt(&ReadCanonicalNative, atlasRecord + 4u, atlasTexture) || !atlasTexture ||
            !land::readAt(&ReadCanonicalNative, 0xECA64Cu, selectedAtlas) || selectedAtlas != atlasTexture)
            return refused("native-atlas-selection");
    }
    if (indexCount == topology::MaxIndices) {
        static constexpr auto forward = topology::build(atlas::Flags, 0, false);
        static constexpr auto reverse = topology::build(atlas::Flags, 0, true);
        std::array<std::uint16_t, topology::MaxIndices> original;
        if (!land::readAt(&ReadCanonicalNative, reinterpret_cast<std::uintptr_t>(indices), original))
            return refused("native-indices-unreadable");
        if (original == (winding ? reverse.indices : forward.indices))
            return refused("already-complete");
    }
    return {&tile, draw.canonicalBlock, winding != 0, draw.drawBlock, page};
}

static bool BeginInlandAtlas(Context& c) {
    ShadowOwnerGuard guard;
    if (!c.deferredAtlas || !c.texture || c.token) return false;
    const HRESULT hr = begin(c.texture, &c.metadata, &c.token);
    c.admitted = hr == S_OK && c.token != 0;
    return c.admitted;
}

enum class Block63Event : unsigned {
    Identity, Atlas, Geometry, Changed, Standalone, StandaloneRefused, OriginalTagged, OriginalRefused, Count
};
static void LogBlock63Packet(Block63Event event, const char* reason, DWORD target = 63u) {
    static volatile LONG reported[3][static_cast<unsigned>(Block63Event::Count)] = {};
    const unsigned lane = target == 53u ? 2u : target == 62u ? 1u : 0u;
    if (!LogFile || InterlockedCompareExchange(&reported[lane][static_cast<unsigned>(event)], 1, 0)) return;
    AcquireSRWLockExclusive(&LogLock);
    if (target == 53u)
        fprintf(LogFile, "{\"event\":\"canonical-inland-block53-native-atlas-v1\",\"frame\":%ld,\"result\":\"%s\"}\n",
                InterlockedCompareExchange(&Frames, 0, 0), reason);
    else if (target == 62u)
        fprintf(LogFile, "{\"event\":\"canonical-inland-block62-packet-v1\",\"frame\":%ld,\"result\":\"%s\"}\n",
                InterlockedCompareExchange(&Frames, 0, 0), reason);
    else
        fprintf(LogFile, "{\"event\":\"canonical-inland-block63-packet-v3\",\"frame\":%ld,\"result\":\"%s\"}\n",
                InterlockedCompareExchange(&Frames, 0, 0), reason);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}

static bool HasInlandTargetIdentity(const pp::BlockFields& fields, DWORD block) {
    const auto* tile = bw_canonical_inland_terrain_data_v1::tile(block);
    const float atlasU = block == 53u ? 0.f : block == 62u ? .25f : .50f;
    const float atlasV = block == 53u ? .25f : .75f;
    return tile && fields.blockIndex == block && !fields.lod &&
        fields.gridX == int(tile->gridX) && fields.gridZ == int(tile->gridZ) &&
        fields.worldX == float(tile->gridX * 160u) && fields.worldZ == float(tile->gridZ * 160u) &&
        fields.atlasU == atlasU && fields.atlasV == atlasV;
}

static bool ReadInlandTargetAtlas(DWORD block, DWORD index, InlandBlock54Source& source) {
    namespace land = bw_native_shared_slope_field_v1::detail;
    DWORD atlasCount = 0, atlasSlot = 0, id = 0, holder = 0, selectorType = 0, selectorRecipe = 0;
    std::array<DWORD, 2> pixels;
    return land::readAt(&ReadCanonicalNative, block + 0x9ccu, pixels) &&
        pixels == std::array<DWORD, 2>{index == 53u ? 0u : index == 62u ? 64u : 128u,
                                       index == 53u ? 64u : 192u} &&
        land::readAt(&ReadCanonicalNative, block + 0x9c0u, source.record) &&
        source.record && !(source.record & 3u) && source.record <= UINT32_MAX - 0x10u &&
        land::readAt(&ReadCanonicalNative, 0xE9CD98u, atlasCount) && atlasCount == 7u &&
        land::readAt(&ReadCanonicalNative, 0xE9A2A4u, atlasSlot) && atlasSlot == source.record &&
        land::readAt(&ReadCanonicalNative, source.record + 0xcu, id) && id == 3u &&
        land::readAt(&ReadCanonicalNative, source.record, source.recipe) &&
        source.recipe && !(source.recipe & 3u) && source.recipe <= UINT32_MAX - 8u &&
        land::readAt(&ReadCanonicalNative, source.recipe + 4u, holder) && holder && !(holder & 3u) &&
        land::readAt(&ReadCanonicalNative, holder, source.surface) && source.surface &&
        land::readAt(&ReadCanonicalNative, source.record + 4u, source.selector) &&
        source.selector && !(source.selector & 3u) && source.selector <= UINT32_MAX - 0x10u &&
        land::readAt(&ReadCanonicalNative, source.selector, selectorType) && selectorType == 14u &&
        land::readAt(&ReadCanonicalNative, source.selector + 8u, selectorRecipe) &&
        selectorRecipe == source.recipe && SelectedInlandBlock54Atlas(source);
}

static bool ReadOrdinaryInlandTargetAtlas(const void* slot, DWORD index, DrawContext& draw, InlandBlock54Source& atlas) {
    namespace land = bw_native_shared_slope_field_v1::detail;
    DWORD block = 0, drawRecord = 0;
    return land::scalarLand1(&ReadCanonicalNative) &&
        ReadStackWord(slot, pp::CanonicalBlockOffset, draw.canonicalBlock) &&
        land::readAt(&ReadCanonicalNative, pp::BlockTable + index * sizeof(DWORD), block) &&
        block && !(block & 3u) && block <= UINT32_MAX - pp::BlockBytes && block == draw.canonicalBlock &&
        ReadBlockFields(block, draw.canonical) && HasInlandTargetIdentity(draw.canonical, index) &&
        ReadStackWord(slot, pp::DrawBlockOffset, draw.drawBlock) &&
        pp::CanonicalJoin(draw.drawBlock, draw.canonicalBlock, block, draw.canonical.sourceMode) &&
        ReadBlockFields(draw.drawBlock, draw.draw) && HasInlandTargetIdentity(draw.draw, index) && draw.draw.pageMode == 1u &&
        ReadInlandTargetAtlas(block, index, atlas) &&
        land::readAt(&ReadCanonicalNative, draw.drawBlock + 0x9c0u, drawRecord) && drawRecord == atlas.record;
}

static InlandTerrainDraw MatchOrdinaryInlandTarget(const DrawContext& draw, const void* vertices, DWORD count,
        const WORD* indices, DWORD indexCount) {
    namespace land = bw_native_shared_slope_field_v1::detail;
    namespace packet = bw_canonical_inland_block63_v1;
    const auto* tile = bw_canonical_inland_terrain_data_v1::tile(draw.draw.blockIndex);
    const bool partitionCoast = draw.draw.blockIndex == 62u || draw.draw.blockIndex == 53u;
    // The mixed coastal draw is preserved by the bridge. Its private grid
    // lets Remix isolate opaque cells even when the original count is larger.
    const bool indexCountAllowed = partitionCoast ? indexCount > 0u && indexCount <= 12288u
                                                  : indexCount < 1536u;
    // ReadOrdinaryInlandTargetAtlas has already proved the live table, draw record,
    // scratch provenance and atlas owner. Complete only the clipped scalar draw.
    std::uint16_t liveVertices = 0;
    DWORD liveIndices = 0, stitch = 0, drawStitch = 0, winding = 0;
    std::array<DWORD, 5> row;
    if (!tile || !indexCountAllowed || count < packet::payload::CornerCount ||
        reinterpret_cast<std::uintptr_t>(vertices) != 0xE437E0u ||
        reinterpret_cast<std::uintptr_t>(indices) != 0xEA5DE0u ||
        !land::readAt(&ReadCanonicalNative, 0xEA9EA8u, liveVertices) || count != liveVertices ||
        !land::readAt(&ReadCanonicalNative, 0xEA9EA4u, liveIndices) || indexCount != liveIndices ||
        !land::readAt(&ReadCanonicalNative, draw.canonicalBlock + 0x93cu, stitch) || stitch ||
        !land::readAt(&ReadCanonicalNative, draw.drawBlock + 0x93cu, drawStitch) || drawStitch ||
        !land::readAt(&ReadCanonicalNative, 0xE9A130u, row) ||
        std::any_of(row.begin(), row.end(), [](DWORD field) { return field != 0; }) ||
        !land::readAt(&ReadCanonicalNative, 0xFA92DCu, winding))
        return {};
    return {tile, draw.canonicalBlock, winding != 0, draw.drawBlock, 1u};
}

static void SubmitInlandTargetPacket(const Context& donor, IDirect3DDevice7* device, DWORD worldFvf, DWORD target) {
    namespace land = bw_native_shared_slope_field_v1::detail;
    namespace packet = bw_canonical_inland_block63_v1;
    const auto* tile = bw_canonical_inland_terrain_data_v1::tile(target);
    const float atlasU = target == 62u ? .25f : packet::AtlasU;
    if (!tile || donor.token || !donor.deferredAtlas || !donor.inland.tile ||
        donor.metadata.blockIndex != packet::Donor || donor.metadata.nativePageMode != 1u ||
        !donor.surface || !donor.texture || !IsInlandBlock64Scene(device))
        return;

    ShadowOwnerGuard guard;
    const auto targetSlot = pp::BlockTable + target * sizeof(DWORD);
    constexpr auto donorSlot = pp::BlockTable + packet::Donor * sizeof(DWORD);
    DWORD block = 0, donorBlock = 0;
    pp::BlockFields fields = {};
    // A visible-list node may never emit geometry. The renderer decides whether
    // this packet is needed after the original draw commands for its frame.
    if (!land::readAt(&ReadCanonicalNative, donorSlot, donorBlock) || !donorBlock ||
        donorBlock != donor.inland.nativeBlock ||
        !land::readAt(&ReadCanonicalNative, targetSlot, block) || !block ||
        (block & 3u) || block == pp::ScratchBlock || block > UINT32_MAX - pp::BlockBytes ||
        !ReadBlockFields(block, fields) || !HasInlandTargetIdentity(fields, target))
        return LogBlock63Packet(Block63Event::Identity, "native-block-identity-refused", target);
    InlandBlock54Source atlas = {};
    DWORD donorRecord = 0;
    if (!ReadInlandTargetAtlas(block, target, atlas) ||
        !land::readAt(&ReadCanonicalNative, donorBlock + 0x9c0u, donorRecord) ||
        donorRecord != atlas.record || atlas.surface != reinterpret_cast<std::uintptr_t>(donor.surface))
        return LogBlock63Packet(Block63Event::Atlas, "native-atlas-owner-refused", target);

    float heightScale = 0.f;
    DWORD winding = 0;
    if (!land::readAt(&ReadCanonicalNative, 0xC3720Cu, heightScale) || heightScale != .67f ||
        !land::readAt(&ReadCanonicalNative, 0xFA92DCu, winding) || winding || donor.inland.reverseWinding)
        return LogBlock63Packet(Block63Event::Geometry, "native-scale-or-winding-refused", target);
    struct Carrier {
        std::array<block64_fallback::Vertex, packet::payload::CornerCount> grid;
        packet::Seal seal;
    } carrier;
    static_assert(sizeof(Carrier) == packet::TailVertices * packet::payload::VertexStride);
    const auto fog = CaptureInlandBlock64Fog();
    if (const char* failure = ReadInlandAtlasVertices(*tile, block, fog, atlasU, packet::AtlasV, carrier.grid))
        return LogBlock63Packet(Block63Event::Geometry, failure, target);
    DWORD currentBlock = 0, currentDonor = 0;
    if (!land::readAt(&ReadCanonicalNative, targetSlot, currentBlock) || currentBlock != block ||
        !land::readAt(&ReadCanonicalNative, donorSlot, currentDonor) || currentDonor != donorBlock ||
        !IsInlandBlock64Scene(device))
        return LogBlock63Packet(Block63Event::Changed, "native-block-or-scene-changed", target);

    // The standalone transport has no covered primitive, even if no receiver
    // consumes the seal. The donor's independent V2 draw is unchanged.
    DWORD fillMode = 0;
    if (device->GetRenderState(D3DRENDERSTATE_FILLMODE, &fillMode) != S_OK || fillMode != D3DFILL_SOLID)
        return LogBlock63Packet(Block63Event::StandaloneRefused, "standalone-nonsolid-refused", target);
    carrier.seal = packet::seal(0, false);
    carrier.seal.target = target;
    WORD indices[3] = {};
    auto context = donor.metadata;
    context.blockIndex = target;
    context.gridX = tile->gridX;
    context.gridZ = tile->gridZ;
    context.originX = fields.worldX;
    context.originZ = fields.worldZ;
    context.atlasU = atlasU;
    context.atlasV = packet::AtlasV;
    std::uint64_t token = 0;
    const auto opened = begin(donor.texture, &context, &token);
    HRESULT drawn = S_FALSE;
    if (opened == S_OK && token) {
        drawn = reinterpret_cast<IndexedFn>(OriginalTable[26])(device, D3DPT_TRIANGLELIST,
            worldFvf, &carrier, packet::TailVertices, indices, 3, 0);
    }
    const auto closed = token ? end(token) : S_FALSE;
    const bool dispatched = opened == S_OK && token && drawn == S_OK && closed == S_OK;
    LogBlock63Packet(dispatched ? Block63Event::Standalone : Block63Event::StandaloneRefused,
        dispatched ? "standalone-dispatched" : "standalone-draw-or-scope-refused", target);
}

static __declspec(noinline) void Prepare(Context& c, IDirect3DDevice7* device,
        D3DPRIMITIVETYPE type, DWORD fvf, const void* vertices, DWORD count,
        const WORD* indices, DWORD indexCount, DWORD flags, void* caller) {
    ShadowOwnerGuard guard;
    memset(&c, 0, sizeof(c));
    if (!enabled || !ready) return;
    if (depth) { c.suppressed = true; suppress(nullptr, 0, &c.token); return; }
    const bool shape = pp::Shape(type, fvf, count, indexCount, flags);
    const bool block64Scene = IsInlandBlock64Scene(device);
    const bool observeBlock64 = block64Scene && !InlandBlock64Scene.ordinary64;
    const bool offerBlock64 = block64Scene && !InlandBlock64Scene.ordinaryPayloadOffered;
    const bool observeBlock54 = block64Scene && !InlandBlock64Scene.block54.ordinarySeen;
    if (!shape && ((!observeBlock64 && !offerBlock64 && !observeBlock54) ||
            reinterpret_cast<uintptr_t>(caller) != pp::ImmediateCaller)) return;
    const auto parent = nl::Observe(device, caller);
    if (!parent.valid || parent.landscapeSubmission != 2 || !nl::currentEntry) return;
    const auto* returnSlot = nl::currentEntry->returnSlot;
    DWORD outer = 0;
    const bool outerRead = ReadStackWord(returnSlot, pp::OuterOffset, outer);
    if (!pp::Provenance(nl::bodyValid, landscapeBodyValid, ordinaryBodyValid, true,
            reinterpret_cast<uintptr_t>(caller), parent.address, outerRead, outer)) return;
    DrawContext draw = {};
    const bool exact64 = (observeBlock64 || offerBlock64) && ReadNativeInlandBlock64(returnSlot, draw);
    if (observeBlock64 && exact64) {
        InlandBlock64Scene.ordinary64 = true;
        static volatile LONG ordinary64Logs = 0;
        if (LogFile && InterlockedIncrement(&ordinary64Logs) <= 4) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"canonical-inland-block64-native-preserved-v2\","
                "\"frame\":%ld,\"source_mode\":%u,\"canonical_page_mode\":%u}\n",
                InlandBlock64Scene.frame, draw.canonical.sourceMode, draw.canonical.pageMode);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
    }
    DrawContext block54Draw = {};
    const bool exact54 = block64Scene && type == D3DPT_TRIANGLELIST && indexCount >= 3u &&
        ReadNativeInlandBlock54(returnSlot, block54Draw);
    if (exact54) InlandBlock64Scene.block54.ordinarySeen = true;
    if (!shape) {
        if (exact64) RecordOrdinaryBlock64Payload(draw.canonical.pageMode, indexCount, "native-shape");
        return;
    }
    const bool block64Context = offerBlock64 && exact64 &&
        ReadBlockFields(draw.drawBlock, draw.draw) && HasInlandBlock64Identity(draw.draw) &&
        !draw.draw.lod && !draw.canonical.lod && draw.draw.pageMode <= 2u;
    const bool block54AtlasContext = exact54 && !block54Draw.scratch && !block54Draw.canonical.lod &&
        block54Draw.canonical.pageMode == 1u && !block54Draw.canonical.sourceMode;
    DrawContext block63Draw = {};
    InlandBlock54Source block63Atlas = {};
    const bool inlandTargetAtlas = block64Scene && !block64Context && !block54AtlasContext &&
        (ReadOrdinaryInlandTargetAtlas(returnSlot, 63u, block63Draw, block63Atlas) ||
         ReadOrdinaryInlandTargetAtlas(returnSlot, 62u, block63Draw, block63Atlas) ||
         ReadOrdinaryInlandTargetAtlas(returnSlot, 53u, block63Draw, block63Atlas));
    if (block54AtlasContext) draw = block54Draw;
    if (inlandTargetAtlas) draw = block63Draw;
    if (block64Context || block54AtlasContext || inlandTargetAtlas) draw.outer = outer;
    else if (!ReadDrawContext(returnSlot, draw)) {
        if (exact64) RecordOrdinaryBlock64Payload(draw.canonical.pageMode, indexCount, "block64-context");
        Record("context-refused", c, S_FALSE);
        return;
    }
    if (observeBlock64 && draw.draw.blockIndex == block64_atlas::Block)
        InlandBlock64Scene.ordinary64 = true;
    c.metadata = TransportContext(draw);
    const auto refused = [&](const char* reason, HRESULT hr) {
        if (exact64) RecordOrdinaryBlock64Payload(c.metadata.nativePageMode, indexCount, reason);
        Record(reason, c, hr);
    };
    if (!wire::AdmittedContext(c.metadata)
        || !native_terrain_owned_v1::GeometryValid(vertices, count, indices, indexCount)) {
        refused("geometry-or-context-refused", S_FALSE); return;
    }
    if (block64Context) c.inland = MatchOrdinaryBlock64(draw, vertices, count, indices, indexCount);
    if (block54AtlasContext) c.inland = MatchInlandTile(draw, vertices, count, indices, indexCount);
    if (inlandTargetAtlas) c.inland = MatchOrdinaryInlandTarget(draw, vertices, count, indices, indexCount);
    if (inlandTargetAtlas && draw.draw.blockIndex == 53u && !c.inland.tile) {
        LogBlock63Packet(Block63Event::OriginalRefused, "ordinary-atlas-scalar-refused", 53u);
        return;
    }
    const bool atlasPage = c.metadata.nativePageMode == 1u;
    if (atlasPage && !c.inland.tile && !inlandTargetAtlas) return;
    ++depth; c.ownsDepth = true;
    IDirectDrawSurface7* surface = nullptr;
    HRESULT hr = device->GetTexture(0, &surface);
    if (SUCCEEDED(hr) && surface) c.surface = surface;
    if (hr != S_OK || !surface) { refused("stage0-refused", hr); return; }
    if (inlandTargetAtlas && block63Atlas.surface != reinterpret_cast<std::uintptr_t>(surface)) {
        LogBlock63Packet(Block63Event::OriginalRefused, "ordinary-atlas-owner-refused", c.metadata.blockIndex);
        return;
    }
    if (block54AtlasContext) {
        InlandBlock54Source source = {};
        if (!ReadInlandBlock54Source(source) ||
            source.surface != reinterpret_cast<std::uintptr_t>(surface)) {
            refused("block54-stage0-owner-refused", S_FALSE); return;
        }
    }
    DDSURFACEDESC2 descriptor = {}; descriptor.dwSize = sizeof(descriptor);
    hr = surface->GetSurfaceDesc(&descriptor);
    if (hr != S_OK || !(atlasPage ? Block64AtlasDescriptor(descriptor) : Descriptor(descriptor))) {
        if (atlasPage) RecordBlock64AtlasRefusal(descriptor, hr, indexCount, false);
        refused("descriptor-refused", hr); return;
    }
    // Unlike the separate detail route, base ancestry does not establish an
    // empty higher stage. Retain original higher bindings/FF coverage; the V2
    // backend consumer must match this held selected stage0 resource exactly.
    IDirect3DTexture9* texture = nullptr;
    hr = query(device, surface, &texture);
    if (SUCCEEDED(hr) && texture) c.texture = texture;
    if (hr != S_OK || !texture) {
        if (atlasPage) RecordBlock64AtlasRefusal(descriptor, hr, indexCount, true);
        refused("backend-query-refused", hr); return;
    }
    if (atlasPage) {
        // Keep the ordinary draw untagged if conversion or tail validation
        // fails. Begin only after the unchanged original prefix is ready.
        c.deferredAtlas = true;
        return;
    }
    if (!block64Context) {
        const auto block = draw.draw.blockIndex;
        if (block == block15_pair::Block && draw.draw.pageMode == block15_pair::PageMode) {
            const char* refusal = InlandGeneratedMode2PageRefusal(draw, surface, descriptor, count, indexCount);
            if (!refusal)
                c.inland = ReadBlock15PairGrid(draw, vertices, count, indices, indexCount, block15_pair::BasePass, refusal);
            if (refusal) RecordBlock15Pair(block15_pair::BasePass, count, indexCount, refusal);
        } else if (block != block16::Block && block != 25u && block != 26u) {
            c.inland = MatchInlandTile(draw, vertices, count, indices, indexCount);
        } else if (draw.draw.pageMode == 2u) {
            // The original mode-2 overlay stays on the existing draw path.
            const auto* tile = block == block16::Block ? &Block16Tile : bw_canonical_inland_terrain_data_v1::tile(block);
            if (tile) {
                const char* refusal = InlandGeneratedMode2PageRefusal(draw, surface, descriptor, count, indexCount);
                if (refusal)
                    RecordInlandPayload(*tile, count, refusal);
                else
                    c.inland = MatchInlandTile(draw, vertices, count, indices, indexCount);
            }
        }
    }
    if (TryBeginCanonicalMask(c, device, draw, descriptor) || TryBeginWeighted(c, device, draw)) return;
    hr = begin(texture, &c.metadata, &c.token);
    c.admitted = hr == S_OK && c.token != 0;
    if (c.admitted) Record("scope-begun", c, hr);
    else refused("scope-refused", hr);
}
static __declspec(noinline) void InitializeContext(Context& c) {
    ShadowOwnerGuard guard; memset(&c, 0, sizeof(c));
}
static __declspec(noinline) void Cleanup(Context& c) {
    ShadowOwnerGuard guard;
    if (c.token) { const HRESULT hr = end(c.token); if (FAILED(hr)) Record("scope-end-refused", c, hr); }
    if (c.texture) reinterpret_cast<IUnknown*>(c.texture)->Release();
    if (c.surface) c.surface->Release();
    if (c.ownsDepth) --depth;
    memset(&c, 0, sizeof(c));
}
struct Lifetime { Context* context; __declspec(noinline) ~Lifetime() { Cleanup(*context); } };

static bool ReadBlock15AtlasOwner(const DrawContext& draw, InlandBlock54Source& source) {
    namespace land = bw_native_shared_slope_field_v1::detail;
    DWORD atlasCount = 0, atlasId = 0, holder = 0, selectorType = 0, selectorRecipe = 0;
    std::array<DWORD, 2> pixels;
    return land::readAt(&ReadCanonicalNative, draw.canonicalBlock + 0x9ccu, pixels) &&
        pixels == std::array<DWORD, 2>{128u, 192u} &&
        land::readAt(&ReadCanonicalNative, draw.canonicalBlock + 0x9c0u, source.record) &&
        source.record && !(source.record & 3u) && source.record <= UINT32_MAX - 0x10u &&
        land::readAt(&ReadCanonicalNative, 0xE9CD98u, atlasCount) && atlasCount == 7u &&
        land::readAt(&ReadCanonicalNative, source.record + 0xcu, atlasId) && atlasId == block15_pair::AtlasId &&
        land::readAt(&ReadCanonicalNative, source.record, source.recipe) &&
        source.recipe && !(source.recipe & 3u) && source.recipe <= UINT32_MAX - 8u &&
        land::readAt(&ReadCanonicalNative, source.recipe + 4u, holder) && holder && !(holder & 3u) &&
        land::readAt(&ReadCanonicalNative, holder, source.surface) && source.surface &&
        land::readAt(&ReadCanonicalNative, source.record + 4u, source.selector) &&
        source.selector && !(source.selector & 3u) && source.selector <= UINT32_MAX - 0x10u &&
        land::readAt(&ReadCanonicalNative, source.selector, selectorType) && selectorType == 14u &&
        land::readAt(&ReadCanonicalNative, source.selector + 8u, selectorRecipe) &&
        selectorRecipe == source.recipe && SelectedInlandBlock54Atlas(source);
}

static __declspec(noinline) void PrepareBlock15Atlas(Context& c, IDirect3DDevice7* device, D3DPRIMITIVETYPE type,
        DWORD fvf, const void* vertices, DWORD count, const WORD* indices, DWORD indexCount, DWORD flags, void* caller) {
    ShadowOwnerGuard guard;
    if (!enabled || !ready || depth || !landscapeBodyValid || !ordinaryBodyValid ||
        !pp::Shape(type, fvf, count, indexCount, flags) || !nl::currentEntry ||
        reinterpret_cast<std::uintptr_t>(caller) != pp::ImmediateCaller) return;
    DWORD quickParent = 0;
    if (!ReadStackWord(nl::currentEntry->returnSlot, pp::ParentOffset, quickParent) || quickParent != 0x00875810u)
        return;
    const auto parent = nl::Observe(device, caller);
    if (!parent.valid || parent.address != quickParent || parent.landscapeSubmission != block15_pair::AtlasPass)
        return;
    DrawContext draw = {};
    if (!ReadDrawContext(nl::currentEntry->returnSlot, draw) || draw.draw.blockIndex != block15_pair::Block) return;
    const char* refusal = nullptr;
    const auto inland = ReadBlock15PairGrid(draw, vertices, count, indices, indexCount, block15_pair::AtlasPass, refusal);
    if (!inland.tile || !native_terrain_owned_v1::GeometryValid(vertices, count, indices, indexCount)) {
        RecordBlock15Pair(block15_pair::AtlasPass, count, indexCount, refusal ? refusal : "block15-atlas-geometry");
        return;
    }
    InlandBlock54Source owner = {};
    if (!ReadBlock15AtlasOwner(draw, owner)) {
        RecordBlock15Pair(block15_pair::AtlasPass, count, indexCount, "block15-atlas-owner");
        return;
    }
    IDirectDrawSurface7* surface = nullptr;
    const auto surfaceStatus = device->GetTexture(0, &surface);
    if (surface) c.surface = surface;
    DDSURFACEDESC2 descriptor = {};
    descriptor.dwSize = sizeof(descriptor);
    if (surfaceStatus != S_OK || !surface || reinterpret_cast<std::uintptr_t>(surface) != owner.surface ||
        surface->GetSurfaceDesc(&descriptor) != S_OK || !Block64AtlasDescriptor(descriptor)) {
        RecordBlock15Pair(block15_pair::AtlasPass, count, indexCount, "block15-atlas-surface");
        return;
    }
    IDirect3DTexture9* texture = nullptr;
    const auto textureStatus = query(device, surface, &texture);
    if (texture) c.texture = texture;
    InlandBlock54Source recheck = {};
    if (textureStatus != S_OK || !texture || !ReadBlock15AtlasOwner(draw, recheck) ||
        owner.record != recheck.record || owner.selector != recheck.selector || owner.recipe != recheck.recipe ||
        owner.surface != recheck.surface) {
        RecordBlock15Pair(block15_pair::AtlasPass, count, indexCount, "block15-atlas-backend");
        return;
    }
    // Do not issue a new primary role for the Atlas 0 transition.
    c.inland = inland;
}

static __declspec(noinline) HRESULT Indexed(IDirect3DDevice7* device,
        D3DPRIMITIVETYPE type, DWORD fvf, void* vertices, DWORD count,
        WORD* indices, DWORD indexCount, DWORD flags, void* caller) {
    Context c; InitializeContext(c); Lifetime lifetime = {&c};
    PrepareBlock15Atlas(c, device, type, fvf, vertices, count, indices, indexCount, flags, caller);
    if (c.inland.pairPass == block15_pair::AtlasPass) {
        // Preserve the legacy forwarding and shadow-role scope. Ownership and
        // attributes travel only in the unreferenced V3 tail, not a Role8 ABI.
        ShadowRoleContext shadow;
        ShadowRoleInitializeContext(shadow);
        ShadowRoleLifetime shadowLifetime = {&shadow};
        ShadowRolePrepare(shadow, device, type, fvf, vertices, count, indexCount, caller);
        return IndexedAtCaller(device, type, fvf, vertices, count, indices, indexCount, flags, caller, &c.inland);
    }
    if (c.surface || c.texture) Cleanup(c);
    Prepare(c, device, type, fvf, vertices, count, indices, indexCount, flags, caller);
    if (c.admitted || c.suppressed || c.deferredAtlas)
        return IndexedAtCaller(device, type, fvf, vertices, count, indices, indexCount, flags, caller,
                               (c.admitted || c.deferredAtlas) && c.inland.tile ? &c.inland : nullptr,
                               c.admitted && c.metadata.nativePageMode == 2 ? c.texture : nullptr,
                               c.deferredAtlas ? &c : nullptr);
    if (native_terrain_owned_v1::enabled && native_terrain_owned_v1::ready)
        return native_terrain_owned_v1::Indexed(device, type, fvf, vertices, count, indices, indexCount, flags, caller);
    if (ShadowRoleEnabled && ShadowRoleReady)
        return ShadowRoleIndexed(device, type, fvf, vertices, count, indices, indexCount, flags, caller);
    return IndexedAtCaller(device, type, fvf, vertices, count, indices, indexCount, flags, caller);
}
struct NestedScope {
    uint64_t token;
    __declspec(noinline) NestedScope() {
        ShadowOwnerGuard guard; token = 0;
        if (depth) suppress(nullptr, 0, &token);
    }
    __declspec(noinline) ~NestedScope() {
        if (!token) return;
        ShadowOwnerGuard guard; end(token);
    }
};
} // namespace native_terrain_primary_v1
