// [perf] sections=1 (18 Nov 2026): where the CPU time of a frame goes.
// Every bridge section (terrain mesh, seabed, sea plane, whole objects,
// skinning, the remaining draw hooks, BeginScene work) is timed exclusive of
// what it calls further down; the calls into the wrapped device (dxwrapper ->
// Remix bridge client: the draw submission) are timed through thunks put in
// OriginalTable, attributed to the section that made them, with the draws,
// vertices and indices sent. Flip/Blt on the game's surfaces (the present:
// waiting for the Remix server to take the frame) and the game's Sleep calls
// (a frame cap) are timed through a vtable patch and an import patch. Averages
// per frame are written with each [perf] frame-time window. 0 = off (old).
namespace perf_sections {
enum Id { Hook, Begin, Terrain, Seabed, SeaPlane, Objects, Skinned, Down, Flip, Blt, Sleep, Convert, Role, Route, RoutePrimary, RouteOwned, RouteShadowRole, Lock, Unlock, BltFast, Create, Count };
static const char* const Names[Count] = {"hooks", "begin_scene", "terrain_mesh", "seabed", "sea_plane", "objects", "skinned", "submit", "flip", "blt", "sleep", "convert", "role", "route", "route_terrain_primary", "route_terrain_owned", "route_shadow_role", "lock", "unlock", "blt_fast", "create_surface"};
// Checkpoints inside the indexed-draw hook: time since the previous checkpoint
// (less nested sections) is charged to the checkpoint.
enum MarkId { MarkPre, MarkSky, MarkSea, MarkEntry, MarkTerrainScope, MarkProbe, MarkIsland, MarkOwner,
    MarkRoleBegin, MarkOverlay, MarkObjectsRoute, MarkInland, MarkDispatch, MarkTail, MarkShadowPrepare, MarkCount };
static const char* const MarkNames[MarkCount] = {"pre", "sky_scopes", "sea", "landscape_entry", "terrain_mark", "colour_probe", "island", "shadow_owner",
    "at_role_begin_sample", "at_overlay_state", "at_objects_route", "at_inland_atlas", "at_dispatch_role_draw", "at_tail", "shadow_role_prepare"};
static double marks[MarkCount] = {};
static bool enabled = false;
// [perf] slow_draw_ms=N (5 Dec 2026, engine "figure cost"): a single call into the wrapped device (a draw: dxwrapper ->
// Remix bridge client) that takes N ms or more is logged ("slow-draw": frame, the calling section, vertices, and the
// skinned replacement being drawn when there is one). Finds what a one-off stall is waiting on. 0 = off (old).
static double slowDrawMs = 0;
static const char* slowTag = nullptr;   // set by a bridge section around its own draws (skinned replacements: the file)
static thread_local DWORD lastVertices = 0, lastIndices = 0;
static LARGE_INTEGER frequency = {};
static double self[Count] = {}, down[Count] = {}, topLevel = 0;
static double draws[Count] = {}, vertices[Count] = {}, indices[Count] = {}, calls[Count] = {};
static double sleepRequested = 0;
static double skinnedTotal = 0, skinnedCacheHits = 0, skinnedThrottled = 0, skinnedUs = 0;
static double forestDrawn = 0, forestThinned = 0;
// Never reset (FrameTrace.inc takes per-frame differences): self time per section, all submission time, top-level time, draws.
static double totalSelf[Count] = {}, totalDown = 0, totalTop = 0, totalDraws = 0;
struct Section;
static thread_local Section* top = nullptr;
struct Section {
    int id = 0;
    bool active = false;
    LONGLONG start = 0;
    double child = 0;
    Section* parent = nullptr;
    LONGLONG markAt = 0;
    double markChild = 0;
    explicit Section(int which) {
        if (!enabled) return;
        active = true; id = which; parent = top; top = this;
        LARGE_INTEGER now; QueryPerformanceCounter(&now); start = now.QuadPart; markAt = start;
    }
    // Attribute this section to its caller's section when it is the generic hook
    // section nested in a bridge section (the bridge's own draws re-enter no hook,
    // but keep the rule simple: the innermost named section wins).
    ~Section() {
        if (!active) return;
        LARGE_INTEGER now; QueryPerformanceCounter(&now);
        const double elapsed = double(now.QuadPart - start) * 1000.0 / double(frequency.QuadPart);
        self[id] += elapsed - child;
        totalSelf[id] += elapsed - child;
        calls[id] += 1;
        if (id == Down) { down[parent ? parent->id : Hook] += elapsed; totalDown += elapsed; }
        if (slowDrawMs > 0 && elapsed >= slowDrawMs && LogFile && (id == Down || id == Flip || id == Lock || id == Unlock || id == BltFast || id == Create)) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"slow-draw\",\"frame\":%ld,\"ms\":%.1f,\"call\":\"%s\",\"section\":\"%s\",\"vertices\":%lu,\"indices\":%lu,\"tag\":\"%s\"}\n",
                Frames, elapsed, Names[id], Names[parent ? parent->id : Hook], lastVertices, lastIndices, slowTag ? slowTag : "");
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
        if (parent) parent->child += elapsed; else { topLevel += elapsed; totalTop += elapsed; }
        top = parent;
    }
};
static void MarkStart() {}
// Time since the innermost section's previous checkpoint (less its nested sections).
static void Mark(int which) {
    if (!enabled || !top) return;
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    marks[which] += double(now.QuadPart - top->markAt) * 1000.0 / double(frequency.QuadPart) - (top->child - top->markChild);
    top->markAt = now.QuadPart; top->markChild = top->child;
}
static void Tally(DWORD vertexCount, DWORD indexCount) {
    const int at = top && top->parent ? top->parent->id : Hook;
    draws[at] += 1; vertices[at] += vertexCount; indices[at] += indexCount; totalDraws += 1;
    lastVertices = vertexCount; lastIndices = indexCount;
}
static void NoteSkinned(bool cacheHit, bool throttled, double skinUs) {
    if (!enabled) return;
    skinnedTotal += 1.0;
    if (cacheHit) skinnedCacheHits += 1.0;
    if (throttled) skinnedThrottled += 1.0;
    skinnedUs += skinUs;
}
static void NoteForest(LONG drawn, LONG thinned) {
    if (!enabled) return;
    forestDrawn += double(drawn);
    forestThinned += double(thinned);
}
static void Reset() {
    for (int i = 0; i < Count; ++i) { self[i] = down[i] = draws[i] = vertices[i] = indices[i] = calls[i] = 0; }
    topLevel = 0; sleepRequested = 0;
    skinnedTotal = skinnedCacheHits = skinnedThrottled = skinnedUs = 0;
    forestDrawn = forestThinned = 0;
    for (double& m : marks) m = 0;
}
// Thunks over the wrapped device's draw entries (OriginalTable 25-32).
static void* real[Count + 40] = {};
static HRESULT STDMETHODCALLTYPE Primitive(IDirect3DDevice7* d, D3DPRIMITIVETYPE t, DWORD f, void* v, DWORD c, DWORD fl) {
    Section s(Down); perf_sections::Tally(c, 0);
    return reinterpret_cast<PrimitiveFn>(real[25])(d, t, f, v, c, fl);
}
static HRESULT STDMETHODCALLTYPE Indexed(IDirect3DDevice7* d, D3DPRIMITIVETYPE t, DWORD f, void* v, DWORD c, WORD* i, DWORD ic, DWORD fl) {
    Section s(Down); perf_sections::Tally(c, ic);
    return reinterpret_cast<IndexedFn>(real[26])(d, t, f, v, c, i, ic, fl);
}
static HRESULT STDMETHODCALLTYPE Strided(IDirect3DDevice7* d, D3DPRIMITIVETYPE t, DWORD f, D3DDRAWPRIMITIVESTRIDEDDATA* v, DWORD c, DWORD fl) {
    Section s(Down); perf_sections::Tally(c, 0);
    return reinterpret_cast<StridedFn>(real[29])(d, t, f, v, c, fl);
}
static HRESULT STDMETHODCALLTYPE IndexedStrided(IDirect3DDevice7* d, D3DPRIMITIVETYPE t, DWORD f, D3DDRAWPRIMITIVESTRIDEDDATA* v, DWORD c, WORD* i, DWORD ic, DWORD fl) {
    Section s(Down); perf_sections::Tally(c, ic);
    return reinterpret_cast<IndexedStridedFn>(real[30])(d, t, f, v, c, i, ic, fl);
}
static HRESULT STDMETHODCALLTYPE Vb(IDirect3DDevice7* d, D3DPRIMITIVETYPE t, IDirect3DVertexBuffer7* b, DWORD s0, DWORD c, DWORD fl) {
    Section s(Down); perf_sections::Tally(c, 0);
    return reinterpret_cast<VbFn>(real[31])(d, t, b, s0, c, fl);
}
static HRESULT STDMETHODCALLTYPE IndexedVb(IDirect3DDevice7* d, D3DPRIMITIVETYPE t, IDirect3DVertexBuffer7* b, DWORD s0, DWORD c, WORD* i, DWORD ic, DWORD fl) {
    Section s(Down); perf_sections::Tally(c, ic);
    return reinterpret_cast<IndexedVbFn>(real[32])(d, t, b, s0, c, i, ic, fl);
}
static void InstallThunks(Device7Table& table) {
    if (!enabled) return;
    QueryPerformanceFrequency(&frequency);
    for (int k = 25; k <= 32; ++k) real[k] = table[k];
    table[25] = reinterpret_cast<void*>(&Primitive);
    table[26] = reinterpret_cast<void*>(&Indexed);
    table[29] = reinterpret_cast<void*>(&Strided);
    table[30] = reinterpret_cast<void*>(&IndexedStrided);
    table[31] = reinterpret_cast<void*>(&Vb);
    table[32] = reinterpret_cast<void*>(&IndexedVb);
}
// The present: Flip and Blt of the game's DirectDraw surfaces (one shared vtable).
using FlipFn = HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*, IDirectDrawSurface7*, DWORD);
using BltFn = HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*, LPRECT, IDirectDrawSurface7*, LPRECT, DWORD, LPDDBLTFX);
static FlipFn realFlip = nullptr;
static BltFn realBlt = nullptr;
static HRESULT STDMETHODCALLTYPE FlipHook(IDirectDrawSurface7* s, IDirectDrawSurface7* o, DWORD f) {
    Section sec(Flip); return realFlip(s, o, f);
}
// 23 Nov 2026: texture uploads and surface creation (Lock/Unlock/BltFast of any surface, IDirectDraw7::CreateSurface),
// so frames that stall outside draws can be attributed (FrameTrace.inc upload_ms, create_ms).
using LockFn = HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*, LPRECT, LPDDSURFACEDESC2, DWORD, HANDLE);
using UnlockFn = HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*, LPRECT);
using BltFastFn = HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*, DWORD, DWORD, IDirectDrawSurface7*, LPRECT, DWORD);
using CreateFn = HRESULT (STDMETHODCALLTYPE*)(IDirectDraw7*, LPDDSURFACEDESC2, LPDIRECTDRAWSURFACE7*, IUnknown*);
static LockFn realLock = nullptr;
static UnlockFn realUnlock = nullptr;
static BltFastFn realBltFast = nullptr;
static CreateFn realCreate = nullptr;
static HRESULT STDMETHODCALLTYPE LockHook(IDirectDrawSurface7* s, LPRECT r, LPDDSURFACEDESC2 d, DWORD f, HANDLE h) { Section sec(Lock); return realLock(s, r, d, f, h); }
static HRESULT STDMETHODCALLTYPE UnlockHook(IDirectDrawSurface7* s, LPRECT r) { Section sec(Unlock); return realUnlock(s, r); }
static HRESULT STDMETHODCALLTYPE BltFastHook(IDirectDrawSurface7* s, DWORD x, DWORD y, IDirectDrawSurface7* o, LPRECT r, DWORD f) { Section sec(BltFast); return realBltFast(s, x, y, o, r, f); }
static HRESULT STDMETHODCALLTYPE CreateHook(IDirectDraw7* dd, LPDDSURFACEDESC2 d, LPDIRECTDRAWSURFACE7* s, IUnknown* u) { Section sec(Create); return realCreate(dd, d, s, u); }
static HRESULT STDMETHODCALLTYPE BltHook(IDirectDrawSurface7* s, LPRECT a, IDirectDrawSurface7* o, LPRECT b, DWORD f, LPDDBLTFX x) {
    Section sec(Blt); return realBlt(s, a, o, b, f, x);
}
using SleepFn = void (WINAPI*)(DWORD);
static SleepFn realSleep = nullptr;
// Only the game (device) thread's sleeps count: the game's other threads (sound, mouse) sleep
// too, and their time was added to the frame's sections (22 Nov 2026, perf analysis).
static volatile DWORD gameThread = 0;
static void WINAPI SleepHook(DWORD ms) {
    if (gameThread && GetCurrentThreadId() != gameThread) { realSleep(ms); return; }
    Section sec(Sleep);
    if (enabled) sleepRequested += ms;
    realSleep(ms);
}
// Patch kernel32!Sleep in the game's import table.
static void PatchSleep() {
    HMODULE exe = GetModuleHandleW(nullptr);
    auto* base = reinterpret_cast<unsigned char*>(exe);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return;
    for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp(reinterpret_cast<const char*>(base + imp->Name), "kernel32.dll") != 0 || !imp->OriginalFirstThunk) continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            auto* byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (strcmp(reinterpret_cast<const char*>(byName->Name), "Sleep") != 0) continue;
            DWORD old = 0;
            if (!VirtualProtect(&slots->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) return;
            realSleep = reinterpret_cast<SleepFn>(slots->u1.Function);
            slots->u1.Function = reinterpret_cast<ULONG_PTR>(&SleepHook);
            VirtualProtect(&slots->u1.Function, sizeof(void*), old, &old);
            return;
        }
    }
}
static bool presentPatched = false;
static void PatchPresent(IDirect3DDevice7* device) {
    if (!enabled || presentPatched) return;
    presentPatched = true;
    PatchSleep();
    IDirectDrawSurface7* target = nullptr;
    if (FAILED(device->GetRenderTarget(&target)) || !target) return;
    void** vtable = *reinterpret_cast<void***>(target);
    DWORD old = 0;
    if (VirtualProtect(vtable + 5, 7 * sizeof(void*), PAGE_READWRITE, &old)) {
        realBlt = reinterpret_cast<BltFn>(vtable[5]); vtable[5] = reinterpret_cast<void*>(&BltHook);
        realFlip = reinterpret_cast<FlipFn>(vtable[11]); vtable[11] = reinterpret_cast<void*>(&FlipHook);
        VirtualProtect(vtable + 5, 7 * sizeof(void*), old, &old);
    }
    if (VirtualProtect(vtable + 7, 26 * sizeof(void*), PAGE_READWRITE, &old)) {
        realBltFast = reinterpret_cast<BltFastFn>(vtable[7]); vtable[7] = reinterpret_cast<void*>(&BltFastHook);
        realLock = reinterpret_cast<LockFn>(vtable[25]); vtable[25] = reinterpret_cast<void*>(&LockHook);
        realUnlock = reinterpret_cast<UnlockFn>(vtable[32]); vtable[32] = reinterpret_cast<void*>(&UnlockHook);
        VirtualProtect(vtable + 7, 26 * sizeof(void*), old, &old);
    }
    IUnknown* owner = nullptr;
    IDirectDraw7* dd = nullptr;
    if (SUCCEEDED(target->GetDDInterface(reinterpret_cast<void**>(&owner))) && owner) {
        owner->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&dd));
        owner->Release();
    }
    if (dd) {
        void** ddTable = *reinterpret_cast<void***>(dd);
        if (VirtualProtect(ddTable + 6, sizeof(void*), PAGE_READWRITE, &old)) {
            realCreate = reinterpret_cast<CreateFn>(ddTable[6]); ddTable[6] = reinterpret_cast<void*>(&CreateHook);
            VirtualProtect(ddTable + 6, sizeof(void*), old, &old);
        }
        dd->Release();
    }
    target->Release();
}
static void Configure(const wchar_t* configuration) {
    enabled = GetPrivateProfileIntW(L"perf", L"sections", 0, configuration) != 0;
    slowDrawMs = double(GetPrivateProfileIntW(L"perf", L"slow_draw_ms", 0, configuration));
}
// One line per window: per-frame averages.
static void Report(LONG period, size_t frames, double frameMs) {
    if (!enabled || !LogFile || !frames) return;
    const double n = double(frames);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"frame-sections\",\"period\":%ld,\"frames\":%zu,\"frame_ms\":%.3f,\"timed_ms\":%.3f,\"untimed_ms\":%.3f,\"sleep_requested_ms\":%.3f",
        period, frames, frameMs, topLevel / n, frameMs - topLevel / n, sleepRequested / n);
    for (int i = 0; i < Count; ++i)
        fprintf(LogFile, ",\"%s\":{\"self_ms\":%.3f,\"submit_ms\":%.3f,\"calls\":%.1f,\"draws\":%.1f,\"vertices\":%.0f,\"indices\":%.0f}",
            Names[i], self[i] / n, down[i] / n, calls[i] / n, draws[i] / n, vertices[i] / n, indices[i] / n);
    fprintf(LogFile, ",\"skinned_total\":%.1f,\"skinned_cache_hits\":%.1f,\"skinned_throttled\":%.1f,\"skinned_us\":%.1f,\"forest_drawn\":%.1f,\"forest_thinned\":%.1f",
        skinnedTotal / n, skinnedCacheHits / n, skinnedThrottled / n, skinnedUs / n, forestDrawn / n, forestThinned / n);
    fprintf(LogFile, ",\"hook_checkpoints_ms\":{");
    for (int i = 0; i < MarkCount; ++i) fprintf(LogFile, "%s\"%s\":%.3f", i ? "," : "", MarkNames[i], marks[i] / n);
    fprintf(LogFile, "}}\n");
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
} // namespace perf_sections
