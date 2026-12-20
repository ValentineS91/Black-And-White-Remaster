// Included inside native_terrain_primary_v1 after Context. The native scope
// already owns the pass-2 geometry, DirectDraw surface, and D3D9 stage zero.
namespace mask = bw_canonical_terrain_mask_v1;

struct CanonicalMaskSlot {
    std::uint64_t revision = 0;
    DWORD canonicalBlock = 0;
    mask::Corners corners = {};
    IDirect3DDevice7* device = nullptr;
    IDirectDrawSurface7* surface = nullptr;
    IDirect3DTexture9* texture = nullptr;
    std::uint32_t registration = 0;
    unsigned requests = 0;
};

static mask::CanonicalLandInputs canonicalLand;
static std::array<CanonicalMaskSlot, mask::SlotCount> canonicalMasks;
static std::array<std::uint8_t, mask::generation::WeightImageBytes> canonicalPixels;

enum class CanonicalResult {
    DrawRefused, LandRefused, CornersRefused, BakeRefused, UploadRefused,
    Acknowledged, RecheckRefused, BeginRefused, Begun, Count
};

static void RecordCanonical(unsigned slot, CanonicalResult event, std::uint64_t revision,
                            std::uint32_t registration, HRESULT result) {
    static constexpr const char* reasons[] = {
        "draw-refused", "land-refused", "corners-refused", "bake-refused", "upload-refused",
        "acknowledged", "recheck-refused", "begin-refused", "scope-begun"
    };
    static unsigned counts[mask::SlotCount][static_cast<unsigned>(CanonicalResult::Count)] = {};
    static_assert(sizeof(reasons) / sizeof(reasons[0]) == static_cast<unsigned>(CanonicalResult::Count));
    const auto outcome = static_cast<unsigned>(event);
    if (!LogFile || counts[slot][outcome] >= 4) return;
    ++counts[slot][outcome];
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"terrain-canonical-mask\",\"reason\":\"%s\",\"frame\":%ld,"
        "\"block_index\":%u,\"input_revision\":%llu,\"weight_registration\":%u,\"result\":%ld}\n",
        reasons[outcome], Frames, mask::Blocks[slot].index, revision, registration, result);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}

static bool ReadCanonicalNative(std::uintptr_t address, void* output, unsigned bytes) noexcept {
    return nl::SafeRead(output, reinterpret_cast<const void*>(address), bytes);
}

static bool AddedCanonicalUvIsUnshifted() {
    // The exact ordinary dispatcher may add these offsets after building the mode 0 page UVs.
    static const bool dispatcherValid = ExactBody({0x82F8BEu, 59u,
        "f74c34f9dd50390ed2dad8a89bff3eea16a1f41dac981bae8b94155bafc2a89b"});
    std::uint32_t offsetEnabled = 0;
    if (!dispatcherValid || !ReadCanonicalNative(0xECA628u, &offsetEnabled, sizeof(offsetEnabled))) return false;
    if (!offsetEnabled) return true;

    // Both IEEE signed zeros leave the sampled page coordinates unchanged.
    std::array<std::uint32_t, 2> offsets = {};
    return ReadCanonicalNative(0xECA62Cu, offsets.data(), sizeof(offsets)) &&
        ((offsets[0] | offsets[1]) & 0x7fffffffu) == 0u;
}

static bool CanonicalBindingStillCurrent(IDirect3DDevice7* device, const Context& c) {
    IDirectDrawSurface7* stage = nullptr;
    const HRESULT stageResult = device->GetTexture(0, &stage);
    const bool sameStage = stageResult == S_OK && stage == c.surface;
    if (SUCCEEDED(stageResult) && stage) stage->Release();
    if (!sameStage) return false;

    IDirect3DTexture9* backend = nullptr;
    const HRESULT backendResult = query(device, c.surface, &backend);
    const bool sameBackend = backendResult == S_OK && backend == c.texture;
    if (SUCCEEDED(backendResult) && backend) reinterpret_cast<IUnknown*>(backend)->Release();
    return sameBackend;
}

#include "NativeSharedTerrainSlopeScopeV1.inc"

static bool TryBeginCanonicalMask(Context& c, IDirect3DDevice7* device, const DrawContext& draw,
                                  const DDSURFACEDESC2& descriptor) {
    if (!registerCanonicalMask || !beginCanonicalMask || GetCurrentThreadId() != canonicalMaskThread)
        return false;
    const unsigned slot = mask::slotIndex(c.metadata.blockIndex);
    if (slot == mask::SlotCount) return false;

    wire::Context context = c.metadata;
    context.flags &= ~wire::AtlasContext;
    context.atlasU = context.atlasV = 0;
    const bool addedSlot = slot >= mask::OriginalSlotCount;
    if (draw.scratch || descriptor.dwWidth != mask::generation::PageSide || !mask::validContext(context) ||
        (addedSlot && !AddedCanonicalUvIsUnshifted())) {
        RecordCanonical(slot, CanonicalResult::DrawRefused, 0, 0, S_FALSE);
        return false;
    }

    std::uint64_t revision = 0;
    if (!canonicalLand.refresh(&ReadCanonicalNative, revision)) {
        RecordCanonical(slot, CanonicalResult::LandRefused, 0, 0, S_FALSE);
        return false;
    }
    mask::Corners corners = {};
    if (!mask::snapshotCorners(&ReadCanonicalNative, slot, draw.canonicalBlock, corners)) {
        RecordCanonical(slot, CanonicalResult::CornersRefused, revision, 0, S_FALSE);
        return false;
    }

    auto& cache = canonicalMasks[slot];
    if (cache.revision != revision || cache.canonicalBlock != draw.canonicalBlock ||
        cache.device != device || cache.surface != c.surface || cache.texture != c.texture ||
        !mask::sameCorners(cache.corners, corners)) {
        cache = {revision, draw.canonicalBlock, corners, device, c.surface, c.texture};
    }

    if (!cache.registration) {
        // A lost registration can be renewed once for the same held binding.
        if (cache.requests >= 2) return false;
        ++cache.requests;
        const auto* land = canonicalLand.current(revision);
        if (!land || !mask::bake(corners, *land, canonicalPixels.data(), canonicalPixels.size())) {
            RecordCanonical(slot, CanonicalResult::BakeRefused, revision, 0, S_FALSE);
            return false;
        }

        std::uint32_t registration = 0;
        const HRESULT uploaded = registerCanonicalMask(c.texture, &context, canonicalPixels.data(),
            static_cast<std::uint32_t>(canonicalPixels.size()), &registration);
        if (uploaded != S_OK || registration < mask::RegistrationBase) {
            RecordCanonical(slot, CanonicalResult::UploadRefused, revision, registration, uploaded);
            return false;
        }
        RecordCanonical(slot, CanonicalResult::Acknowledged, revision, registration, uploaded);

        std::uint64_t now = 0;
        mask::Corners after = {};
        if (!canonicalLand.refresh(&ReadCanonicalNative, now) || now != revision ||
            !mask::snapshotCorners(&ReadCanonicalNative, slot, draw.canonicalBlock, after) ||
            !mask::sameCorners(corners, after) || !CanonicalBindingStillCurrent(device, c) ||
            (addedSlot && !AddedCanonicalUvIsUnshifted())) {
            RecordCanonical(slot, CanonicalResult::RecheckRefused, revision, registration, S_FALSE);
            return false;
        }
        cache.registration = registration;
    }

    if (TryBeginSharedSlope(c, device, context, draw, corners, slot, revision, cache.registration)) return true;
    std::uint64_t token = 0;
    const HRESULT started = beginCanonicalMask(c.texture, &context, cache.registration, &token);
    if (started != S_OK || !token) {
        if (token) (void)end(token);
        RecordCanonical(slot, CanonicalResult::BeginRefused, revision, cache.registration, started);
        cache.registration = 0;
        return false;
    }
    c.metadata = context;
    c.token = token;
    c.admitted = true;
    c.weightRegistration = cache.registration;
    RecordCanonical(slot, CanonicalResult::Begun, revision, cache.registration, started);
    return true;
}
