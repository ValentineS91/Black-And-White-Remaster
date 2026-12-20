// [interior] table_island=1 (20 Nov 2026, engine agent "island"): the main room's map table draws the land with the temple's
// own grid renderer 0x7977A0 (read in the disassembly; dispatcher return 0x797ED4 at +0x30 of the DIP 0x82F919). It builds a
// 65 x 65 grid, one vertex every 8 land cells (block (c>>1, r>>1) of the block table 0xE9C964/0xE9C564, cell ((c&1)*8,
// (r&1)*8), altitude = cell byte +4), in model space X = (c - N4) * S, Z = (r - N8) * S, Y = altitude * [0xC3720C] * S *
// [0x99EEA0], where the grid object (ECX on entry; kept in the function's frame, here at +0x70 of the DIP return slot) holds
// S at +0, N4 at +4, N8 at +8 and, from +0x14, one 12-byte record per grid vertex (altitude byte, base colour, specular).
// It transforms by [0xEA9EA0] (= the camera matrix 0xEA9E40), clips, and draws 5-row strips with one 256 px texture,
// colour = the record's colour x the cell's light byte (+3) (sea: plus 0x99EE50[altitude]). Seen from the room, 64 x 64
// quads of vertex colour: the "very low res" island.
// Here the table is drawn instead from the land itself: every second land cell (257 x 257 nodes over the rows the game drew,
// altitudes blurred once 3 x 3 so the 0.67-unit steps do not show as terraces), in the same model space and transform (WORLD
// from the matrix as the eyes route does), normals from the heights, the game's own map texture (uv = grid position / 64) and
// draw states (so the room's treatment of this draw still applies), vertex colour white (sea: + 0x99EE50 as the game), and the
// game's own vertex alpha per grid node, read from its strips (the table's round fade; quads with no alpha are left out: an
// opaque or alpha-0 sheet over the whole grid darkened the room by ~20%, launches island-a1..a5). The game's strips are dropped
// once the mesh is drawn for that matrix in that frame; a strip whose positions the reconstruction does not reproduce
// (0.5 px) is left to the old path. Colour stays the game's 256 px map (one texel per two land cells): only the relief is new.
// 0 = the game's grid (old).
namespace table_island {
static bool on = false;
static bool stableKeys = false;
static bool traceFallback = false; // diagnostic only, no draw-state changes
static bool probeStrips = false, retryStrips = false;   // [interior] table_probe, table_retry (both opt-in)
static bool smoothEdge = false;   // [interior] table_smooth_edge=1 (9 Dec 2026): smooth 65x65 alphaMesh perimeter via 3x3 blur + Catmull-Rom on 257x257 mesh
static int mapSize = 0;     // [interior] table_map (see EnsureFineMap)
static int step = 2;           // [interior] table_step: land cells per mesh quad (1, 2, 4)
static volatile LONG drawn = 0, dropped = 0, refused = 0;
static const char* lastRefusal = "";
static const int Side = 513, Cells = 512;
static unsigned char alt[Side * Side];
static unsigned char light[Side * Side];   // the cell's light byte (+3): the game's own per-cell shading
static bool altReady = false;
static float meshUv = 0.f;
static float meshS = 0.f; static int meshN4 = -999, meshN8 = -999; static float meshK = 0.f;
struct V { float x, y, z, nx, ny, nz; DWORD diffuse; float u, v; };
static const DWORD Fvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1;
struct Chunk { std::vector<V> v; std::vector<WORD> i; };
static std::vector<Chunk> chunks;
static LONG frameSeen = -1;
static int rowLo = 999, rowHi = -1, lastLo = 999, lastHi = -1;
// The game's vertex alpha per grid node (the table's round fade; 0 where no strip was drawn): this frame / last frame.
static unsigned char alphaNow[65 * 65], alphaLast[65 * 65], alphaMesh[65 * 65];
static float alphaSmooth[65 * 65];
static void UpdateAlphaSmooth() {
    for (int r = 0; r < 65; ++r) for (int c = 0; c < 65; ++c) {
        float s = 0.f, w = 0.f;
        for (int dr = -1; dr <= 1; ++dr) for (int dc = -1; dc <= 1; ++dc) {
            const int rr = (std::max)(0, (std::min)(64, r + dr)), cc = (std::max)(0, (std::min)(64, c + dc));
            const float ww = float((dc ? 1 : 2) * (dr ? 1 : 2));
            s += ww * float(alphaMesh[rr * 65 + cc]); w += ww;
        }
        const float v = s / w;
        alphaSmooth[r * 65 + c] = v < 1.f ? 0.f : v;
    }
}
static float NodeAlpha(int gx, int gz) {   // bilinear (or Catmull-Rom smoothed) in grid units (one grid step = 8 land cells)
    const float fx = gx / 8.f, fz = gz / 8.f;
    const int x0 = (std::min)(63, int(fx)), z0 = (std::min)(63, int(fz));
    const float tx = fx - x0, tz = fz - z0;
    if (smoothEdge) {
        auto C = [&](int c, int r) {
            c = (std::max)(0, (std::min)(64, c));
            r = (std::max)(0, (std::min)(64, r));
            return alphaSmooth[r * 65 + c];
        };
        auto catmull = [](float p0, float p1, float p2, float p3, float t) {
            const float t2 = t * t, t3 = t2 * t;
            return .5f * ((2.f * p1) + (-p0 + p2) * t + (2.f * p0 - 5.f * p1 + 4.f * p2 - p3) * t2 + (-p0 + 3.f * p1 - 3.f * p2 + p3) * t3);
        };
        float row[4];
        for (int j = -1; j <= 2; ++j)
            row[j + 1] = catmull(C(x0 - 1, z0 + j), C(x0, z0 + j), C(x0 + 1, z0 + j), C(x0 + 2, z0 + j), tx);
        const float v = catmull(row[0], row[1], row[2], row[3], tz);
        return v < 1.f ? 0.f : (std::min)(255.f, v);
    }
    auto A = [&](int c, int r) { return float(alphaMesh[r * 65 + c]); };
    return (A(x0, z0) * (1 - tx) + A(x0 + 1, z0) * tx) * (1 - tz) + (A(x0, z0 + 1) * (1 - tx) + A(x0 + 1, z0 + 1) * tx) * tz;
}   // grid rows the game drew this frame / last frame
static float matricesDrawn[2][12]; static int matrixCount = 0;
static LONG framesRecognised = 0;
static bool Refuse(const char* why) {
    lastRefusal = why;
    const LONG n = InterlockedIncrement(&refused);
    if (LogFile && (n <= 3 || n % 1000 == 0)) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"table-island-refused\",\"frame\":%ld,\"refused\":%ld,\"why\":\"%s\"}\n", Frames, n, why);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    return false;
}
static void Configure(const wchar_t* configuration) {
    on = GetPrivateProfileIntW(L"interior", L"table_island", 0, configuration) != 0;
    smoothEdge = GetPrivateProfileIntW(L"interior", L"table_smooth_edge", 0, configuration) != 0;
    traceFallback = GetPrivateProfileIntW(L"interior", L"table_fallback_probe", 0, configuration) != 0;
    probeStrips = GetPrivateProfileIntW(L"interior", L"table_probe", 0, configuration) != 0;
    stableKeys = GetPrivateProfileIntW(L"interior", L"table_reference", 0, configuration) != 0;
    retryStrips = GetPrivateProfileIntW(L"interior", L"table_retry", 0, configuration) != 0;
    step = int(GetPrivateProfileIntW(L"interior", L"table_step", 2, configuration));
    mapSize = int(GetPrivateProfileIntW(L"interior", L"table_map", 0, configuration));
    if (mapSize != 0 && mapSize != 512 && mapSize != 1024 && mapSize != 2048 && mapSize != 4096) mapSize = 2048;
    if (step != 1 && step != 2 && step != 4) step = 2;
}
static bool ReadAltitudes() {
    memset(alt, 0, sizeof(alt)); memset(light, 0, sizeof(light));
    int blocks = 0;
    __try {
        const LONG count = *reinterpret_cast<const volatile LONG*>(0x00e9cd70);
        for (LONG i = 1; i < count && i < 1025; ++i) {
            const unsigned char* block = *reinterpret_cast<const unsigned char* const*>(0x00e9c564 + 4 * i);
            if (!block) continue;
            const float x0 = *reinterpret_cast<const float*>(block + 0x90c), z0 = *reinterpret_cast<const float*>(block + 0x910);
            if (!std::isfinite(x0) || !std::isfinite(z0)) continue;
            const int bx = int(std::lround(x0 / 10.f)), bz = int(std::lround(z0 / 10.f));
            for (int r = 0; r < 17; ++r) for (int c = 0; c < 17; ++c) {
                const int gx = bx + r, gz = bz + c;
                if (gx < 0 || gz < 0 || gx >= Side || gz >= Side) continue;
                alt[gz * Side + gx] = block[8 * (r * 17 + c) + 4];
                light[gz * Side + gx] = block[8 * (r * 17 + c) + 3];
            }
            ++blocks;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return blocks > 0;
}
// [interior] table_map=N (20 Nov 2026, round 5): a crisp colour map for the table mesh, N x N texels over the grid (2048:
// 4 texels per land cell; 0 = the game's 256 px map as drawn). Built once from the game's own 256 px map (read from the strip's
// texture: 2 land cells per texel, the colours the game chose) and the land's altitudes: an altitude -> colour palette is taken
// from the map itself (each map texel's colour against the altitude under it), every fine texel gets the palette at its own
// (bilinear) altitude, times the map texel's own deviation from the palette (its local hue kept, bilinear); so the coast, the
// beaches and the altitude bands are as sharp as the altitudes (a quarter cell) while the colours stay the game's. Alpha: the
// map's (bilinear). One code path for any land: only the game's map and the land's altitudes are read.
static IDirectDrawSurface7* fineMap = nullptr;
static bool fineTried = false;
static int fineFailures = 0;
static const char* fineStep = "";
static bool DecodeMap(IDirectDrawSurface7* s, std::vector<float>& rgba, int& w, int& h) {
    DDSURFACEDESC2 d = {}; d.dwSize = sizeof(d);
    if (FAILED(s->Lock(nullptr, &d, DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, nullptr))) { fineStep = "map-lock"; return false; }
    bool ok = false;
    const DWORD bits = d.ddpfPixelFormat.dwRGBBitCount;
    if (!(d.ddpfPixelFormat.dwFlags & DDPF_FOURCC) && (bits == 16 || bits == 32) && d.lpSurface && d.dwWidth >= 16 && d.dwWidth <= 4096 && d.dwHeight == d.dwWidth) {
        w = int(d.dwWidth); h = int(d.dwHeight);
        rgba.assign(size_t(w) * h * 4, 1.f);
        const DWORD masks[4] = {d.ddpfPixelFormat.dwRBitMask, d.ddpfPixelFormat.dwGBitMask, d.ddpfPixelFormat.dwBBitMask,
            (d.ddpfPixelFormat.dwFlags & DDPF_ALPHAPIXELS) ? d.ddpfPixelFormat.dwRGBAlphaBitMask : 0u};
        int shift[4] = {}; float scale[4] = {};
        for (int c = 0; c < 4; ++c) {
            DWORD m = masks[c]; int sh = 0;
            if (!m) continue;
            while (!(m & 1)) { m >>= 1; ++sh; }
            shift[c] = sh; scale[c] = 1.f / float(m);
        }
        ok = true;
        for (int y = 0; y < h && ok; ++y) {
            const unsigned char* row = static_cast<const unsigned char*>(d.lpSurface) + size_t(d.lPitch) * y;
            static thread_local std::vector<unsigned char> line;
            line.resize(size_t(w) * (bits / 8));
            if (!SafeCopy(line.data(), row, line.size())) { ok = false; break; }
            for (int x = 0; x < w; ++x) {
                DWORD p = 0;
                if (bits == 16) { WORD q = 0; memcpy(&q, line.data() + size_t(x) * 2, 2); p = q; } else memcpy(&p, line.data() + size_t(x) * 4, 4);
                for (int c = 0; c < 4; ++c) if (masks[c]) rgba[(size_t(y) * w + x) * 4 + c] = float((p & masks[c]) >> shift[c]) * scale[c];
            }
        }
        if (!ok) fineStep = "map-read";
    } else fineStep = "map-format";
    s->Unlock(nullptr);
    return ok;
}
static float AltAt(float gx, float gz) {   // bilinear raw altitude at land-cell coordinates
    gx = (std::max)(0.f, (std::min)(float(Side - 1) - .001f, gx)); gz = (std::max)(0.f, (std::min)(float(Side - 1) - .001f, gz));
    const int x0 = int(gx), z0 = int(gz); const float tx = gx - x0, tz = gz - z0;
    auto A = [&](int x, int z) { return float(alt[z * Side + x]); };
    return (A(x0, z0) * (1 - tx) + A(x0 + 1, z0) * tx) * (1 - tz) + (A(x0, z0 + 1) * (1 - tx) + A(x0 + 1, z0 + 1) * tx) * tz;
}
static float LightAt(float gx, float gz) {
    gx = (std::max)(0.f, (std::min)(float(Side - 1) - .001f, gx)); gz = (std::max)(0.f, (std::min)(float(Side - 1) - .001f, gz));
    const int x0 = int(gx), z0 = int(gz); const float tx = gx - x0, tz = gz - z0;
    auto L = [&](int x, int z) { return float(light[z * Side + x]); };
    return (L(x0, z0) * (1 - tx) + L(x0 + 1, z0) * tx) * (1 - tz) + (L(x0, z0 + 1) * (1 - tx) + L(x0 + 1, z0 + 1) * tx) * tz;
}
static std::uint64_t mapKey = 0;   // the game's map texture as Remix keys it (XXH3 of its texels), logged: is it stable per land?
static IDirectDrawSurface7* EnsureFineMap(IDirect3DDevice7* device, IDirectDrawSurface7* gameMap) {
    if (fineMap || fineTried || mapSize <= 0) return fineMap;
    if (!gameMap) { fineStep = "no-map"; return nullptr; }
    std::vector<float> src; int w = 0, h = 0;
    if (!DecodeMap(gameMap, src, w, h)) { if (++fineFailures > 30) fineTried = true; return nullptr; }
    mapKey = objects_whole::TextureKey(device);
    fineTried = true;
    // Map texel (i, j) spans u in [i/w, (i+1)/w]; u = gx / 512 (one grid step = 8 cells = 1/64 of u).
    const float cellsPerTexel = float(Cells) / float(w);
    // Palette: colour against the mean altitude of each map texel's footprint (256 bins), gaps interpolated, smoothed +-2.
    static double sum[256][3]; static double n[256];
    memset(sum, 0, sizeof(sum)); memset(n, 0, sizeof(n));
    std::vector<float> centreAlt(size_t(w) * h), meanLight(size_t(w) * h);
    for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i) {
        float a = 0; int k = 0;
        for (float dz = .25f; dz < 1.f; dz += .5f) for (float dx = .25f; dx < 1.f; dx += .5f) { a += AltAt((i + dx) * cellsPerTexel, (j + dz) * cellsPerTexel); ++k; }
        a /= float(k);
        centreAlt[size_t(j) * w + i] = a;
        float l = 0; int kl = 0;
        for (float dz = .25f; dz < 1.f; dz += .5f) for (float dx = .25f; dx < 1.f; dx += .5f) { l += LightAt((i + dx) * cellsPerTexel, (j + dz) * cellsPerTexel); ++kl; }
        meanLight[size_t(j) * w + i] = l / float(kl);
        const int b = (std::max)(0, (std::min)(255, int(a + .5f)));
        const float* c = &src[(size_t(j) * w + i) * 4];
        for (int ch = 0; ch < 3; ++ch) sum[b][ch] += c[ch];
        n[b] += 1;
    }
    static float pal[256][3], palS[256][3];
    for (int a = 0; a < 256; ++a) {
        int lo = a, hi = a;
        while (lo >= 0 && n[lo] < 1) --lo;
        while (hi < 256 && n[hi] < 1) ++hi;
        for (int ch = 0; ch < 3; ++ch) {
            if (lo >= 0 && hi < 256 && lo != hi) { const double t = double(a - lo) / (hi - lo); pal[a][ch] = float(sum[lo][ch] / n[lo] * (1 - t) + sum[hi][ch] / n[hi] * t); }
            else if (lo >= 0) pal[a][ch] = float(sum[lo][ch] / n[lo]);
            else if (hi < 256) pal[a][ch] = float(sum[hi][ch] / n[hi]);
            else pal[a][ch] = .5f;
        }
    }
    for (int a = 0; a < 256; ++a) for (int ch = 0; ch < 3; ++ch) {   // smoothed, never across the sea level (4)
        float s = 0, k = 0;
        for (int d = -2; d <= 2; ++d) { const int b = a + d; if (b < 0 || b > 255 || ((a < 4) != (b < 4))) continue; s += pal[b][ch]; k += 1; }
        palS[a][ch] = s / k;
    }
    auto Pal = [&](float a, int ch) {
        a = (std::max)(0.f, (std::min)(255.f, a));
        const int a0 = int(a); const float t = a - a0;
        if (a0 >= 255) return palS[255][ch];
        if ((a0 < 4) != (a0 + 1 < 4)) return t < .5f ? palS[a0][ch] : palS[a0 + 1][ch];   // a crisp sea level
        return palS[a0][ch] * (1 - t) + palS[a0 + 1][ch] * t;
    };
    std::vector<float> ratio(size_t(w) * h * 3);   // each map texel's deviation from the palette (its own hue), clamped
    for (size_t t = 0; t < size_t(w) * h; ++t) for (int ch = 0; ch < 3; ++ch) {
        const float p = Pal(centreAlt[t], ch);
        ratio[t * 3 + ch] = p > .02f ? (std::max)(.5f, (std::min)(2.f, src[t * 4 + ch] / p)) : 1.f;
    }
    auto Bil = [&](const std::vector<float>& v, int stride, float x, float z, int ch) {   // texel-centre bilinear
        x = (std::max)(0.f, (std::min)(float(w - 1), x - .5f)); z = (std::max)(0.f, (std::min)(float(h - 1), z - .5f));
        const int x0 = (std::min)(w - 2, int(x)), z0 = (std::min)(h - 2, int(z)); const float tx = x - x0, tz = z - z0;
        auto V = [&](int i, int j) { return v[(size_t(j) * w + i) * stride + ch]; };
        return (V(x0, z0) * (1 - tx) + V(x0 + 1, z0) * tx) * (1 - tz) + (V(x0, z0 + 1) * (1 - tx) + V(x0 + 1, z0 + 1) * tx) * tz;
    };
    IDirectDrawSurface7* target = nullptr; IUnknown* unknown = nullptr; IDirectDraw7* draw = nullptr;
    if (FAILED(device->GetRenderTarget(&target)) || !target) { fineStep = "target"; return nullptr; }
    HRESULT hr = target->GetDDInterface(reinterpret_cast<void**>(&unknown)); target->Release();
    if (FAILED(hr) || !unknown) { fineStep = "dd"; return nullptr; }
    hr = unknown->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&draw)); unknown->Release();
    if (FAILED(hr) || !draw) { fineStep = "dd7"; return nullptr; }
    DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
    desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    desc.dwWidth = desc.dwHeight = DWORD(mapSize);
    desc.ddsCaps.dwCaps = DDSCAPS_TEXTURE; desc.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
    desc.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    desc.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS; desc.ddpfPixelFormat.dwRGBBitCount = 32;
    desc.ddpfPixelFormat.dwRBitMask = 0x00FF0000; desc.ddpfPixelFormat.dwGBitMask = 0x0000FF00;
    desc.ddpfPixelFormat.dwBBitMask = 0x000000FF; desc.ddpfPixelFormat.dwRGBAlphaBitMask = 0xFF000000;
    hr = draw->CreateSurface(&desc, &fineMap, nullptr); draw->Release();
    if (FAILED(hr) || !fineMap) { fineMap = nullptr; fineStep = "create"; return nullptr; }
    DDSURFACEDESC2 locked = {}; locked.dwSize = sizeof(locked);
    if (FAILED(fineMap->Lock(nullptr, &locked, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr))) { fineMap->Release(); fineMap = nullptr; fineStep = "lock"; return nullptr; }
    const float texPerFine = float(w) / float(mapSize), cellsPerFine = float(Cells) / float(mapSize);
    for (int y = 0; y < mapSize; ++y) {
        DWORD* row = reinterpret_cast<DWORD*>(static_cast<unsigned char*>(locked.lpSurface) + size_t(y) * locked.lPitch);
        for (int x = 0; x < mapSize; ++x) {
            const float a = AltAt((x + .5f) * cellsPerFine, (y + .5f) * cellsPerFine);
            const float mx = (x + .5f) * texPerFine, mz = (y + .5f) * texPerFine;
            DWORD out = 0;
            // the cell's own light against its map texel's mean: the per-cell shading the 256 px map averaged away
            const float lm = Bil(meanLight, 1, mx, mz, 0);
            const float lf = lm > 8.f ? (std::max)(.6f, (std::min)(1.5f, LightAt((x + .5f) * cellsPerFine, (y + .5f) * cellsPerFine) / lm)) : 1.f;
            for (int ch = 0; ch < 3; ++ch) {
                const float v = Pal(a, ch) * Bil(ratio, 3, mx, mz, ch) * lf;
                out |= DWORD((std::min)(255.f, (std::max)(0.f, v * 255.f + .5f))) << (16 - 8 * ch);
            }
            const float al = Bil(src, 4, mx, mz, 3);
            row[x] = out | (DWORD((std::min)(255.f, (std::max)(0.f, al * 255.f + .5f))) << 24);
        }
    }
    fineMap->Unlock(nullptr);
    fineStep = "ready";
    return fineMap;
}
static int meshRow0 = -1, meshRow1 = -1;
static bool landDirty = true;   // [interior] table_light: the land box needs recomputing (mesh or fade changed)
static DWORD meshAlpha = 255, stripLo = 0, stripHi = 0, stripFactor = 0;
static void BuildMesh(float S, int N4, int N8, float k, float uvStep, float u0, int row0, int row1) {
    chunks.clear();
    static float h[Side * Side];
    for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x) {   // 3 x 3 binomial blur of the altitudes
        float s = 0, w = 0;
        for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
            const int xx = (std::max)(0, (std::min)(Side - 1, x + dx)), zz = (std::max)(0, (std::min)(Side - 1, z + dz));
            const float ww = float((dx ? 1 : 2) * (dz ? 1 : 2));
            s += ww * alt[zz * Side + xx]; w += ww;
        }
        h[z * Side + x] = s / w;
    }
    // Only the grid rows the game drew (row r = land cell 8 r along z): the table's own extent.
    const int nodes = Cells / step + 1;               // 257 at step 2
    const int z0 = row0 * 8 / step, z1 = (std::min)(nodes - 1, row1 * 8 / step);
    const int per = 129;                              // nodes per chunk side (shared edge): <= 65535 vertices
    for (int cz = z0; cz < z1; cz += per - 1) for (int cx = 0; cx < nodes - 1; cx += per - 1) {
        Chunk ch;
        const int nx = (std::min)(per, nodes - cx), nz = (std::min)(per, z1 + 1 - cz);
        for (int j = 0; j < nz; ++j) for (int i = 0; i < nx; ++i) {
            const int gx = (cx + i) * step, gz = (cz + j) * step;
            auto H = [&](int x, int z) { x = (std::max)(0, (std::min)(Side - 1, x)); z = (std::max)(0, (std::min)(Side - 1, z)); return h[z * Side + x] * k; };
            V v = {};
            v.x = (gx / 8.f - N4) * S; v.z = (gz / 8.f - N8) * S; v.y = H(gx, gz);
            const float dx = (H(gx + step, gz) - H(gx - step, gz)) / (2.f * step / 8.f * S);
            const float dz = (H(gx, gz + step) - H(gx, gz - step)) / (2.f * step / 8.f * S);
            const float len = std::sqrt(dx * dx + 1.f + dz * dz);
            v.nx = -dx / len; v.ny = 1.f / len; v.nz = -dz / len;
            const int a = alt[(std::min)(gz, Side - 1) * Side + (std::min)(gx, Side - 1)];
            DWORD tint = 0;
            if (a < 4) SafeCopy(&tint, reinterpret_cast<const void*>(uintptr_t(0x0099ee50 + 4 * a)), 4);
            const DWORD al = DWORD((std::min)(255.f, NodeAlpha(gx, gz) + .5f)) << 24;
            v.diffuse = al | (a < 4 ? ((0x00ffffffu + tint) & 0x00ffffffu) : 0x00ffffffu);   // as the game: white, sea + 0x99EE50[a]; the game's alpha
            v.u = u0 + gx / 8.f * uvStep; v.v = u0 + gz / 8.f * uvStep;   // the game's map texture: one step per grid vertex
            ch.v.push_back(v);
        }
        for (int j = 0; j + 1 < nz; ++j) for (int i = 0; i + 1 < nx; ++i) {
            const WORD a = WORD(j * nx + i), b = WORD(a + 1), c = WORD(a + nx), d = WORD(c + 1);
            if (!(ch.v[a].diffuse >> 24) && !(ch.v[b].diffuse >> 24) && !(ch.v[c].diffuse >> 24) && !(ch.v[d].diffuse >> 24)) continue;   // outside the table
            ch.i.insert(ch.i.end(), {a, c, b, b, c, d});
        }
        if (ch.i.empty()) continue;
        chunks.push_back(std::move(ch));
    }
    meshS = S; meshN4 = N4; meshN8 = N8; meshK = k; meshUv = uvStep; meshRow0 = row0; meshRow1 = row1; landDirty = true;
}
// A strip clipped at the edge of the screen can have fewer than three visible
// vertices in the stride-seven sample. For such a strip only, the original
// unprojected texture coordinates identify a candidate row. Require agreement
// across ALL visible grid vertices, at the same half-pixel tolerance as Draw.
struct StripCheck {
    int row = -1, visible = 0, sparse = 0, checked = 0;
    bool valid = false;
    float uvError = 0.f, pixelError = 0.f;
    const char* reason = "insufficient-visible";
};
static StripCheck CheckStrip(const void* vertices, DWORD count, const unsigned char* rec, const float* m,
                             const CpuCamera& cpu, float S, int N4, int N8, float k) {
    StripCheck z;
    float du = 0.f, origin = 0.f;
    if (!SafeCopy(&du, reinterpret_cast<const void*>(0x008d8bd0), 4) ||
        !SafeCopy(&origin, reinterpret_cast<const void*>(0x008aa398), 4) ||
        !std::isfinite(du) || !std::isfinite(origin) || du <= 0.f) { z.reason = "uv-scale"; return z; }
    for (DWORD q = 0; q < count && q < 325; ++q) {
        DWORD code = 1;
        if (!SafeCopy(&code, reinterpret_cast<const void*>(uintptr_t(0x00e3b5e0 + 4 * q)), 4)) {
            z.reason = "clip-unreadable"; return z;
        }
        if (code) continue;
        ++z.visible;
        if (q % 7 == 0) ++z.sparse;
        const auto* v = static_cast<const unsigned char*>(vertices) + size_t(q) * 32;
        float seen[2] = {}, uv[2] = {};
        if (!SafeCopy(seen, v, sizeof(seen)) || !SafeCopy(uv, v + 24, sizeof(uv)) ||
            !std::isfinite(seen[0]) || !std::isfinite(seen[1]) || !std::isfinite(uv[0]) || !std::isfinite(uv[1])) {
            z.reason = "vertex-invalid"; return z;
        }
        const int c = int(q % 65), offset = int(q / 65);
        if (z.row < 0) {
            const float candidate = (uv[1] - origin) / du - float(offset);
            if (!(candidate >= -.01f && candidate <= 64.01f)) { z.reason = "uv-row"; return z; }
            z.row = int(candidate + .5f);
            if ((count - 1) / 65 >= DWORD(65 - z.row)) { z.reason = "row-bounds"; return z; }
        }
        const int r = z.row + offset;
        const float errU = std::abs(uv[0] - (origin + c * du));
        const float errV = std::abs(uv[1] - (origin + r * du));
        z.uvError = (std::max)(z.uvError, (std::max)(errU, errV));
        if (!std::isfinite(z.uvError)) { z.uvError = -1.f; z.reason = "uv-invalid"; return z; }
        if (z.uvError > .00001f) { z.reason = "uv-mismatch"; return z; }
        const float X = (c - N4) * S, Z = (r - N8) * S, Y = rec[(r * 65 + c) * 12] * k;
        float o[3];
        for (int j = 0; j < 3; ++j) o[j] = X * m[j] + Y * m[3 + j] + Z * m[6 + j] + m[9 + j];
        if (!(o[2] > 0.f) || !std::isfinite(o[2])) { z.reason = "depth"; return z; }
        const float sx = (o[0] / o[2] + 1) * cpu.halfW, sy = cpu.halfH - cpu.halfH * o[1] / o[2];
        const float dx = std::abs(sx - seen[0]), dy = std::abs(sy - seen[1]);
        if (!std::isfinite(dx) || !std::isfinite(dy)) { z.reason = "projection-invalid"; return z; }
        z.pixelError = (std::max)(z.pixelError, (std::max)(dx, dy));
        if (z.pixelError > .5f) { z.reason = "projection-mismatch"; return z; }
        ++z.checked;
    }
    if (z.checked >= 3) { z.valid = true; z.reason = z.sparse < 3 ? "sparse-recoverable" : "verified"; }
    return z;
}

// Probe the game's bound texture before any substitution. This CPU key is a
// candidate for the installed material, not proof the RTX replacement was resident.
#include "TableReference.inc"
static void ProbeStrip(IDirect3DDevice7* device, DWORD count, const StripCheck& z, int originalRow, bool recovered) {
    DWORD width = 0, height = 0, bits = 0;
    std::uint64_t key = 0;
    IDirectDrawSurface7* src = nullptr;
    if (SUCCEEDED(device->GetTexture(0, &src)) && src) {
        DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
        if (SUCCEEDED(src->GetSurfaceDesc(&desc))) {
            width = desc.dwWidth; height = desc.dwHeight; bits = desc.ddpfPixelFormat.dwRGBBitCount;
            if (width == 256 && height == 256 && (bits == 16 || bits == 32)) key = objects_whole::TextureKey(device);
        }
        src->Release();
    }
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"table-strip-probe\",\"frame\":%ld,\"count\":%lu,\"original_row\":%d,"
        "\"uv_row\":%d,\"reason\":\"%s\",\"visible\":%d,\"sparse\":%d,\"checked\":%d,\"uv_error\":%.7f,"
        "\"pixel_error\":%.4f,\"recovered\":%d,\"source\":[%lu,%lu,%lu],\"source_key\":\"%016llX\"}\n",
        Frames, count, originalRow, z.row, z.reason, z.visible, z.sparse, z.checked, z.uvError, z.pixelError,
        recovered ? 1 : 0, width, height, bits, static_cast<unsigned long long>(key));
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
}
// Called for a DIP 0x82F919 indoors. true: handled (mesh drawn or strip dropped); false: the old path draws the strip.
// Measure the submitted triangles, including extra vertices generated by clipping.
// Projected areas can overlap. They do not establish depth, blend state, or pixel coverage.
static void TraceFallback(const void* vertices, DWORD count, D3DPRIMITIVETYPE type,
                          const WORD* indices, DWORD indexCount, const StripCheck& z, const CpuCamera& cpu) {
    if (!LogFile) return;
    struct TL { float x, y, depth, rhw; DWORD diffuse, specular; float u, v; };
    static_assert(sizeof(TL) == 32, "table vertex layout");
    bool ok = type == D3DPT_TRIANGLELIST && count <= 1024 && indexCount > 0 && indexCount <= 6144 &&
              !(indexCount % 3) && indices;
    static TL points[1024];
    static WORD ids[6144];
    if (ok) ok = SafeCopy(points, vertices, count * sizeof(TL)) &&
                 SafeCopy(ids, indices, indexCount * sizeof(WORD));
    float left = 0, top = 0, right = 0, bottom = 0;
    DWORD nonzero = 0, peak = 0, valid = 0;
    double area = 0, active = 0;
    for (DWORD i = 0; ok && i < indexCount; i += 3) {
        if (ids[i] >= count || ids[i+1] >= count || ids[i+2] >= count) { ok = false; break; }
        const TL& a = points[ids[i]];
        const TL& b = points[ids[i+1]];
        const TL& c = points[ids[i+2]];
        const double tri = .5 * std::abs(double(b.x - a.x) * (c.y - a.y) - double(b.y - a.y) * (c.x - a.x));
        if (!std::isfinite(tri)) { ok = false; break; }
        if (!tri) continue;
        ++valid;
        area += tri;
        const DWORD alpha = (std::max)(a.diffuse >> 24, (std::max)(b.diffuse >> 24, c.diffuse >> 24));
        if (!alpha) continue;
        peak = (std::max)(peak, alpha);
        active += tri;
        if (!nonzero) { left = right = a.x; top = bottom = a.y; }
        ++nonzero;
        for (int j = 0; j < 3; ++j) {
            const TL& p = points[ids[i + j]];
            left = (std::min)(left, p.x); right = (std::max)(right, p.x);
            top = (std::min)(top, p.y); bottom = (std::max)(bottom, p.y);
        }
    }
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"table-fallback\",\"frame\":%ld,\"reason\":\"%s\",\"row\":%d,"
        "\"type\":%d,\"vertices\":%lu,\"indices\":%lu,\"ok\":%d,\"triangles\":%lu,\"area\":%.3f,"
        "\"active\":%lu,\"active_area\":%.3f,\"peak_alpha\":%lu,\"bounds\":[%.2f,%.2f,%.2f,%.2f],"
        "\"screen\":[%.0f,%.0f],\"checked\":%d,\"pixel_error\":%.4f}\n",
        Frames, z.reason, z.row, int(type), count, indexCount, ok ? 1 : 0, valid, area,
        nonzero, active, peak, left, top, right, bottom, cpu.halfW * 2, cpu.halfH * 2, z.checked, z.pixelError);
    ReleaseSRWLockExclusive(&LogLock);
}

static bool Draw(IDirect3DDevice7* device, void* caller, const void* returnSlot, DWORD fvf, const void* vertices, DWORD count,
                 D3DPRIMITIVETYPE type, const WORD* indices, DWORD indexCount) {
    if (!on || caller != reinterpret_cast<void*>(0x0082f919) || !interior::Inside()) return false;
    DWORD parent = 0;
    if (!SafeCopy(&parent, static_cast<const unsigned char*>(returnSlot) + 0x30, 4) || parent != 0x00797ed4u) return false;
    if (fvf != 0x1c4u || vertices != reinterpret_cast<const void*>(0x00e437e0) || count < 65) return Refuse("table-shape");
    DWORD object = 0, mAddr = 0;
    float S = 0; int N4 = 0, N8 = 0;
    if (!SafeCopy(&object, static_cast<const unsigned char*>(returnSlot) + 0x70, 4) || !object ||
        !SafeCopy(&S, reinterpret_cast<const void*>(static_cast<uintptr_t>(object)), 4) ||
        !SafeCopy(&N4, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 4), 4) ||
        !SafeCopy(&N8, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 8), 4) ||
        !SafeCopy(&mAddr, reinterpret_cast<const void*>(0x00ea9ea0), 4) || !mAddr) return Refuse("table-unreadable");
    if (!std::isfinite(S) || S <= 0 || S > 1000 || N4 < -64 || N4 > 128 || N8 < -64 || N8 > 128) return Refuse("table-object");
    float m[12];
    if (!SafeCopy(m, reinterpret_cast<const void*>(static_cast<uintptr_t>(mAddr)), sizeof(m))) return Refuse("table-unreadable");
    for (float f : m) if (!std::isfinite(f)) return Refuse("table-matrix");

    lastVisit = Frames;
    if (Frames != frameSeen) { frameSeen = Frames; matrixCount = 0; ++framesRecognised; lastLo = rowLo; lastHi = rowHi; rowLo = 999; rowHi = -1;
        memcpy(alphaLast, alphaNow, sizeof(alphaNow)); memset(alphaNow, 0, sizeof(alphaNow)); }
    float hs = 0, kk = 0;
    SafeCopy(&hs, reinterpret_cast<const void*>(0x00c3720c), 4); SafeCopy(&kk, reinterpret_cast<const void*>(0x0099eea0), 4);
    const float k = hs * S * kk;
    if (!std::isfinite(k) || k <= 0) return Refuse("table-height-scale");
    const CpuCamera cpu = CpuCamera::Read();
    if (!cpu.valid) return Refuse("table-camera");
    // The reconstruction must reproduce the game's own projection of this strip's unclipped vertices (row offset searched).
    static unsigned char rec[65 * 65 * 12];
    if (!SafeCopy(rec, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 0x14), sizeof(rec))) return Refuse("table-unreadable");
    int bestRow = -1, bestOk = 0;
    for (int r0 = 0; r0 + (int(count) - 1) / 65 < 65 && bestRow < 0; ++r0) {
        int ok = 0, bad = 0;
        for (DWORD q = 0; q < count && q < 325 && bad == 0 && ok < 6; q += 7) {
            DWORD code = 1; float seen[2] = {};
            if (!SafeCopy(&code, reinterpret_cast<const void*>(uintptr_t(0x00e3b5e0 + 4 * q)), 4) || code) continue;
            if (!SafeCopy(seen, static_cast<const unsigned char*>(vertices) + size_t(q) * 32, 8)) continue;
            const int c = int(q % 65), r = r0 + int(q / 65);
            const float X = (c - N4) * S, Z = (r - N8) * S, Y = rec[(r * 65 + c) * 12] * k;
            float o[3];
            for (int j = 0; j < 3; ++j) o[j] = X * m[j] + Y * m[3 + j] + Z * m[6 + j] + m[9 + j];
            if (!(o[2] > 0)) { ++bad; break; }
            const float sx = (o[0] / o[2] + 1) * cpu.halfW, sy = cpu.halfH - cpu.halfH * o[1] / o[2];
            if (std::abs(sx - seen[0]) > .5f || std::abs(sy - seen[1]) > .5f) ++bad; else ++ok;
        }
        if (!bad && ok >= 3) { bestRow = r0; bestOk = ok; }
    }
    if (probeStrips || retryStrips) {
        static DWORD lastSample[2] = {};
        const DWORD now = static_cast<DWORD>(Frames);
        DWORD& sample = lastSample[bestRow < 0 ? 1 : 0];
        const bool logSample = probeStrips && LogFile && (!sample || now - sample >= 120);
        if (logSample || (retryStrips && bestRow < 0)) {
            const StripCheck z = CheckStrip(vertices, count, rec, m, cpu, S, N4, N8, k);
            const bool recovered = retryStrips && bestRow < 0 && z.valid && z.sparse < 3;
            if (logSample) { sample = now; ProbeStrip(device, count, z, bestRow, recovered); }
            if (recovered) { bestRow = z.row; bestOk = z.checked; }
        }
    }
    if (bestRow < 0) {
        if (traceFallback) TraceFallback(vertices, count, type, indices, indexCount,
            CheckStrip(vertices, count, rec, m, cpu, S, N4, N8, k), cpu);
        return Refuse("table-mismatch");
    }
    if (matrixCount == 0 || !memcmp(matricesDrawn[0], m, sizeof(m)))   // the first matrix's strips give the alpha
        for (DWORD q = 0; q < count && q < 325; ++q) {
            const int c = int(q % 65), r = bestRow + int(q / 65);
            DWORD col = 0;
            if (r < 65 && SafeCopy(&col, static_cast<const unsigned char*>(vertices) + size_t(q) * 32 + 16, 4)) alphaNow[r * 65 + c] = (unsigned char)(col >> 24);
        }
    rowLo = (std::min)(rowLo, bestRow); rowHi = (std::max)(rowHi, bestRow + int((count < 325 ? count : 325) - 1) / 65);
    for (int q = 0; q < matrixCount; ++q) if (!memcmp(matricesDrawn[q], m, sizeof(m))) { InterlockedIncrement(&dropped); return true; }
    if (matrixCount >= 2) return Refuse("table-matrices");
    if (framesRecognised < 30) return Refuse("table-warming");   // the grid's records are complete after a few frames
    if (lastHi < lastLo) return Refuse("table-window");          // last frame's rows give the table's extent
    if (!altReady) { altReady = ReadAltitudes(); if (!altReady) return Refuse("table-land"); }
    float uvStep = 0, u0 = 0;
    SafeCopy(&uvStep, reinterpret_cast<const void*>(0x008d8bd0), 4); SafeCopy(&u0, reinterpret_cast<const void*>(0x008aa398), 4);
    if (!std::isfinite(uvStep) || !std::isfinite(u0)) return Refuse("table-uv");
    bool coverChanged = false;
    for (int q = 0; q < 65 * 65 && !coverChanged; ++q) coverChanged = (alphaLast[q] != 0) != (alphaMesh[q] != 0);
    const bool alphaChanged = memcmp(alphaLast, alphaMesh, sizeof(alphaMesh)) != 0;
    memcpy(alphaMesh, alphaLast, sizeof(alphaMesh));
    if (smoothEdge) UpdateAlphaSmooth();
    if (chunks.empty() || coverChanged || meshS != S || meshN4 != N4 || meshN8 != N8 || meshK != k || meshUv != uvStep || meshRow0 != lastLo || meshRow1 != lastHi)
        BuildMesh(S, N4, N8, k, uvStep, u0, lastLo, lastHi);
    // The strip's own vertex alpha (the glow treatment indoors may have scaled it) on every mesh vertex.
    {
        DWORD colour = 0xFFFFFFFFu;
        for (DWORD q = 0; q < count && q < 325; ++q) {
            DWORD code = 1;
            if (SafeCopy(&code, reinterpret_cast<const void*>(uintptr_t(0x00e3b5e0 + 4 * q)), 4) && !code &&
                SafeCopy(&colour, static_cast<const unsigned char*>(vertices) + size_t(q) * 32 + 16, 4)) break;
        }
        stripLo = 255; stripHi = 0;
        for (DWORD q = 0; q < count && q < 325; ++q) {
            DWORD c = 0;
            if (SafeCopy(&c, static_cast<const unsigned char*>(vertices) + size_t(q) * 32 + 16, 4)) { stripLo = (std::min)(stripLo, c >> 24); stripHi = (std::max)(stripHi, c >> 24); }
        }
        device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &stripFactor);
        (void)colour;
        if (alphaChanged && !chunks.empty())   // the fade can change (the table fades in): vertex alpha only, same mesh key
            for (Chunk& ch : chunks) for (V& v : ch.v) {
                const float gx = v.u / uvStep * 8.f, gz = v.v / uvStep * 8.f;
                v.diffuse = (v.diffuse & 0x00ffffffu) | (DWORD((std::min)(255.f, NodeAlpha(int(gx + .5f), int(gz + .5f)) + .5f)) << 24);
            }
        if (alphaChanged) landDirty = true;
        meshAlpha = stripHi;
    }
    D3DMATRIX world = {};
    {
        float* o = &world._11;
        for (int r = 0; r < 4; ++r) {
            float row[3] = {m[r * 3] / cpu.cotX, m[r * 3 + 1] / cpu.cotY, m[r * 3 + 2]};
            if (r == 3) for (int q = 0; q < 3; ++q) row[q] -= cpu.t[q];
            for (int j = 0; j < 3; ++j) o[r * 4 + j] = row[0] * cpu.inv[j] + row[1] * cpu.inv[3 + j] + row[2] * cpu.inv[6 + j];
            o[r * 4 + 3] = r == 3 ? 1.f : 0.f;
        }
    }
    D3DMATRIX savedWorld, savedView, savedProjection;
    DWORD rs[4] = {}, ts[4] = {};
    IDirectDrawSurface7* savedTex[2] = {};
    device->GetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld); device->GetTransform(D3DTRANSFORMSTATE_VIEW, &savedView);
    device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &savedProjection);
    device->GetRenderState(D3DRENDERSTATE_LIGHTING, &rs[0]); device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &rs[1]);
    device->GetRenderState(D3DRENDERSTATE_CULLMODE, &rs[2]); device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &rs[3]);
    device->GetTextureStageState(0, D3DTSS_COLOROP, &ts[0]); device->GetTextureStageState(0, D3DTSS_COLORARG1, &ts[1]);
    device->GetTextureStageState(0, D3DTSS_ALPHAOP, &ts[2]); device->GetTextureStageState(1, D3DTSS_COLOROP, &ts[3]);
    device->GetTexture(0, &savedTex[0]); device->GetTexture(1, &savedTex[1]);
    D3DMATRIX view = cpu.View(), projection = cpu.Projection();
    device->SetTransform(D3DTRANSFORMSTATE_WORLD, &world); device->SetTransform(D3DTRANSFORMSTATE_VIEW, &view);
    reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &projection);
    device->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    device->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    if (IDirectDrawSurface7* fine = EnsureFineMap(device, savedTex[0])) device->SetTexture(0, fine);   // [interior] table_map
    else if (IDirectDrawSurface7* ref = CampaignMap(savedTex[0])) {
        const HRESULT bound = device->SetTexture(0, ref);
        if (FAILED(bound)) ReferenceProbe("bind-failed", unsigned(bound), 0, 0, 0);
    }
    HRESULT result = S_OK;
    for (Chunk& ch : chunks)
        if (FAILED(reinterpret_cast<IndexedFn>(OriginalTable[26])(device, D3DPT_TRIANGLELIST, Fvf, ch.v.data(), DWORD(ch.v.size()), ch.i.data(), DWORD(ch.i.size()), 0))) result = E_FAIL;
    device->SetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld); device->SetTransform(D3DTRANSFORMSTATE_VIEW, &savedView);
    device->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &savedProjection);
    device->SetRenderState(D3DRENDERSTATE_LIGHTING, rs[0]); device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, rs[1]);
    device->SetRenderState(D3DRENDERSTATE_CULLMODE, rs[2]); device->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, rs[3]);
    device->SetTextureStageState(0, D3DTSS_COLOROP, ts[0]); device->SetTextureStageState(0, D3DTSS_COLORARG1, ts[1]);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, ts[2]); device->SetTextureStageState(1, D3DTSS_COLOROP, ts[3]);
    device->SetTexture(0, savedTex[0]); device->SetTexture(1, savedTex[1]);
    for (IDirectDrawSurface7* t : savedTex) if (t) t->Release();
    if (FAILED(result)) return Refuse("table-draw");
    if (matrixCount == 0 && interior::Det3(world) > 0.f) {   // [interior] table_light: the island's world box (main matrix only)
        static float lo[3], hi[3]; static const void* boxOf = nullptr; static size_t boxChunks = 0;
        if (landDirty || boxOf != chunks.data() || boxChunks != chunks.size()) {
            landDirty = false; boxOf = chunks.data(); boxChunks = chunks.size();
            for (int j = 0; j < 3; ++j) { lo[j] = 1e30f; hi[j] = -1e30f; }
            for (const Chunk& ch : chunks) for (const V& v : ch.v) {   // the land only (altitude 3 and up: the map's opaque texels), inside the fade
                if (!(v.diffuse >> 24) || v.y < 3.f * meshK) continue;
                lo[0] = (std::min)(lo[0], v.x); lo[1] = (std::min)(lo[1], v.y); lo[2] = (std::min)(lo[2], v.z);
                hi[0] = (std::max)(hi[0], v.x); hi[1] = (std::max)(hi[1], v.y); hi[2] = (std::max)(hi[2], v.z);
            }
        }
        if (lo[0] <= hi[0]) { interior::WorldBox(world, lo, hi, interior::tableLo, interior::tableHi); interior::tableSeen = Frames; }
    }
    memcpy(matricesDrawn[matrixCount++], m, sizeof(m));
    const LONG n = InterlockedIncrement(&drawn);
    if (LogFile && (n == 1 || n % 600 == 0)) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"table-island\",\"frame\":%ld,\"drawn\":%ld,\"dropped\":%ld,\"refused\":%ld,\"last_refusal\":\"%s\",\"object\":\"%08lx\",\"S\":%.4f,\"N4\":%d,\"N8\":%d,\"k\":%.5f,\"hs\":%.4f,\"kk\":%.4f,\"row\":%d,\"rows\":[%d,%d],\"alpha\":%lu,\"strip_alpha\":[%lu,%lu],\"factor\":\"%08lx\",\"checked\":%d,\"chunks\":%zu,\"uv_step\":%.5f,\"u0\":%.4f,\"map\":\"%s\",\"map_key\":\"%016llX\"}\n",
            Frames, n, dropped, refused, lastRefusal, object, S, N4, N8, k, hs, kk, bestRow, meshRow0, meshRow1, meshAlpha, stripLo, stripHi, stripFactor, bestOk, chunks.size(), meshUv, u0, fineStep, static_cast<unsigned long long>(mapKey));
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    return true;
}
} // namespace table_island
