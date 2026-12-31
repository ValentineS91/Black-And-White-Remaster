// The engine rebuilds the table texture between visits. Match its coastline and
// colours to a captured campaign reference, then bind that reference only for
// the relief draw. Never modify a game-owned surface or guess on custom maps.
//
// The public build (30 Dec 2026) carries no captured picture. It has a mark per land instead, written by
// tools/buildings/table_marks.py: the coastline as one bit per texel, an average colour for each of 8 x 8 squares and
// the key of the plain picture those two make. The land is recognised by the same two tests, and that plain picture is
// what is bound: table_marks.usda gives its key the same remade map as the captured reference has.
struct Mark { BYTE land[8192]; BYTE mean[8][8][3]; std::uint64_t key; };
static_assert(sizeof(Mark) == 8392, "table_marks.py writes this layout");
static bool Coast(const Mark& m, int j) { return (m.land[j >> 3] >> (j & 7) & 1) != 0; }
static void PaintMark(const Mark& m, WORD* out) {
    for (int j = 0; j < 65536; ++j) {
        const BYTE* c = m.mean[j >> 13][(j >> 5) & 7];
        out[j] = Coast(m, j) ? WORD(0xf000 | ((c[0] + 8) / 17) << 8 | ((c[1] + 8) / 17) << 4 | ((c[2] + 8) / 17)) : WORD(0);
    }
}
// The same limits as for a captured reference: 99% of the land in common, and one 4-bit step (17 of 255) per channel.
static bool FitsMark(const Mark& m, const WORD* raw, int& common, int& total, unsigned& error) {
    unsigned sum[8][8][3] = {}, count[8][8] = {}, texels = 0;
    double off = 0.0;
    common = total = 0;
    for (int j = 0; j < 65536; ++j) {
        const bool a = Coast(m, j), b = (raw[j] & 0x8000) != 0;
        total += a || b;
        if (!a || !b) continue;
        ++common;
        const int y = j >> 13, x = (j >> 5) & 7;
        ++count[y][x];
        for (int c = 0; c < 3; ++c) sum[y][x][c] += ((raw[j] >> (8 - 4 * c)) & 15) * 17;
    }
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) {
        if (!count[y][x]) continue;
        texels += count[y][x];
        for (int c = 0; c < 3; ++c) off += std::fabs(double(sum[y][x][c]) - double(m.mean[y][x][c]) * count[y][x]);
    }
    error = texels ? unsigned(off * 1000.0 / (17.0 * 3.0 * texels)) : ~0u;   // thousandths of a step
    return total && common * 100 >= total * 99 && error <= 1000;
}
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
    const HRSRC markRes = FindResourceW(mod, MAKEINTRESOURCEW(601), MAKEINTRESOURCEW(10));
    const Mark* marks = markRes && SizeofResource(mod, markRes) == 5 * sizeof(Mark)
        ? static_cast<const Mark*>(LockResource(LoadResource(mod, markRes))) : nullptr;
    for (int i = 0; i < 5; ++i) {
        if (original == keys[i]) { lastSource = src; return nullptr; }
        const std::uint64_t key = marks ? marks[i].key : keys[i];
        unsigned error = 0;
        int common = 0, total = 0, changed = 0;
        const BYTE* bytes = nullptr;
        if (marks) {
            const bool fits = FitsMark(marks[i], raw.data(), common, total, error);
            ReferenceProbe("mark", common, total, unsigned(i + 1), error);
            if (!fits) continue;
            PaintMark(marks[i], packed.data());
        } else {
            HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(101 + 100*i), MAKEINTRESOURCEW(10));
            if (!res || SizeofResource(mod, res) != 262292) continue;
            bytes = static_cast<const BYTE*>(LockResource(LoadResource(mod, res)));
            if (!bytes) continue;
        }
        for (int j = 0; bytes && j < 65536; ++j) {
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
        if (bytes) ReferenceProbe("coast", common, total, changed, error);
        // Visit-to-visit colour rounding changes many texels. Require 99% land
        // overlap and at most one 4-bit step per channel on average.
        if (!total || common*100 < total*99 || (bytes && error > unsigned(3*total)) ||
            XXH3_64bits(packed.data(), 131072) != key) continue;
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
                    Frames, i+1, original, key, common, total, changed);
            ReleaseSRWLockExclusive(&LogLock);
        }
        lastSource = src;
        return stableMap;
    }
    lastSource = src;
    return nullptr;
}
