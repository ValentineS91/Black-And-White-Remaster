// The engine rebuilds the table texture between visits. Match its coastline and
// colours to a captured campaign reference, then bind that reference only for
// the relief draw. Never modify a game-owned surface or guess on custom maps.
static IDirectDrawSurface7* stableMap = nullptr;
static IDirectDrawSurface7* lastSource = nullptr; // identity only
static LONG lastVisit = -1;
static void ForgetTable() {
    if (stableMap) stableMap->Release();
    stableMap = nullptr;
    lastSource = nullptr;
    altReady = false;
    chunks.clear();
    rowLo = 999; rowHi = -1;
    memset(alphaNow, 0, sizeof(alphaNow));
    lastVisit = -1;
}
// Release managed surfaces on the render thread once the room is gone.
static void Tick() {
    if (stableKeys && lastVisit >= 0 && Frames - lastVisit > 2) ForgetTable();
}
static void ReferenceProbe(const char* stage, unsigned a, unsigned b, unsigned c, unsigned d) {
    if (!probeStrips || !LogFile) return;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"table-check\",\"frame\":%ld,\"stage\":\"%s\",\"data\":[%u,%u,%u,%u]}\n",
            Frames, stage, a,b,c,d);
    ReleaseSRWLockExclusive(&LogLock);
}
static IDirectDrawSurface7* CampaignMap(IDirectDrawSurface7* src) {
    if (!src || !stableKeys || mapSize) return nullptr;
    if (lastSource == src && (!stableMap || stableMap->IsLost() == DD_OK)) return stableMap;
    if (stableMap) { stableMap->Release(); stableMap = nullptr; }
    lastSource = nullptr;
    DDSURFACEDESC2 d = {}; d.dwSize = sizeof(d);
    if (FAILED(src->GetSurfaceDesc(&d))) return nullptr;
    ReferenceProbe("format", d.ddpfPixelFormat.dwRGBAlphaBitMask, d.ddpfPixelFormat.dwRBitMask, d.ddpfPixelFormat.dwGBitMask, d.ddpfPixelFormat.dwBBitMask);
    if (d.dwWidth != 256 || d.dwHeight != 256 ||
        d.ddpfPixelFormat.dwRGBBitCount != 16 || d.ddpfPixelFormat.dwRGBAlphaBitMask != 0xf000 ||
        d.ddpfPixelFormat.dwRBitMask != 0xf00 || d.ddpfPixelFormat.dwGBitMask != 0xf0 ||
        d.ddpfPixelFormat.dwBBitMask != 0xf) return nullptr;
    std::vector<WORD> raw(65536), packed(65536);
    if (FAILED(src->Lock(nullptr, &d, DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, nullptr))) return nullptr;
    bool ok = d.lpSurface && d.lPitch >= 512;
    for (int y = 0; ok && y < 256; ++y)
        ok = SafeCopy(raw.data() + 256*y, static_cast<const BYTE*>(d.lpSurface) + y*d.lPitch, 512);
    if (FAILED(src->Unlock(nullptr)) || !ok) return nullptr;
    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&stableMap), &mod)) return nullptr;
    static constexpr std::uint64_t keys[] = {0x1620680EA19B79E1ull, 0x9F4CEAAF224FAFB7ull, 0xFC727CC6ECEFF1E6ull,
                                             0xE7D480E0ECAA94A9ull, 0x5B66917324135250ull};
    const auto original = XXH3_64bits(raw.data(), 131072);
    for (int i = 0; i < 5; ++i) {
        if (original == keys[i]) { lastSource = src; return nullptr; }
        HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(101 + 100*i), MAKEINTRESOURCEW(10));
        if (!res || SizeofResource(mod, res) != 262292) continue;
        const auto* bytes = static_cast<const BYTE*>(LockResource(LoadResource(mod, res)));
        if (!bytes) continue;
        unsigned error = 0;
        int common = 0, total = 0, changed = 0;
        for (int j = 0; j < 65536; ++j) {
            const BYTE* c = bytes + 148 + 4*j;
            packed[j] = WORD((c[3] >> 4) << 12 | (c[0] >> 4) << 8 | (c[1] >> 4) << 4 | (c[2] >> 4));
            if ((packed[j] | raw[j]) & 0x8000) {
                ++total;
                if (packed[j] & raw[j] & 0x8000) ++common;
                if (packed[j] != raw[j]) ++changed;
                for (int shift = 0; shift <= 8; shift += 4)
                    error += unsigned(std::abs(((packed[j] >> shift) & 15) - ((raw[j] >> shift) & 15)));
            }
        }
        ReferenceProbe("coast", common, total, changed, error);
        // Visit-to-visit colour rounding changes many texels. Require 99% land
        // overlap and at most one 4-bit step per channel on average.
        if (!total || common*100 < total*99 || error > unsigned(3*total) ||
            XXH3_64bits(packed.data(), 131072) != keys[i]) continue;
        IDirectDraw7* dd = nullptr;
        IUnknown* unk = nullptr;
        if (FAILED(src->GetDDInterface(reinterpret_cast<void**>(&unk))) || !unk) return nullptr;
        HRESULT hr = unk->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&dd));
        unk->Release();
        if (FAILED(hr) || !dd) return nullptr;
        DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
        desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        desc.dwWidth = desc.dwHeight = 256;
        desc.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
        desc.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
        desc.ddpfPixelFormat = d.ddpfPixelFormat;
        hr = dd->CreateSurface(&desc, &stableMap, nullptr);
        ReferenceProbe("create", unsigned(hr),0,0,0);
        dd->Release();
        if (FAILED(hr) || !stableMap) { stableMap = nullptr; return nullptr; }
        DDSURFACEDESC2 out = {}; out.dwSize = sizeof(out);
        ok = SUCCEEDED(stableMap->Lock(nullptr, &out, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr));
        if (ok) {
            ok = out.lpSurface && out.lPitch >= 512;
            if (ok) for (int y = 0; y < 256; ++y)
                memcpy(static_cast<BYTE*>(out.lpSurface) + y*out.lPitch, packed.data() + y*256, 512);
            if (FAILED(stableMap->Unlock(nullptr))) ok = false;
        }
        if (!ok) { stableMap->Release(); stableMap = nullptr; return nullptr; }
        if (LogFile) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"table-reference\",\"frame\":%ld,\"land\":%d,\"source\":\"%016llX\",\"key\":\"%016llX\",\"common\":%d,\"total\":%d,\"changed\":%d}\n",
                    Frames, i+1, original, keys[i], common, total, changed);
            ReleaseSRWLockExclusive(&LogLock);
        }
        lastSource = src;
        return stableMap;
    }
    lastSource = src;
    return nullptr;
}
