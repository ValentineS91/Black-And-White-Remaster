// [sky] hires_dir=<folder> (18 Dec 2026): the sky dome drawn from high-resolution copies of the nine 2001 sky
// pictures instead of the game's 256 px blend. Included inside namespace sky_time (SkyTime.inc), after Debanded.
//
// What the game does (runblack.exe, static analysis 18 Dec 2026):
//  - the nine pictures are loaded into images [0xFA26E8 + 4*i] (record +0xC = texels; X1R5G5B5, or R5G6B5 when
//    [0xEDD46C] is set), i = alignment layer + 3 * time of day (0 day, 1 dusk, 2 night);
//  - 0x86A330 (each frame) refills 32 rows of the three dome surfaces [0xFA2738 + 4*layer] through 0x86B7F0(blend,
//    row, 32); the blend [0xFA26C0] it uses is latched from the sky's blend [0xFA26BC] only when a whole pass is
//    done (row cursor [0xFA26B8] at 256, or 128 with [0xEDD470]) and the two differ by more than 0.03;
//  - 0x86B7F0: blend b <= 1 -> times (0,1) and w = b*255, else times (1,2) and w = (b-1)*255; 0x86B9A0 writes
//    texel = (A*(255-w))>>8 + (B*w)>>8 per 5-bit channel, A and B the layer's pictures for those times;
//  - the surfaces are marked for upload (+0x138 = 1) only when a pass writes its last rows, so the texture the dome
//    draws with holds the blend of the last completed pass until the next one completes (launch sky-smooth-4: a model
//    that took the rows below the cursor as current missed by a pass while the sky moved);
//  - SkyDome 0x86B6B0 draws one layer, or two for the good/neutral/evil cross-fade (alpha).
// So the dome's texture is a linear blend of two known pictures by a weight the game holds in memory. The bridge
// reads that weight ([0xFA26C0], as of the last completed pass) rather than fitting it, finds which layer the bound texture is by comparing a
// sample of its texels with the blend predicted from the game's own 256 px pictures (which also proves the model:
// a sample that does not match leaves the game's texture in place), and draws the dome with its own texture per layer
// holding the same blend of the high-resolution pictures: out = (A*(255-w) + B*w) / 255, made on a worker thread only
// when the weight the game shows changes (at most once per completed game pass; the game re-latches only when its
// target moves by more than 0.03, so about 34 blends from day to dusk), uploaded on the game thread when ready. Until
// a blend is ready the previous one stays bound (the game's own texture lags by a pass in the same way).
// Design note: drawing picture B over A at alpha w through a free texture stage (one fixed texture each, no CPU blend)
// was tried first; in the renderer the second sky draw did not blend by that alpha (launch sky-smooth-9: at w = 0.11
// the sky was mostly the dusk picture), so the blend is made on the CPU.
//
// The folder holds <name>.bwsky files (tools/sky/sky_hires.py --bwsky): "BWSKY001", width, height, source width,
// source height, the source's 16-bit texels as in its .555, then width x height BGRA. Each file is matched to the
// game's loaded picture by those source texels, so no names, lands or alignments are written into the bridge.
// "BWSKY002" (30 Dec 2026, the public package) is the same without the source's texels: they are read from the player's
// own Data\WeatherSystem\<name>.555, so no original picture is handed out. A missing or odd .555: that picture stays the game's.
// Files are read on a worker thread when their layer is first drawn (all three times of that layer) and kept in memory
// (16 MB each at 2048 px); those unused for hires_idle frames are freed while more than hires_keep are held. Empty = off
// (old behaviour exactly).
//   hires_keep=N   pictures kept in memory (default 6: two alignment layers x three times)
//   hires_max=S    largest picture side accepted (default 2048). A 4096 x 4096 picture (64 MB) overflowed the Remix
//                  bridge's data queue at its upload and stopped the game (launch sky-smooth-3, 18 Dec 2026); 2048 x 2048
//                  (16 MB) is the size the interface remaster already uploads.
//   hires_fit=E    largest mean difference, in 5-bit levels, between the sampled texels and the predicted blend
//                  for the model to be trusted (default 0.75)
//   hires_alt=M@A-B[,...]  mode M (0 off / 1 on) for camera frames A..B (in-run comparisons)
namespace hires {
static wchar_t dir[MAX_PATH] = {};
static int keep = 6;
static int maxSide = 2048;
static volatile LONG refused = 0;
static float fitMax = .75f;
static LONG idleFrames = 600;
static int altMode[8] = {}; static long altFrom[8] = {}, altTo[8] = {}; static int altCount = 0;
static int On() {
    if (!dir[0]) return 0;
    if (altCount) {
        const LONG camera = ::bw_capture::CameraFrameNow();
        for (int k = 0; k < altCount; ++k) if (camera >= altFrom[k] && camera <= altTo[k]) return altMode[k];
    }
    return 1;
}
struct Source {
    std::wstring path;
    int w = 0, h = 0, sw = 0, sh = 0;
    __int64 pixelsAt = 0;                // where the high-resolution pixels start in the file
    std::vector<WORD> original;          // the source's .555 texels
    int gameIndex = -1;                  // which of the game's nine images it is
    volatile LONG state = 0;             // 0 not loaded, 1 loading, 2 in memory (pixels), -1 failed
    std::vector<DWORD> pixels;           // BGRA
    LONG lastUse = 0;
};
static std::vector<Source> sources;
static bool scanned = false, matched = false;
static int byGame[9] = {-1, -1, -1, -1, -1, -1, -1, -1, -1};
static std::vector<WORD> gameCopy[9];   // the game's nine 256 px pictures, copied once at the match
static SRWLOCK lock = SRWLOCK_INIT;
static volatile LONG uploads = 0, blends = 0, draws = 0, fallbacks = 0, misfits = 0, loadFails = 0, released = 0;
static double uploadMs = 0.0, loadMs = 0.0, checkMs = 0.0, blendMs = 0.0;
static float lastFit = -1.f, lastWeight = -1.f;
static int lastLayer = -1;
static std::wstring GameFile(const std::wstring& rel) {   // a path in the folder of the exe; empty if unknown
    wchar_t exe[MAX_PATH] = {};
    const DWORD got = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    wchar_t* slash = got && got < MAX_PATH ? wcsrchr(exe, L'\\') : nullptr;
    if (!slash) return std::wstring();
    slash[1] = 0;
    return exe + rel;
}
static bool PlayersPicture(const wchar_t* name, std::vector<WORD>& texels) {   // <name>.bwsky -> <name>.555: 16 header bytes, then the texels
    std::wstring stem = name;
    const size_t dot = stem.rfind(L'.');
    if (dot != std::wstring::npos) stem.resize(dot);
    const std::wstring path = GameFile(L"Data\\WeatherSystem\\" + stem + L".555");
    FILE* f = nullptr;
    if (path.empty() || _wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    const bool ok = fseek(f, 0, SEEK_END) == 0 && ftell(f) == long(16 + texels.size() * 2) && fseek(f, 16, SEEK_SET) == 0 &&
        fread(texels.data(), 2, texels.size(), f) == texels.size();
    fclose(f);
    return ok;
}
static void Scan() {
    scanned = true;
    WIN32_FIND_DATAW fd = {};
    const std::wstring base = std::wstring(dir) + L"\\";
    HANDLE f = FindFirstFileW((base + L"*.bwsky").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        Source s; s.path = base + fd.cFileName;
        FILE* file = nullptr;
        if (_wfopen_s(&file, s.path.c_str(), L"rb") != 0 || !file) continue;
        char magic[8] = {}; DWORD head[4] = {};
        if (fread(magic, 1, 8, file) == 8 && (!memcmp(magic, "BWSKY001", 8) || !memcmp(magic, "BWSKY002", 8)) && fread(head, 4, 4, file) == 4 &&
            head[0] >= 16 && head[1] >= 16 && head[0] <= 8192 && head[1] <= 8192 && head[2] && head[3] && head[2] <= 1024 && head[3] <= 1024) {
            s.w = int(head[0]); s.h = int(head[1]); s.sw = int(head[2]); s.sh = int(head[3]);
            if (s.w > maxSide || s.h > maxSide) { InterlockedIncrement(&refused); fclose(file); continue; }
            s.original.resize(size_t(s.sw) * s.sh);
            s.pixelsAt = 24;
            if (magic[7] == '1') s.pixelsAt += __int64(s.original.size()) * 2;
            if (magic[7] == '1' ? fread(s.original.data(), 2, s.original.size(), file) == s.original.size() : PlayersPicture(fd.cFileName, s.original))
                sources.push_back(std::move(s));
            else InterlockedIncrement(&loadFails);
        }
        fclose(file);
    } while (FindNextFileW(f, &fd));
    FindClose(f);
}
// The game's nine images (texel pointers); false while they are not loaded.
static bool GameImage(int index, const WORD*& texels) {
    DWORD record = 0, data = 0;
    if (!Read(reinterpret_cast<const void*>(uintptr_t(0x00fa26e8 + 4 * index)), &record, 4) || !record) return false;
    if (!Read(reinterpret_cast<const void*>(uintptr_t(record + 0xc)), &data, 4) || !data) return false;
    texels = reinterpret_cast<const WORD*>(uintptr_t(data));
    return true;
}
static bool Game565() { DWORD v = 0; Read(reinterpret_cast<const void*>(uintptr_t(0x00edd46c)), &v, 4); return v != 0; }
// 5-bit levels of a game texel (green to 5 bits in 565).
static void Levels(WORD p, bool r565, int out[3]) {
    if (r565) { out[0] = (p >> 11) & 31; out[1] = ((p >> 5) & 63) >> 1; out[2] = p & 31; }
    else { out[0] = (p >> 10) & 31; out[1] = (p >> 5) & 31; out[2] = p & 31; }
}
static void Match() {
    const bool r565 = Game565();
    for (int i = 0; i < 9; ++i) {
        const WORD* texels = nullptr;
        if (!GameImage(i, texels)) return;   // not loaded yet: try again at a later draw
        const size_t gameTexels = size_t(sources[0].sw) * sources[0].sh;
        if (gameCopy[i].size() != gameTexels) { gameCopy[i].assign(gameTexels, 0); if (!Read(texels, gameCopy[i].data(), gameTexels * 2)) { gameCopy[i].clear(); return; } }
        for (size_t k = 0; k < sources.size(); ++k) {
            Source& s = sources[k];
            if (s.gameIndex >= 0) continue;
            const size_t n = s.original.size();
            const std::vector<WORD>& copy = gameCopy[i];
            if (copy.size() != n) continue;
            size_t bad = 0;
            for (size_t t = 0; t < n; ++t) {
                int a[3], b[3]; Levels(copy[t], r565, a); Levels(s.original[t], false, b);
                if (a[0] != b[0] || a[2] != b[2] || std::abs(a[1] - b[1]) > 1) ++bad;
            }
            if (bad * 100 <= n) { s.gameIndex = i; byGame[i] = int(k); break; }
        }
    }
    matched = true;
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"sky-hires-match\",\"frame\":%ld,\"files\":%zu,\"by_game\":[%d,%d,%d,%d,%d,%d,%d,%d,%d],\"r565\":%d}\n",
            Frames, sources.size(), byGame[0], byGame[1], byGame[2], byGame[3], byGame[4], byGame[5], byGame[6], byGame[7], byGame[8], r565 ? 1 : 0);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
static DWORD WINAPI LoadThread(void* parameter) {
    Source& s = sources[size_t(reinterpret_cast<uintptr_t>(parameter))];
    LARGE_INTEGER t0, t1, fq; QueryPerformanceCounter(&t0);
    FILE* file = nullptr;
    bool ok = false;
    std::vector<DWORD> pixels;
    try { pixels.resize(size_t(s.w) * s.h); } catch (...) { pixels.clear(); }
    if (!pixels.empty() && _wfopen_s(&file, s.path.c_str(), L"rb") == 0 && file) {
        if (_fseeki64(file, s.pixelsAt, SEEK_SET) == 0) ok = fread(pixels.data(), 4, pixels.size(), file) == pixels.size();
        fclose(file);
    }
    QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&fq);
    AcquireSRWLockExclusive(&lock);
    loadMs += double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(fq.QuadPart);
    if (ok) { s.pixels.swap(pixels); InterlockedExchange(&s.state, 2); }
    else { InterlockedExchange(&s.state, -1); InterlockedIncrement(&loadFails); }
    ReleaseSRWLockExclusive(&lock);
    return 0;
}
static void Request(int gameIndex) {
    if (gameIndex < 0 || gameIndex > 8 || byGame[gameIndex] < 0) return;
    Source& s = sources[size_t(byGame[gameIndex])];
    s.lastUse = Frames;
    if (InterlockedCompareExchange(&s.state, 1, 0) != 0) return;
    HANDLE t = CreateThread(nullptr, 0, LoadThread, reinterpret_cast<void*>(uintptr_t(byGame[gameIndex])), 0, nullptr);
    if (t) CloseHandle(t); else InterlockedExchange(&s.state, 0);
}
// Free the least recently used pictures beyond hires_keep (not while a blend may read them).
static volatile LONG jobsRunning = 0;
static void Release() {
    if (jobsRunning) return;
    int held = 0;
    for (const Source& s : sources) if (s.state == 2) ++held;
    while (held > keep) {
        Source* oldest = nullptr;
        for (Source& s : sources) if (s.state == 2 && Frames - s.lastUse > idleFrames && (!oldest || s.lastUse < oldest->lastUse)) oldest = &s;
        if (!oldest) break;
        std::vector<DWORD>().swap(oldest->pixels);
        InterlockedExchange(&oldest->state, 0); InterlockedIncrement(&released);
        --held;
    }
}
// One output texture per game layer: the blend it holds, and the blend being made.
struct Output {
    IDirectDrawSurface7* surface = nullptr;
    int a = -1, b = -1, w = -1;                // what the surface holds (source indices, weight)
    int ja = -1, jb = -1, jw = -1;             // the job
    volatile LONG job = 0;                     // 0 idle, 1 running, 2 done (buffer holds ja/jb/jw)
    std::vector<DWORD> buffer;
    int width = 0, height = 0;
    double jobMs = 0.0;                        // the worker's time for the job in the buffer
};
static Output outputs[3];
static DWORD WINAPI BlendThread(void* parameter) {
    Output& o = *static_cast<Output*>(parameter);
    LARGE_INTEGER t0, t1, fq; QueryPerformanceCounter(&t0);
    const Source& sa = sources[size_t(o.ja)];
    const Source& sb = sources[size_t(o.jb)];
    const size_t n = size_t(o.width) * o.height;
    bool ok = false;
    try { o.buffer.resize(n); ok = true; } catch (...) { ok = false; }
    if (ok) {
        const DWORD wb = DWORD(o.jw), wa = 255u - wb;
        const DWORD* pa = sa.pixels.data(); const DWORD* pb = sb.pixels.data(); DWORD* out = o.buffer.data();
        if (wb == 0) memcpy(out, pa, n * 4);
        else if (wa == 0) memcpy(out, pb, n * 4);
        else for (size_t i = 0; i < n; ++i) {
            const DWORD x = pa[i], y = pb[i];
            // red and blue together, then green (8 bits each, rounded division by 255 via (v + 128) * 257 >> 16)
            DWORD rb = (x & 0x00ff00ffu) * wa + (y & 0x00ff00ffu) * wb + 0x00800080u;
            rb = ((rb + ((rb >> 8) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu;
            DWORD g = ((x >> 8) & 0xffu) * wa + ((y >> 8) & 0xffu) * wb + 0x80u;
            g = ((g + (g >> 8)) >> 8) & 0xffu;
            out[i] = 0xff000000u | rb | (g << 8);
        }
    }
    QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&fq);
    AcquireSRWLockExclusive(&lock);
    o.jobMs = double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(fq.QuadPart);
    blendMs += o.jobMs;
    ReleaseSRWLockExclusive(&lock);
    InterlockedIncrement(&blends);
    InterlockedExchange(&o.job, ok ? 2 : 0);
    InterlockedDecrement(&jobsRunning);
    return 0;
}
// Upload a finished blend into the layer's texture (created at the first one).
static void Upload(IDirect3DDevice7* device, Output& o) {
    LARGE_INTEGER t0, t1, fq; QueryPerformanceCounter(&t0);
    if (!o.surface) {
        IDirect3D7* d3d = nullptr; IDirectDraw7* dd = nullptr;
        if (SUCCEEDED(device->GetDirect3D(&d3d)) && d3d) {
            if (SUCCEEDED(d3d->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&dd))) && dd) {
                DDSURFACEDESC2 cd = {}; cd.dwSize = sizeof(cd);
                cd.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
                cd.dwWidth = DWORD(o.width); cd.dwHeight = DWORD(o.height);
                cd.ddsCaps.dwCaps = DDSCAPS_TEXTURE; cd.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
                cd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT); cd.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
                cd.ddpfPixelFormat.dwRGBBitCount = 32; cd.ddpfPixelFormat.dwRBitMask = 0x00ff0000; cd.ddpfPixelFormat.dwGBitMask = 0x0000ff00;
                cd.ddpfPixelFormat.dwBBitMask = 0x000000ff; cd.ddpfPixelFormat.dwRGBAlphaBitMask = 0xff000000;
                if (FAILED(dd->CreateSurface(&cd, &o.surface, nullptr))) o.surface = nullptr;
                dd->Release();
            }
            d3d->Release();
        }
    }
    bool ok = false;
    if (o.surface) {
        DDSURFACEDESC2 ld = {}; ld.dwSize = sizeof(ld);
        if (SUCCEEDED(o.surface->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr)) && ld.lpSurface) {
            for (int y = 0; y < o.height; ++y) memcpy(static_cast<unsigned char*>(ld.lpSurface) + size_t(y) * ld.lPitch, &o.buffer[size_t(y) * o.width], size_t(o.width) * 4);
            o.surface->Unlock(nullptr);
            o.a = o.ja; o.b = o.jb; o.w = o.jw; ok = true;
        }
    }
    if (ok) InterlockedIncrement(&uploads); else InterlockedIncrement(&loadFails);
    InterlockedExchange(&o.job, 0);
    QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&fq);
    const double ms = double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(fq.QuadPart);
    uploadMs += ms;
    if (LogFile) {   // one line per blend shown: which pictures, weight, worker ms, upload ms (game thread)
        MEMORYSTATUSEX m = {}; m.dwLength = sizeof(m); GlobalMemoryStatusEx(&m);
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"sky-hires-upload\",\"frame\":%ld,\"camera\":%ld,\"layer\":%d,\"a\":%d,\"b\":%d,\"w\":%d,\"ok\":%d,\"blend_ms\":%.2f,\"upload_ms\":%.2f,\"va_mb\":%.0f}\n",
            Frames, ::bw_capture::CameraFrameNow(), int(&o - outputs), o.ja, o.jb, o.jw, ok ? 1 : 0, o.jobMs, ms, double(m.ullTotalVirtual - m.ullAvailVirtual) / 1048576.0);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
// Which layer the bound dome texture is, from its texels against the predicted blend; -1 = the model does not hold.
struct SurfaceInfo { int layer = -1; float blend = -1.f; float fit = -1.f; };
static std::unordered_map<IDirectDrawSurface7*, SurfaceInfo> known;
// The blend the uploaded dome textures hold: [0xFA26C0] once its pass has completed (row cursor [0xFA26B8] at the
// end), else the blend of the previous pass (seen before the game latched a new one).
static float shown = -1.f, lastSeen = -1.f;
static float ShownBlend() {
    float c = 0.f; Read(reinterpret_cast<const void*>(uintptr_t(0x00fa26c0)), &c, 4);
    if (!std::isfinite(c)) return -1.f;
    c = (std::min)(2.f, (std::max)(0.f, c));
    LONG cursor = 0; Read(reinterpret_cast<const void*>(uintptr_t(0x00fa26b8)), &cursor, 4);
    DWORD half = 0; Read(reinterpret_cast<const void*>(uintptr_t(0x00edd470)), &half, 4);
    const LONG limit = half ? 128 : 256;
    if (cursor >= limit || shown < 0.f) shown = c;
    else if (lastSeen >= 0.f && c != lastSeen) shown = lastSeen;   // a pass with lastSeen completed and a new one began
    lastSeen = c;
    return shown;
}
static int Layer(IDirectDrawSurface7* texture, float blend, int& timeA, int& weight) {
    const int k = blend <= 1.f ? 0 : 1;
    weight = int((blend - float(k)) * 255.f + .5f);
    weight = (std::max)(0, (std::min)(255, weight));
    timeA = k;
    SurfaceInfo& info = known[texture];
    // Re-check when the blend the texture holds changed (its content can only change then).
    if (info.blend == blend) return info.layer;
    LARGE_INTEGER t0, t1, fq; QueryPerformanceCounter(&t0);
    DDSURFACEDESC2 sd = {}; sd.dwSize = sizeof(sd);
    int found = -1; float best = 1e9f;
    if (SUCCEEDED(texture->GetSurfaceDesc(&sd)) && sd.ddpfPixelFormat.dwRGBBitCount == 16 && int(sd.dwWidth) == sources[0].sw && int(sd.dwHeight) == sources[0].sh) {
        const int w = int(sd.dwWidth), h = int(sd.dwHeight);
        const int rows = h;
        int shift[3], bits[3];
        for (int c = 0; c < 3; ++c) MaskShift(c == 0 ? sd.ddpfPixelFormat.dwRBitMask : c == 1 ? sd.ddpfPixelFormat.dwGBitMask : sd.ddpfPixelFormat.dwBBitMask, shift[c], bits[c]);
        const bool r565 = Game565();
        if (rows >= 8) {
            DDSURFACEDESC2 ld = {}; ld.dwSize = sizeof(ld);
            std::vector<WORD> sample; std::vector<int> where;
            if (SUCCEEDED(texture->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr)) && ld.lpSurface) {
                for (int y = rows / 64; y < rows; y += (std::max)(1, rows / 32))
                    for (int x = 3; x < w; x += (std::max)(1, w / 32)) {
                        sample.push_back(*reinterpret_cast<const WORD*>(static_cast<const unsigned char*>(ld.lpSurface) + size_t(y) * ld.lPitch + size_t(x) * 2));
                        where.push_back(y * w + x);
                    }
                texture->Unlock(nullptr);
            }
            for (int layer = 0; layer < 3 && !sample.empty(); ++layer) {
                const std::vector<WORD>& a = gameCopy[layer + 3 * k];
                const std::vector<WORD>& b = gameCopy[layer + 3 * (k + 1)];
                if (a.size() < size_t(w) * h || b.size() < size_t(w) * h) break;
                double sum = 0.0;
                for (size_t i = 0; i < sample.size(); ++i) {
                    int la[3], lb[3]; Levels(a[size_t(where[i])], r565, la); Levels(b[size_t(where[i])], r565, lb);
                    for (int c = 0; c < 3; ++c) {
                        const float predicted = float(((la[c] * (255 - weight)) >> 8) + ((lb[c] * weight) >> 8));
                        float got = bits[c] ? float((sample[i] >> shift[c]) & ((1u << bits[c]) - 1u)) : 0.f;
                        if (bits[c] == 6) got *= .5f;
                        sum += std::abs(got - predicted);
                    }
                }
                const float fit = float(sum / (3.0 * double(sample.size())));
                if (fit < best) { best = fit; found = layer; }
            }
        }
    }
    QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&fq);
    checkMs += double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(fq.QuadPart);
    info.blend = blend; info.fit = best;
    info.layer = best <= fitMax ? found : -1;
    lastFit = best;
    if (info.layer < 0 && found >= 0) InterlockedIncrement(&misfits);
    return info.layer;
}
// The texture for this dome draw, or nullptr (the game's own stays).
static IDirectDrawSurface7* Pick(IDirect3DDevice7* device, IDirectDrawSurface7* texture) {
    if (!scanned) Scan();
    if (sources.empty()) return nullptr;
    if (!matched) Match();
    if (!matched) return nullptr;
    static LONG frame = -1; static float blend = -1.f; static bool uploaded = false;
    if (frame != Frames) { frame = Frames; blend = ShownBlend(); uploaded = false; Release(); }   // once a frame (the dome may be drawn twice)
    if (blend < 0.f) return nullptr;
    int timeA = 0, weight = 0;
    const int layer = Layer(texture, blend, timeA, weight);
    if (layer < 0) return nullptr;
    lastLayer = layer; lastWeight = float(weight) / 255.f;
    for (int t = 0; t < 3; ++t) Request(layer + 3 * t);   // the layer's three pictures (the next time of day is ready before it is needed)
    int ia = byGame[layer + 3 * timeA], ib = byGame[layer + 3 * (timeA + 1)];
    if (ia < 0 || ib < 0) return nullptr;
    if (weight == 0) ib = ia; else if (weight == 255) { ia = ib; weight = 0; }
    Output& o = outputs[layer];
    // a finished blend: upload it (one upload a frame)
    if (o.job == 2 && !uploaded) { uploaded = true; Upload(device, o); }
    // the wanted blend differs from what the texture holds and nothing is being made: start it
    if ((o.a != ia || o.b != ib || o.w != weight) && o.job == 0 && sources[size_t(ia)].state == 2 && sources[size_t(ib)].state == 2 &&
        sources[size_t(ia)].w == sources[size_t(ib)].w && sources[size_t(ia)].h == sources[size_t(ib)].h) {
        o.ja = ia; o.jb = ib; o.jw = weight; o.width = sources[size_t(ia)].w; o.height = sources[size_t(ia)].h;
        InterlockedExchange(&o.job, 1); InterlockedIncrement(&jobsRunning);
        HANDLE t = CreateThread(nullptr, 0, BlendThread, &o, 0, nullptr);
        if (t) CloseHandle(t); else { InterlockedExchange(&o.job, 0); InterlockedDecrement(&jobsRunning); }
    }
    sources[size_t(ia)].lastUse = sources[size_t(ib)].lastUse = Frames;
    return o.w >= 0 ? o.surface : nullptr;   // the last blend made (slightly behind while the next one is made)
}
// The dome's draws (18 Dec 2026, launch sky-diag-2): SkyDome's object draw reaches the device through the game's
// vertex-buffer path, DrawIndexedPrimitiveVB from 0x8847D3 with SkyDome's return (0x86B77A / 0x86B7C1) 0xA0 bytes up
// the stack, not the transformed-vertex path that Classify watches (so [sky] deband and the Dome classification do not
// reach today's dome).
static bool IsVbDome(void* caller, const void* slot) {
    if (caller != reinterpret_cast<void*>(0x008847d3) || !slot) return false;
    const size_t n = StackAvailableDwords(slot, 64);
    const DWORD* s = static_cast<const DWORD*>(slot);
    for (size_t i = 1; i < n; ++i) if (s[i] == 0x0086b77au || s[i] == 0x0086b7c1u) return true;
    return false;
}
// Binds the layer's high-resolution texture for the game's own draw and restores the game's texture afterwards.
struct VbDome {
    IDirect3DDevice7* device = nullptr; IDirectDrawSurface7* previous = nullptr;
    VbDome(IDirect3DDevice7* d, void* caller, const void* slot) {
        if (!On() || !IsVbDome(caller, slot)) return;
        IDirectDrawSurface7* texture = nullptr;
        if (FAILED(d->GetTexture(0, &texture)) || !texture) return;
        IDirectDrawSurface7* mine = Pick(d, texture);
        if (!mine || FAILED(d->SetTexture(0, mine))) { InterlockedIncrement(&fallbacks); texture->Release(); return; }
        InterlockedIncrement(&draws);
        device = d; previous = texture;
    }
    ~VbDome() { if (device) { device->SetTexture(0, previous); previous->Release(); } }
};
static void Configure(const wchar_t* configuration) {
    wchar_t text[MAX_PATH] = {};
    GetPrivateProfileStringW(L"sky", L"hires_dir", L"", text, MAX_PATH, configuration);
    wcsncpy_s(dir, text, _TRUNCATE);
    for (size_t n = wcslen(dir); n && (dir[n - 1] == L'\\' || dir[n - 1] == L'/'); --n) dir[n - 1] = 0;
    // A folder without a drive or share is taken from the game's folder (the folder of the exe), so an installed game needs no fixed path.
    if (dir[0] && dir[1] != L':' && !(dir[0] == L'\\' && dir[1] == L'\\')) {
        wchar_t exe[MAX_PATH] = {};
        const DWORD got = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        wchar_t* slash = got && got < MAX_PATH ? wcsrchr(exe, L'\\') : nullptr;
        if (slash) { slash[1] = 0; const std::wstring full = std::wstring(exe) + (dir[0] == L'\\' || dir[0] == L'/' ? dir + 1 : dir); if (full.size() < MAX_PATH) wcsncpy_s(dir, full.c_str(), _TRUNCATE); }
    }
    keep = (std::max)(2, (std::min)(9, int(GetPrivateProfileIntW(L"sky", L"hires_keep", 6, configuration))));
    maxSide = (std::max)(16, (std::min)(8192, int(GetPrivateProfileIntW(L"sky", L"hires_max", 2048, configuration))));
    idleFrames = LONG((std::max)(0, int(GetPrivateProfileIntW(L"sky", L"hires_idle", 600, configuration))));
    GetPrivateProfileStringW(L"sky", L"hires_fit", L"", text, 32, configuration);
    if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v) && v > 0.f && v < 31.f) fitMax = v; }
    GetPrivateProfileStringW(L"sky", L"hires_alt", L"", text, MAX_PATH, configuration);
    altCount = 0;
    for (wchar_t* q = text; *q && altCount < 8;) {
        wchar_t* end = nullptr; const long m = wcstol(q, &end, 10);
        if (end == q || *end != L'@') break;
        const long a = wcstol(end + 1, &end, 10);
        if (*end != L'-') break;
        const long b = wcstol(end + 1, &end, 10);
        altMode[altCount] = m == 1 ? 1 : 0; altFrom[altCount] = a; altTo[altCount++] = b;
        q = end; while (*q == L',' || *q == L' ') ++q;
    }
}
static void Log(FILE* f) {
    if (!dir[0]) return;
    int resident = 0; for (const Source& s : sources) if (s.state == 2) ++resident;
    MEMORYSTATUSEX ms = {}; ms.dwLength = sizeof(ms); GlobalMemoryStatusEx(&ms);
    const double usedVa = double(ms.ullTotalVirtual - ms.ullAvailVirtual) / 1048576.0;
    static double peakVa = 0.0; peakVa = (std::max)(peakVa, usedVa);
    // [sky] hires_dir: [mode, files, pictures in memory, uploads, blends made, draws with the high-resolution texture, draws left
    //   to the game's texture, misfits, failures, pictures freed, last fit (levels), last layer, last weight, upload ms (game
    //   thread), file read ms (worker), check ms (game thread), blend ms (worker), address space used MB, files refused, peak address space at the log lines MB]
    fprintf(f, ",\"hires\":[%d,%zu,%d,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%.3f,%d,%.3f,%.1f,%.1f,%.2f,%.1f,%.0f,%ld,%.0f]", On(), sources.size(), resident, uploads,
        blends, draws, fallbacks, misfits, loadFails, released, lastFit, lastLayer, lastWeight, uploadMs, loadMs, checkMs, blendMs, usedVa, refused, peakVa);
}
} // namespace hires
