// Included inside native_terrain_primary_v1, after the canonical draw's
// native binding helpers. This optional scope uses the same single original draw.
namespace shared = bw_shared_terrain_slope_v1;
namespace native_field = bw_native_shared_slope_field_v1;
static_assert(native_field::PageBytes == shared::ImageBytes);

struct SharedSlopeSlot {
    std::uint64_t epoch = 0;
    std::uint32_t weight = 0, registration = 0;
    unsigned requests = 0;
};
static native_field::FieldCache sharedSlopeField;
static std::array<SharedSlopeSlot, mask::SlotCount> sharedSlopeSlots;

enum class SharedSlopeResult { FieldRefused, RegisterRefused, RecheckRefused, BeginRefused, Begun, Count };

static void RecordSharedSlope(unsigned slot, SharedSlopeResult event, std::uint64_t revision,
    std::uint64_t epoch, std::uint32_t weight, std::uint32_t registration, HRESULT result) {
    static constexpr const char* reasons[] = {
        "field-refused", "register-refused", "recheck-refused", "begin-refused", "scope-begun"
    };
    static unsigned counts[mask::SlotCount][static_cast<unsigned>(SharedSlopeResult::Count)] = {};
    static_assert(sizeof(reasons) / sizeof(reasons[0]) == static_cast<unsigned>(SharedSlopeResult::Count));
    const auto outcome = static_cast<unsigned>(event);
    if (!LogFile || counts[slot][outcome] >= 4) return;
    ++counts[slot][outcome];
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"terrain-shared-slope\",\"reason\":\"%s\",\"frame\":%ld,"
        "\"block_index\":%u,\"input_revision\":%llu,\"field_epoch\":%llu,\"weight_registration\":%u,"
        "\"slope_registration\":%u,\"result\":%ld}\n",
        reasons[outcome], Frames, mask::Blocks[slot].index, revision, epoch, weight, registration, result);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}

static bool TryBeginSharedSlope(Context& c, IDirect3DDevice7* device, const wire::Context& context,
    const DrawContext& draw, const mask::Corners& corners, unsigned slot, std::uint64_t revision,
    std::uint32_t weight) {
    if (!registerSharedSlope || !beginSharedSlope || !shared::validWeightRegistration(weight) ||
        !AddedCanonicalUvIsUnshifted()) return false;
    std::uint64_t epoch = 0;
    if (!sharedSlopeField.refresh(&ReadCanonicalNative, canonicalLand, revision, epoch) ||
        !sharedSlopeField.matchesDraw(slot, draw.canonicalBlock, corners, epoch)) {
        RecordSharedSlope(slot, SharedSlopeResult::FieldRefused, revision, epoch, weight, 0, S_FALSE);
        return false;
    }
    auto& cache = sharedSlopeSlots[slot];
    if (cache.epoch != epoch || cache.weight != weight)
        cache = {epoch, weight};
    if (!cache.registration) {
        if (cache.requests >= 2) return false;
        const auto* page = sharedSlopeField.page(slot, epoch);
        if (!page) return false;
        ++cache.requests;
        std::uint32_t registration = 0;
        const auto result = registerSharedSlope(c.texture, &context, weight, epoch, page->data(),
            static_cast<std::uint32_t>(page->size()), &registration);
        if (result != S_OK || !shared::validRegistration(registration)) {
            RecordSharedSlope(slot, SharedSlopeResult::RegisterRefused, revision, epoch, weight, registration, result);
            return false;
        }
        std::uint64_t now = 0, currentEpoch = 0;
        mask::Corners after = {};
        if (!canonicalLand.refresh(&ReadCanonicalNative, now) || now != revision ||
            !mask::snapshotCorners(&ReadCanonicalNative, slot, draw.canonicalBlock, after) ||
            !mask::sameCorners(corners, after) || !sharedSlopeField.refresh(&ReadCanonicalNative, canonicalLand, now, currentEpoch) ||
            currentEpoch != epoch || !sharedSlopeField.matchesDraw(slot, draw.canonicalBlock, after, epoch) ||
            !CanonicalBindingStillCurrent(device, c) || !AddedCanonicalUvIsUnshifted()) {
            RecordSharedSlope(slot, SharedSlopeResult::RecheckRefused, revision, epoch, weight, registration, S_FALSE);
            return false;
        }
        cache.registration = registration;
    }
    std::uint64_t token = 0;
    const auto started = beginSharedSlope(c.texture, &context, weight, epoch, cache.registration, &token);
    if (started != S_OK || !token) {
        if (token) (void)end(token);
        RecordSharedSlope(slot, SharedSlopeResult::BeginRefused, revision, epoch, weight, cache.registration, started);
        cache.registration = 0;
        return false;
    }
    c.metadata = context;
    c.token = token;
    c.admitted = true;
    c.weightRegistration = weight;
    RecordSharedSlope(slot, SharedSlopeResult::Begun, revision, epoch, weight, cache.registration, started);
    return true;
}
