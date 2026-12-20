// Logging-only v2: fixed reason budgets; no added native/COM/pixel reads.
#include <climits>
struct ShadowRoleIdentityNote {
    DWORD record, currentMaterial, material, texture, surface, listCount;
};
struct ShadowRoleDiagnostic {
    bool beforeAvailable, afterAvailable, getterCalled, descriptorCalled, backendCalled, beginCalled;
    ShadowRoleIdentityNote before, after;
    IDirectDrawSurface7* boundSurface; // Historical value only; ownership stays in unchanged context.
    IDirect3DTexture9* backendTexture;
    void* caller;
    HRESULT getterResult, descriptorResult, backendResult, beginResult;
    DWORD width, height, descriptorFlags, caps, caps2, pixelFlags, bits, redMask, greenMask, blueMask, alphaMask;
};
static const char* const ShadowRoleReasonNames[] = {
    "accepted", "missing-list", "unreadable", "material-not-listed", "wrong-texture", "wrong-memory",
    "wrong-vram", "surface-mismatch", "descriptor", "changed", "pixels-unreadable", "list-cycle",
    "list-limit", "list-ambiguous", "nested-suppression", "identity-changed", "backend-refused",
    "scope-begun", "scope-refused", "scope-end-refused", "nested-other-draw-suppression",
    "nested-other-draw-end-refused", "unknown"
};
static constexpr unsigned ShadowRoleReasonBuckets = sizeof(ShadowRoleReasonNames) / sizeof(ShadowRoleReasonNames[0]);
static_assert(ShadowRoleReasonBuckets * 2 + 16 <= 64, "Payload reservations must remain bounded");
static volatile LONG ShadowRoleReasonCounts[ShadowRoleReasonBuckets] = {};
static volatile LONG ShadowRoleLogEvents = 0, ShadowRoleSummaryEvents = 0, ShadowRoleNextSummaryScene = 0;

static LONG ShadowRoleSaturatingIncrement(volatile LONG& counter) {
    LONG value = InterlockedCompareExchange(&counter, 0, 0);
    while (value < LONG_MAX) {
        const LONG old = InterlockedCompareExchange(&counter, value + 1, value);
        if (old == value) return value + 1;
        value = old;
    }
    return LONG_MAX;
}
static bool ShadowRoleReserve(volatile LONG& counter, LONG cap) {
    LONG value = InterlockedCompareExchange(&counter, 0, 0);
    while (value < cap) {
        const LONG old = InterlockedCompareExchange(&counter, value + 1, value);
        if (old == value) return true;
        value = old;
    }
    return false;
}
static unsigned ShadowRoleReasonId(const char* reason) {
    for (unsigned i = 0; i + 1 < ShadowRoleReasonBuckets; ++i)
        if (reason && strcmp(reason, ShadowRoleReasonNames[i]) == 0) return i;
    return ShadowRoleReasonBuckets - 1;
}
static void ShadowRoleNoteIdentity(ShadowRoleDiagnostic& d, const shadow_owner::Identity& i, bool after) {
    auto& note = after ? d.after : d.before;
    note = {i.record, i.currentMaterial, i.material, i.texture, i.surface, i.listCount};
    if (after) d.afterAvailable = true; else d.beforeAvailable = true;
}
static void ShadowRolePrintIdentity(const ShadowRoleIdentityNote& i) {
    fprintf(LogFile, "{\"record\":\"%08lx\",\"current_material\":\"%08lx\",\"material\":\"%08lx\","
        "\"texture\":\"%08lx\",\"surface\":\"%08lx\",\"list_count\":%lu}",
        i.record, i.currentMaterial, i.material, i.texture, i.surface, i.listCount);
}
static void ShadowRoleMaybeSummary(LONG scene) {
    if (scene < 0 || scene > LONG_MAX - 600) return; // Do not repeat/clamp at scene counter exhaustion.
    LONG next = InterlockedCompareExchange(&ShadowRoleNextSummaryScene, 0, 0);
    if (scene < next || InterlockedCompareExchange(&ShadowRoleSummaryEvents, 0, 0) >= 16) return;
    const LONG following = scene + 600;
    if (InterlockedCompareExchange(&ShadowRoleNextSummaryScene, following, next) != next ||
        !ShadowRoleReserve(ShadowRoleSummaryEvents, 16) || !ShadowRoleReserve(ShadowRoleLogEvents, 64)) return;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"shadow-role-summary\",\"scene_request\":%ld,\"payloads_reserved\":%ld,"
        "\"hard_payload_cap\":64,\"first_samples_per_reason\":2,\"summary_cap\":16,"
        "\"counters_saturate_at\":2147483647,\"reason_counts\":{", scene,
        InterlockedCompareExchange(&ShadowRoleLogEvents, 0, 0));
    for (unsigned i = 0; i < ShadowRoleReasonBuckets; ++i)
        fprintf(LogFile, "%s\"%s\":%ld", i ? "," : "", ShadowRoleReasonNames[i],
            InterlockedCompareExchange(&ShadowRoleReasonCounts[i], 0, 0));
    fputs("},\"logging_only\":true,\"pixels_changed\":false}\n", LogFile);
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
}
static void ShadowRoleRecord(const char* reason, HRESULT result, uint64_t token, const ShadowRoleDiagnostic* d = nullptr) {
    if (!LogFile) return;
    const unsigned bucket = ShadowRoleReasonId(reason);
    const LONG ordinal = ShadowRoleSaturatingIncrement(ShadowRoleReasonCounts[bucket]);
    const LONG scene = InterlockedCompareExchange(&Frames, 0, 0);
    if (ordinal <= 2 && ShadowRoleReserve(ShadowRoleLogEvents, 64)) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"shadow-role\",\"reason\":\"%s\",\"reason_ordinal\":%ld,\"result\":%ld,"
            "\"token\":%llu,\"scene_request\":%ld,"
            "\"diagnostic_snapshot\":%s,\"pixels_changed\":false",
            ShadowRoleReasonNames[bucket], ordinal, result, static_cast<unsigned long long>(token), scene,
            d ? "true" : "false");
        if (d) {
            fprintf(LogFile, ",\"native_caller_snapshot\":\"%p\"", d->caller);
            fputs(",\"owner_before\":", LogFile);
            if (d->beforeAvailable) ShadowRolePrintIdentity(d->before); else fputs("null", LogFile);
            fputs(",\"owner_after\":", LogFile);
            if (d->afterAvailable) ShadowRolePrintIdentity(d->after); else fputs("null", LogFile);
            fprintf(LogFile, ",\"get_texture\":{\"called\":%s,\"hr\":%ld,\"surface\":\"%p\"},"
                "\"descriptor\":{\"called\":%s,\"hr\":%ld,\"width\":%lu,\"height\":%lu,\"flags\":%lu,"
                "\"caps\":%lu,\"caps2\":%lu,\"pixel_flags\":%lu,\"bits\":%lu,\"masks\":[%lu,%lu,%lu,%lu]},"
                "\"backend\":{\"called\":%s,\"hr\":%ld,\"texture\":\"%p\"},"
                "\"begin\":{\"called\":%s,\"hr\":%ld}",
                d->getterCalled ? "true" : "false", d->getterResult, d->boundSurface,
                d->descriptorCalled ? "true" : "false", d->descriptorResult, d->width, d->height,
                d->descriptorFlags, d->caps, d->caps2, d->pixelFlags, d->bits, d->redMask, d->greenMask,
                d->blueMask, d->alphaMask, d->backendCalled ? "true" : "false", d->backendResult,
                d->backendTexture, d->beginCalled ? "true" : "false", d->beginResult);
        }
        fputs("}\n", LogFile); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    ShadowRoleMaybeSummary(scene); // Counters continue after each reason's two payloads.
}
