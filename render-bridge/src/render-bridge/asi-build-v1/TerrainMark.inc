// Marks every native landscape draw for the renderer's general terrain
// material: texture factor 0xFFFEFDFB while the draw is submitted (the old
// value is restored after). Identification is the landscape dispatcher
// (0x82F919) and its four submission parents; nothing here knows blocks.
// render-bridge.ini [terrain] mark=1 turns it on.
namespace terrain_mark {
static bool enabled = false;   // [terrain] mark=1 turns it on (Capture.ps1 -GeneralTerrain)
static bool opaque = false; // [terrain] opaque=1 submits terrain without the game's alpha blending
static unsigned pageDistance = 0;  // [terrain] page_distance=1000..1600. Disabled unless explicitly set.
static bool hide = false;   // [terrain] hide=1: skip marked draws (diagnostic)
static unsigned skipPasses = 0;   // [terrain] skip_passes: bit n set = do not submit landscape submission n (1-4)
static const DWORD Mark = 0xFFFEFDFBu;
static volatile LONG marked = 0;
static LONG traceFrom = 0, traceTo = -1;   // [terrain] trace_from/trace_to: per-draw page trace (diagnostic)

static void Configure(const wchar_t* configuration) {
    enabled = GetPrivateProfileIntW(L"terrain", L"mark", 0, configuration) != 0;
    hide = GetPrivateProfileIntW(L"terrain", L"hide", 0, configuration) != 0;
    // Submissions 3 (atlas fade over the page, mid distance) and 4 (detail
    // texture, near) are coplanar overlays on the page draw with mostly low
    // alpha. Remix cannot order coplanar surfaces, so a ray that met the
    // overlay first passed through both and showed the sea (the holes while
    // moving). The general material takes colour from the page and detail
    // from its own sets, so they are not submitted (bits 3 and 4).
    skipPasses = GetPrivateProfileIntW(L"terrain", L"skip_passes", 24, configuration);
    opaque = GetPrivateProfileIntW(L"terrain", L"opaque", 0, configuration) != 0;
    pageDistance = GetPrivateProfileIntW(L"terrain", L"page_distance", 0, configuration);
    if (pageDistance < 1000 || pageDistance > 1600) pageDistance = 0;
    wchar_t pageRange[8] = {};
    const DWORD len = GetEnvironmentVariableW(L"BW_TERRAIN_TEXTURE_RANGE", pageRange, 8);
    if (len > 0 && len < 8) {
        if (wcscmp(pageRange, L"0") == 0) pageDistance = 0;
        if (wcscmp(pageRange, L"1400") == 0) pageDistance = 1400;
        if (wcscmp(pageRange, L"1600") == 0) pageDistance = 1600;
    }
    traceFrom = LONG(GetPrivateProfileIntW(L"terrain", L"trace_from", 0, configuration));
    traceTo = LONG(GetPrivateProfileIntW(L"terrain", L"trace_to", -1, configuration));
    terrain_heights::enabled = GetPrivateProfileIntW(L"terrain", L"normals", 1, configuration) != 0;
    terrain_heights::fromGame = GetPrivateProfileIntW(L"terrain", L"heights_from_game", 1, configuration) != 0;
    // Landscape curvature into the vertex alpha of marked landscape draws, for
    // rtx.bwTerrainCurvature. OFF by default: Remix alpha-tests the vertex
    // alpha before the general material, so convex ground (alpha < 0.5) was
    // cut out (holes through ridges, 16 Nov 2026). Needs another carrier.
    terrain_heights::curvature = GetPrivateProfileIntW(L"terrain", L"curvature", 0, configuration) != 0;
    wchar_t range[32] = {};
    GetPrivateProfileStringW(L"terrain", L"curvature_range", L"3", range, 32, configuration);
    const float parsed = static_cast<float>(_wtof(range));
    terrain_heights::curvatureRange = parsed > 0.01f ? parsed : 3.f;
}

// One-off diagnostic: what the game binds for a landscape draw.
static void LogStages(IDirect3DDevice7* d, unsigned submission) {
    static volatile LONG perPass[5] = {};
    if (Frames < 1500) return;
    const LONG n = InterlockedIncrement(&perPass[submission % 5]);
    if (n > 40) return;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"terrain-stages\",\"pass\":%u,\"frame\":%ld,\"n\":%ld", submission, static_cast<long>(Frames), n);
    for (DWORD stage = 0; stage < 3; ++stage) {
        IDirectDrawSurface7* texture = nullptr;
        d->GetTexture(stage, &texture);
        DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
        if (texture) texture->GetSurfaceDesc(&desc);
        DWORD colorOp = 0, a1 = 0, a2 = 0, alphaOp = 0, coord = 0;
        d->GetTextureStageState(stage, D3DTSS_COLOROP, &colorOp);
        d->GetTextureStageState(stage, D3DTSS_COLORARG1, &a1);
        d->GetTextureStageState(stage, D3DTSS_COLORARG2, &a2);
        d->GetTextureStageState(stage, D3DTSS_ALPHAOP, &alphaOp);
        d->GetTextureStageState(stage, D3DTSS_TEXCOORDINDEX, &coord);
        fprintf(LogFile, ",\"s%lu\":{\"tex\":\"%p\",\"w\":%lu,\"h\":%lu,\"bits\":%lu,\"colorop\":%lu,\"arg1\":%lu,\"arg2\":%lu,\"alphaop\":%lu,\"coord\":%lu}",
            stage, static_cast<void*>(texture), desc.dwWidth, desc.dwHeight, desc.ddpfPixelFormat.dwRGBBitCount, colorOp, a1, a2, alphaOp, coord);
        if (texture) texture->Release();
    }
    DWORD blend = 0, src = 0, dst = 0;
    d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend);
    d->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src);
    d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst);
    fprintf(LogFile, ",\"blend\":[%lu,%lu,%lu]}\n", blend, src, dst);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}

// Diagnostic ([terrain] trace_from=N trace_to=M, bridge frames): for every
// marked landscape draw, the block being drawn (found on the stack and checked
// against the game's block map), the page the block owns, the texture
// actually bound, and that texture's content (hash, alpha histogram) next to
// the block's own altitude range. Answers whether a block is drawn with a
// page that is not its own or not yet built.
static const unsigned char* FindBlock(const void* returnSlot) {
    const auto slot = static_cast<const DWORD*>(returnSlot);
    for (int i = 1; i < 0x100; ++i) {
        DWORD v = 0;
        if (!SafeCopy(&v, slot + i, 4)) break;
        if (v < 0x00400000u || (v & 3)) continue;
        float x = 0, z = 0;
        if (!SafeCopy(&x, reinterpret_cast<const void*>(uintptr_t(v) + 0x90c), 4) ||
            !SafeCopy(&z, reinterpret_cast<const void*>(uintptr_t(v) + 0x910), 4)) continue;
        if (!(x >= 0 && x < 5120 && z >= 0 && z < 5120)) continue;
        const int gx = int(x / 10.f), gz = int(z / 10.f);
        unsigned char index = 0; DWORD entry = 0;
        if (!SafeCopy(&index, reinterpret_cast<const void*>(uintptr_t(0x00e9c964 + (gz >> 4) + (gx >> 4) * 32)), 1)) continue;
        if (!SafeCopy(&entry, reinterpret_cast<const void*>(uintptr_t(0x00e9c564 + 4 * index)), 4)) continue;
        if (entry == v) return reinterpret_cast<const unsigned char*>(uintptr_t(v));
    }
    return nullptr;
}
static void TracePage(IDirect3DDevice7* d, unsigned submission, const void* returnSlot) {
    if (!LogFile) return;
    const unsigned char* block = returnSlot ? FindBlock(returnSlot) : nullptr;
    float bx = -1, bz = -1; DWORD f92c = 0, f930 = 0, f938 = 0, f944 = 0, f948 = 0, f9c0 = 0, f920 = 0;
    int altMax = -1, altMin = 256, low = 0;
    if (block) {
        SafeCopy(&bx, block + 0x90c, 4); SafeCopy(&bz, block + 0x910, 4);
        SafeCopy(&f920, block + 0x920, 4); SafeCopy(&f92c, block + 0x92c, 4); SafeCopy(&f930, block + 0x930, 4);
        SafeCopy(&f938, block + 0x938, 4); SafeCopy(&f944, block + 0x944, 4); SafeCopy(&f948, block + 0x948, 4);
        SafeCopy(&f9c0, block + 0x9c0, 4);
        for (int c = 0; c < 289; ++c) {
            unsigned char a = 0;
            if (!SafeCopy(&a, block + 8 * c + 4, 1)) break;
            altMax = (std::max)(altMax, int(a)); altMin = (std::min)(altMin, int(a));
            if (a <= 2) ++low;
        }
    }
    IDirectDrawSurface7* texture = nullptr;
    d->GetTexture(0, &texture);
    DWORD hash = 2166136261u, w = 0, h = 0, bits = 0, hist[4] = {}, altA[10] = {}, altB[10] = {}, altN[10] = {};
    HRESULT lock = E_FAIL;
    if (texture) {
        DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
        lock = texture->Lock(nullptr, &desc, DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, nullptr);
        if (SUCCEEDED(lock)) {
            w = desc.dwWidth; h = desc.dwHeight; bits = desc.ddpfPixelFormat.dwRGBBitCount;
            const DWORD amask = desc.ddpfPixelFormat.dwRGBAlphaBitMask;
            if (bits == 16 && desc.lpSurface) for (DWORD y = 0; y < h; ++y) {
                const WORD* row = reinterpret_cast<const WORD*>(static_cast<const unsigned char*>(desc.lpSurface) + y * desc.lPitch);
                for (DWORD x = 0; x < w; ++x) {
                    const WORD p = row[x];
                    hash = (hash ^ p) * 16777619u;
                    DWORD a = 15;
                    if (amask == 0xf000) a = p >> 12; else if (amask == 0x8000) a = (p >> 15) * 15;
                    ++hist[a < 4 ? 0 : a < 8 ? 1 : a < 12 ? 2 : 3];
                }
            }
            // Page alpha at each cell corner against the cell's altitude, for
            // both texel orientations: sums per altitude bucket.
            if (bits == 16 && amask == 0xf000 && w == 256 && h == 256 && block && desc.lpSurface)
                for (int r = 0; r < 17; ++r) for (int c = 0; c < 17; ++c) {
                    unsigned char alt = 0;
                    if (!SafeCopy(&alt, block + 8 * (r * 17 + c) + 4, 1)) continue;
                    const int b = alt >= 15 ? 9 : alt >= 10 ? 8 : alt >= 7 ? 7 : alt >= 5 ? 6 : alt;
                    const int tr = (std::min)(255, r * 16), tc = (std::min)(255, c * 16);
                    auto at = [&](int x, int y) { return DWORD(reinterpret_cast<const WORD*>(static_cast<const unsigned char*>(desc.lpSurface) + y * desc.lPitch)[x] >> 12); };
                    altA[b] += at(tc, tr); altB[b] += at(tr, tc); altN[b] += 1;
                }
            texture->Unlock(nullptr);
        }
    }
    const float* cam = reinterpret_cast<const float*>(0x00ea1db8);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"page-trace\",\"frame\":%ld,\"cam\":[%.1f,%.1f,%.1f],\"pass\":%u,\"block\":[%.0f,%.0f],\"f920\":%lu,\"f92c\":%lu,\"lod\":%lu,\"mode\":%lu,\"f944\":\"%08lx\",\"f948\":\"%08lx\",\"f9c0\":\"%08lx\",\"alt\":[%d,%d,%d],\"tex\":\"%p\",\"lock\":\"%08lx\",\"size\":[%lu,%lu,%lu],\"hash\":\"%08lx\",\"alpha\":[%lu,%lu,%lu,%lu]",
        static_cast<long>(Frames), cam[0], cam[1], cam[2], submission, bx, bz, f920, f92c, f930, f938, f944, f948, f9c0,
        altMin, altMax, low, static_cast<void*>(texture), static_cast<unsigned long>(lock), w, h, bits, hash, hist[0], hist[1], hist[2], hist[3]);
    fprintf(LogFile, ",\"alt_alpha\":[");
    for (int b = 0; b < 10; ++b) fprintf(LogFile, "%s[%lu,%lu,%lu]", b ? "," : "", altN[b], altA[b], altB[b]);
    fprintf(LogFile, "]}\n");
    ReleaseSRWLockExclusive(&LogLock);
    if (texture) texture->Release();
}

// The 1.42 renderer derives its third distance band from the camera before
// drawing the land. The block test uses it to choose an individual 256-square
// texture vs a small atlas region. Keep the native fade and generation queue.
// Only change the distance for the following frame on known high-detail bands.
static void PrepareTerrainPages() {
    static LONG checked = -1;
    if (pageDistance == 0 || checked == Frames) return;
    checked = Frames;
    float band[3] = {};
    auto* const distance = reinterpret_cast<float*>(0x00e9c524u);
    if (!SafeCopy(band, distance, sizeof(band)) || band[0] == float(pageDistance)) return;
    // Other quality tables and unrecognised bands retain the native policy.
    const bool known = band[0] == 800.f && band[1] == 170.f && band[2] == 85.f;
    MEMORY_BASIC_INFORMATION region = {};
    if (known && VirtualQuery(distance, &region, sizeof(region)) == sizeof(region) &&
        region.AllocationBase == GetModuleHandleW(nullptr) && region.State == MEM_COMMIT &&
        (region.Protect == PAGE_READWRITE || region.Protect == PAGE_WRITECOPY)) {
        *distance = float(pageDistance);
    }
    if (LogFile && (known || traceTo >= traceFrom)) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"terrain-pages\",\"frame\":%ld,\"original\":%.1f,\"width\":%.1f,\"half\":%.1f,\"effective\":%.1f}\n",
            static_cast<long>(Frames), band[0], band[1], band[2], *distance);
        ReleaseSRWLockExclusive(&LogLock);
    }
}

struct Scope {
    IDirect3DDevice7* device = nullptr;
    DWORD previous = 0, previousBlend = 0;
    bool blendChanged = false;
    bool skip = false;   // this draw is not submitted (skip_passes)
    unsigned submission = 0;   // landscape submission 1-4 of a marked draw
    Scope(IDirect3DDevice7* d, void* caller) {
        if (!enabled || caller != reinterpret_cast<void*>(0x0082f919)) return;
        const auto parent = native_landscape_trace_v1::Observe(d, caller);
        if (!parent.valid || !parent.landscapeSubmission) return;
        if (skipPasses & (1u << parent.landscapeSubmission)) { skip = true; return; }
        submission = parent.landscapeSubmission;
        if (submission == 2 && pageDistance) PrepareTerrainPages();
        if (FAILED(d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &previous))) return;
        if (FAILED(d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, Mark))) return;
        // The game alpha-blends terrain (shore fade). A path tracer lights
        // blended surfaces by a simplified route, so terrain goes in opaque;
        // the sea surface covers the shoreline instead.
        if (opaque && SUCCEEDED(d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &previousBlend)) && previousBlend)
            blendChanged = SUCCEEDED(d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE));
        device = d;
        TerrainMarkActive = true;
        LogStages(d, parent.landscapeSubmission);
        if (traceTo >= traceFrom && Frames >= traceFrom && Frames <= traceTo) {
            const auto* entry = native_landscape_trace_v1::currentEntry;
            TracePage(d, parent.landscapeSubmission, entry ? entry->returnSlot : nullptr);
        }
        InterlockedIncrement(&TerrainMarkedDraws);
        if (DumpNow && LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"dump-mark\",\"seq\":%ld,\"submission\":%u}\n", DumpSequence, submission); ReleaseSRWLockExclusive(&LogLock); }
    }
    ~Scope() {
        if (device) {
            device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, previous);
            if (blendChanged) device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, previousBlend);
            TerrainMarkActive = false;
        }
    }
};
} // namespace terrain_mark
