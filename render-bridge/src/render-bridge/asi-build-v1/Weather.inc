// Weather tools and natural rain (28 Nov 2026, engine "weather phase 0/1a"; docs/WEATHER_SYSTEM_AND_PLAN_20261127.md).
// Included by RenderBridge.cpp after blend_display. All of it is off by default.
//
// [weather] storm_at=X,Z,R,rain|snow,D[@F][~L][;X,Z,R,rain|snow,D[@F][~L]...] (diagnostic; ~L: this storm's life, s): at camera frame F (default 300) the
// bridge makes a storm by calling the game's own storm creator 0x83F6F0 (cdecl, one argument: a 0x50-byte parameter
// block; returns the new LH3DStorm, which links itself into the storm list [0xEEA37C]), as the climate's storm birth
// 0x772E00 (call at 0x77316F) and the storm miracle (0x6D5657) do. One call per entry, on the game thread (BeginScene),
// only once a land is loaded (the weather map [0xEDC350] and the game object [0xD0195C] exist); the creator's first
// 13 bytes are checked first (another game version is refused and logged). Logged before and after the call.
// Block (defaults as 0x83F3F0 sets them): +0 x,y,z (y = cloud layer, 300 as the climate's), +0xC inner radius R,
// +0x10 outer radius 1.1 R, +0x14 fade time 10, +0x18 lifetime (storm_life, default 1000), +0x1C strength 1, +0x20 cloud
// count (storm_clouds, 8), +0x24 darkness D, +0x28 cloud height 160, +0x2C 1, +0x30/+0x34 lightning flash + thunder
// interval range (storm_lightning=lo,hi; 0 = none), +0x38/+0x3C lightning strike interval range (storm_strikes=lo,hi;
// 0 = none; strikes are the spell system's bolt and can set fires), +0x40 1.2, bytes +0x48 temperature (10 rain,
// -10 snow), +0x49 rain (100 or 0), +0x4A snow (0 or 100), +0x4B 100, +0x4C 10, +0x4D 0 (wind x/z bytes).
// [weather] rain_over=X,Z,R,RAIN,SNOW (diagnostic): the weather map's rain/snow bytes held at these values within R of
// X,Z every frame (the cell's stamp set current so the game does not rebuild it from the storms).
// [weather] log_every=N (diagnostic): every N bridge frames a "weather" line: the storms (position, radius, age, life,
// strength, darkness, their six bytes), the weather map cell under the camera (temperature, rain, snow, b3, wind x/z,
// snow depth byte, stamp), the snow depth grid there, the rain top [0xC38E10], and the rain line draws since the last
// line (draws, lines, mean length and slant in pixels, mean vertex alpha and colour). Its "flash" is [0xEDC374], the game's
// full-screen grey quad level (alignment-driven, never lightning); a second "weather2" line has the lightning flash (game
// level, our add), the snowfall blobs and the storm-cloud matches.
//
// [weather] rain_lines=N (28 Nov 2026): the game's natural rain. 0x834370 draws it through the line routine 0x81B9C0
// (call 0x8345E0 -> return 0x8345E5; DrawIndexedPrimitive at 0x81BBA4, return 0x81BBAA) as a D3D line list (type 2,
// FVF 0x1C4, screen vertices): 128 streaks per terrain block within 560 units. Remix ignores line topology, so our
// picture had no rain at all. Each line is walked texel by texel along its texture coordinates (the rain's texture is a
// one-texel row of dashes) and each visible texel becomes a thin screen-aligned quad (rain_width game pixels across,
// default 2: one render pixel at 4K with DLSS performance), its colour and alpha the game's stage 0 result there (x
// rain_alpha), drawn untextured as triangles:
//   1 = the faint-streak route (drawn SRCALPHA/ONE: the renderer adds it in display space, rtx.bwAdditiveDisplay);
//   2 = the display-space blend (as [effects] blend_display: a colour pass, factor 0xFFFEFDF3, and a white coverage pass,
//       0xFFFEFDF2; rtx.bwBlendDisplay composites picture x (1 - coverage) + colour, the 2001 blend).
// The game's own line draw is then dropped. Not in 2001 raster frames (tour key 'colour game': the lines go to Remix as
// drawn). 0 = old (the lines reach Remix and are ignored). rain_alt=A-B,... (diagnostic): camera frames where it is 0.
// [weather] rain_rich (RainRich.inc, defined after fire_lights and burst_pool): the denser, longer, lit rain.
namespace rain_rich { static int mode = 0; static bool Active(); static void Draw(IDirect3DDevice7* d); static void Configure(const wchar_t* configuration); static void LogLine(LONG frame); }
// Miracle glows for the rain's light (burst_pool::Lights fills it each frame: centre, radius, display colour 0..1).
namespace rain_glows { struct Glow { float p[3], r, c[3]; }; static std::vector<Glow> now; }
namespace weather_tools {
static bool Readable(DWORD address, void* out, size_t bytes) {
    SIZE_T done = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(address)), out, bytes, &done) && done == bytes;
}
static DWORD Dword(DWORD address) { DWORD v = 0; Readable(address, &v, 4); return v; }
struct StormRequest { float x = 0, z = 0, radius = 0, darkness = 0, life = 0; bool snow = false; LONG frame = 300; bool done = false; };   // life 0 = storm_life
static StormRequest requests[8];
static int requestCount = 0;
static float stormLife = 1000.f, lightning[2] = {}, strikes[2] = {};
static int stormClouds = 8;
static bool rainOverOn = false; static float rainOver[5] = {};
static LONG logEvery = 0;
static float flashMax = 0.f;   // largest lightning flash level [0xEDC374] seen since the last weather line
static LONG flashFrames = 0;    // frames with a flash since the last weather line

// The storm creator as this game version has it: PUSH -1; PUSH 0x8A81BB; MOV EAX,FS:[0]; (0x83F6F0..0x83F6FC)
static constexpr char creatorPrologueDigest[] = "3d45db973aa4c20528c6a713e5fee128a694d91834976f134bfc108721b09d2a";
typedef void*(__cdecl* StormCreate)(void* block);
static bool CreatorOk() {
    static int state = 0;   // 0 unknown, 1 ok, 2 refused
    if (state) return state == 1;
    unsigned char now[13] = {};
    state = Readable(0x0083f6f0, now, 13) && bw_signature::Matches(now, 13, creatorPrologueDigest) ? 1 : 2;
    if (state == 2 && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"weather-storm\",\"error\":\"unexpected code at 0x83F6F0 (%02x %02x %02x %02x %02x %02x %02x), storm_at refused\"}\n", now[0], now[1], now[2], now[3], now[4], now[5], now[6]);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    return state == 1;
}
// Kept apart from C++ objects (SEH): a fault inside the game's creator is logged instead of ending the process.
static void* CallCreator(void* block, DWORD* code) {
    __try { return reinterpret_cast<StormCreate>(uintptr_t(0x0083f6f0))(block); }
    __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
static void MakeStorm(StormRequest& r) {
    r.done = true;
    if (!CreatorOk()) return;
    alignas(4) unsigned char block[0x50] = {};
    auto put = [&](int off, float v) { memcpy(block + off, &v, 4); };
    put(0x00, r.x); put(0x04, 300.f); put(0x08, r.z);
    put(0x0C, r.radius); put(0x10, r.radius * 1.1f);
    put(0x14, 10.f); put(0x18, r.life > 0.f ? r.life : stormLife); put(0x1C, 1.f);
    const int clouds = stormClouds; memcpy(block + 0x20, &clouds, 4);
    put(0x24, r.darkness); put(0x28, 160.f); put(0x2C, 1.f);
    put(0x30, lightning[0]); put(0x34, lightning[1]); put(0x38, strikes[0]); put(0x3C, strikes[1]);
    put(0x40, 1.2f);
    block[0x48] = static_cast<unsigned char>(static_cast<signed char>(r.snow ? -10 : 10));
    block[0x49] = r.snow ? 0 : 100; block[0x4A] = r.snow ? 100 : 0; block[0x4B] = 100; block[0x4C] = 10; block[0x4D] = 0;
    const LONG camera = bw_capture::CameraFrameNow();
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"weather-storm\",\"stage\":\"before-call\",\"frame\":%ld,\"camera_frame\":%ld,\"at\":[%.1f,%.1f],\"radius\":%.1f,\"kind\":\"%s\",\"darkness\":%.2f,\"life\":%.1f,\"lightning\":[%.2f,%.2f],\"strikes\":[%.2f,%.2f],\"list\":\"%08lx\"}\n",
            Frames, camera, r.x, r.z, r.radius, r.snow ? "snow" : "rain", r.darkness, r.life > 0.f ? r.life : stormLife, lightning[0], lightning[1], strikes[0], strikes[1], Dword(0x00eea37c));
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    DWORD code = 0;
    void* storm = CallCreator(block, &code);
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"weather-storm\",\"stage\":\"after-call\",\"frame\":%ld,\"camera_frame\":%ld,\"storm\":\"%p\",\"exception\":\"%08lx\",\"list\":\"%08lx\"}\n",
            Frames, camera, storm, code, Dword(0x00eea37c));
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
static bool LandLoaded() { return Dword(0x00edc350) != 0 && Dword(0x00d0195c) != 0; }
static void CameraPosition(float out[3]) {
    out[0] = out[1] = out[2] = NAN;
    const CpuCamera c = CpuCamera::Read();
    if (!c.valid) return;
    const float d[3] = {-c.t[0], -c.t[1], -c.t[2]};
    for (int j = 0; j < 3; ++j) out[j] = d[0] * c.inv[0 * 3 + j] + d[1] * c.inv[1 * 3 + j] + d[2] * c.inv[2 * 3 + j];
}
static void RainOver() {
    const DWORD map = Dword(0x00edc350);
    if (!map) return;
    unsigned char stamp = 0; Readable(0x00edc340, &stamp, 1);
    const int c0 = (std::max)(0, int((rainOver[0] - rainOver[2]) / 40.f)), c1 = (std::min)(127, int((rainOver[0] + rainOver[2]) / 40.f));
    const int r0 = (std::max)(0, int((rainOver[1] - rainOver[2]) / 40.f)), r1 = (std::min)(127, int((rainOver[1] + rainOver[2]) / 40.f));
    SIZE_T done = 0;
    for (int r = r0; r <= r1; ++r) for (int c = c0; c <= c1; ++c) {
        const float dx = float(c) * 40.f + 20.f - rainOver[0], dz = float(r) * 40.f + 20.f - rainOver[1];
        if (dx * dx + dz * dz > rainOver[2] * rainOver[2]) continue;
        unsigned char cell[8] = {};
        const DWORD at = map + DWORD(r * 128 + c) * 8;
        if (!Readable(at, cell, 8)) continue;
        cell[1] = static_cast<unsigned char>(int(rainOver[3])); cell[2] = static_cast<unsigned char>(int(rainOver[4])); cell[7] = stamp;
        WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(at)), cell, 8, &done);
    }
}
} // namespace weather_tools

namespace rain_lines {
static int mode = 0;
static float width = 2.f, alphaScale = 1.f;
// rain_var=A / rain_var_alt=A-B,... (diagnostic, 28 Nov 2026 "storm dark"): rain_alpha A in these camera frames.
static float varAlpha = -1.f; static LONG varFrom[32] = {}, varTo[32] = {}; static int varCount = 0;
static float AlphaNow() {
    if (varCount && varAlpha >= 0.f) { const LONG f = bw_capture::CameraFrameNow(); for (int k = 0; k < varCount; ++k) if (f >= varFrom[k] && f <= varTo[k]) return varAlpha; }
    return alphaScale;
}
static int runMax = 8;   // rain_run: texel steps merged into one quad at most (1 = one quad per texel)
static LONG altFrom[32] = {}, altTo[32] = {}; static int altCount = 0;
// Since the last weather line: draws, lines, summed length / |slant| (pixels), alpha (0..1) and colour (0..255).
static LONG draws = 0, lines = 0, quads = 0; static double sumLen = 0, sumSlant = 0, sumAlpha = 0, sumColour[3] = {};
static LONG stackOffset = -1;
static bool AltNow() {
    if (!altCount) return false;
    const LONG f = bw_capture::CameraFrameNow();
    for (int k = 0; k < altCount; ++k) if (f >= altFrom[k] && f <= altTo[k]) return true;
    return false;
}
// The rain's line draw: the return into 0x834370 (0x8345E5) is on the stack above the hook's return slot.
static bool Recognise(const void* returnSlot) {
    if (!returnSlot) return false;
    const DWORD* slot = static_cast<const DWORD*>(returnSlot);
    if (stackOffset >= 0) { DWORD v = 0; return SafeCopy(&v, slot + stackOffset, 4) && v == 0x008345e5u; }
    DWORD window[96] = {};
    if (!SafeCopy(window, slot, sizeof(window))) return false;
    for (LONG k = 1; k < 96; ++k) if (window[k] == 0x008345e5u) {
        stackOffset = k;
        if (LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"rain-lines\",\"stack_offset\":%ld,\"frame\":%ld}\n", k * 4, Frames); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock); }
        return true;
    }
    return false;
}
static void Note(DWORD fvf, const void* vertices, DWORD count, const WORD* indices, DWORD indexCount) {
    const DWORD stride = TlStride(fvf);
    if (!stride || !vertices || !indices) return;
    ++draws;
    for (DWORD k = 0; k + 1 < indexCount; k += 2) {
        const WORD a = indices[k], b = indices[k + 1];
        if (a >= count || b >= count) continue;
        float pa[4], pb[4]; DWORD ca = 0;
        if (!SafeCopy(pa, static_cast<const unsigned char*>(vertices) + size_t(a) * stride, 16) || !SafeCopy(pb, static_cast<const unsigned char*>(vertices) + size_t(b) * stride, 16) ||
            !SafeCopy(&ca, static_cast<const unsigned char*>(vertices) + size_t(a) * stride + 16, 4)) continue;
        const float dx = pb[0] - pa[0], dy = pb[1] - pa[1];
        ++lines; sumLen += std::sqrt(dx * dx + dy * dy); sumSlant += std::abs(dy) > 1e-3f ? std::abs(dx / dy) : 0.0;
        sumAlpha += double(ca >> 24) / 255.0; sumColour[0] += double((ca >> 16) & 255); sumColour[1] += double((ca >> 8) & 255); sumColour[2] += double(ca & 255);
    }
}
static bool Active() { return mode != 0 && !BWTourGameColour && !AltNow(); }
// The game's texture read once per surface (the rain uses a one-texel-high row of dashes in a shared 256 x 256 texture,
// with opaque dark rows next to it: Remix's filtered, footprint-sized sampling of a one-pixel quad mixed those in, so the
// first try drew dark, broken, faint lines). The bridge samples it as the D3D raster did (nearest texel along the line).
struct Texels { DWORD w = 0, h = 0; std::vector<unsigned char> rgba; };
static const Texels* ReadTexture(IDirectDrawSurface7* t) {
    static std::unordered_map<IDirectDrawSurface7*, Texels> cache;
    auto it = cache.find(t);
    if (it != cache.end()) return it->second.w ? &it->second : nullptr;
    Texels& x = cache[t];
    DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
    if (FAILED(t->Lock(nullptr, &desc, DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, nullptr))) return nullptr;
    const DDPIXELFORMAT& f = desc.ddpfPixelFormat;
    const DWORD bits = f.dwRGBBitCount, masks[4] = {f.dwRBitMask, f.dwGBitMask, f.dwBBitMask, f.dwRGBAlphaBitMask};
    if ((bits == 16 || bits == 32) && masks[0] && masks[1] && masks[2] && !(f.dwFlags & DDPF_FOURCC) && desc.dwWidth && desc.dwHeight && desc.lpSurface && desc.dwWidth <= 2048 && desc.dwHeight <= 2048) {
        auto channel = [](DWORD v, DWORD m) -> unsigned char { if (!m) return 255; DWORD sh = 0; while (!((m >> sh) & 1)) ++sh; return (unsigned char)((((v & m) >> sh) * 255 + (m >> sh) / 2) / (m >> sh)); };
        x.w = desc.dwWidth; x.h = desc.dwHeight; x.rgba.resize(size_t(x.w) * x.h * 4);
        for (DWORD y = 0; y < x.h; ++y) {
            const unsigned char* row = static_cast<const unsigned char*>(desc.lpSurface) + size_t(y) * desc.lPitch;
            for (DWORD c = 0; c < x.w; ++c) {
                DWORD v = 0; if (bits == 32) memcpy(&v, row + c * 4, 4); else memcpy(&v, row + c * 2, 2);
                unsigned char* o = &x.rgba[(size_t(y) * x.w + c) * 4];
                for (int k = 0; k < 4; ++k) o[k] = channel(v, masks[k]);
            }
        }
    }
    t->Unlock(nullptr);
    return x.w ? &x : nullptr;
}
// Texture stage 0 as D3D evaluates it (the rain draw has no second stage): arguments texture, diffuse, texture factor;
// operations select, modulate (x2, x4), add. Anything else: modulate texture x diffuse.
struct Stage { DWORD op[2], arg1[2], arg2[2], factor; };
static float StageArg(DWORD arg, int k, const float tex[4], const float dif[4], const float fac[4]) {
    switch (arg & D3DTA_SELECTMASK) { case D3DTA_TEXTURE: return tex[k]; case D3DTA_TFACTOR: return fac[k]; default: return dif[k]; }
}
static float StageOp(DWORD op, DWORD a1, DWORD a2, int k, const float tex[4], const float dif[4], const float fac[4]) {
    const float x = StageArg(a1, k, tex, dif, fac), y = StageArg(a2, k, tex, dif, fac);
    switch (op) {
    case D3DTOP_SELECTARG1: return x;
    case D3DTOP_SELECTARG2: return y;
    case D3DTOP_MODULATE2X: return (std::min)(1.f, 2.f * x * y);
    case D3DTOP_MODULATE4X: return (std::min)(1.f, 4.f * x * y);
    case D3DTOP_ADD: return (std::min)(1.f, x + y);
    case D3DTOP_MODULATE: return x * y;
    default: return tex[k] * dif[k];
    }
}
static std::vector<unsigned char> batch;   // this frame's rain quads, drawn together by Flush
static IDirect3DDevice7* batchDevice = nullptr;
static DWORD batchFvf = 0, batchFlags = 0, batchState[6] = {};
static void* batchCaller = nullptr;
static LONG flushes = 0;
static double cpuMs = 0;   // bridge CPU time in Draw + Flush since the last weather line (Flush includes the conversion and the Remix calls)
// 29 Nov 2026 ("rain and lightning"): split, to find the 1.5 ms rain cost: walkMs = Draw (the texel walk of each line), submitMs =
// the Remix calls in Flush (IndexedAtCaller); the rest of Flush (state, copies) is cpuMs - walkMs - submitMs.
static double walkMs = 0, submitMs = 0;
static double Now() { static LARGE_INTEGER f = {}; if (!f.QuadPart) QueryPerformanceFrequency(&f); LARGE_INTEGER t; QueryPerformanceCounter(&t); return double(t.QuadPart) * 1000.0 / double(f.QuadPart); }
struct CpuTimer { LARGE_INTEGER t0; double* also = nullptr; CpuTimer(double* a = nullptr) : also(a) { QueryPerformanceCounter(&t0); } ~CpuTimer() { LARGE_INTEGER t1, f; QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&f); const double ms = double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(f.QuadPart); cpuMs += ms; if (also) *also += ms; } };
static void Flush(IDirect3DDevice7* d);
// Each line is walked in texel steps of its texture coordinates; each step whose texel is not transparent becomes a quad
// rain_width pixels across, coloured and faded as the game's stage 0 makes that texel with the line's vertex colour
// (interpolated), and drawn untextured (diffuse only).
static HRESULT Draw(IDirect3DDevice7* d, DWORD fvf, const void* vertices, DWORD count, const WORD* indices, DWORD indexCount, DWORD flags, void* caller) {
    CpuTimer timer(&walkMs);
    const DWORD stride = TlStride(fvf);
    if (!stride || !vertices || !indices || indexCount < 2 || ((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT) == 0) return S_OK;
    const DWORD uvOffset = 16 + 4 + ((fvf & D3DFVF_SPECULAR) ? 4 : 0);
    IDirectDrawSurface7* texture = nullptr;
    d->GetTexture(0, &texture);
    const Texels* tx = texture ? ReadTexture(texture) : nullptr;
    Stage st = {};
    for (DWORD k = 0; k < 2; ++k) {
        d->GetTextureStageState(0, k ? D3DTSS_ALPHAOP : D3DTSS_COLOROP, &st.op[k]);
        d->GetTextureStageState(0, k ? D3DTSS_ALPHAARG1 : D3DTSS_COLORARG1, &st.arg1[k]);
        d->GetTextureStageState(0, k ? D3DTSS_ALPHAARG2 : D3DTSS_COLORARG2, &st.arg2[k]);
    }
    d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &st.factor);
    const float fac[4] = {float((st.factor >> 16) & 255) / 255.f, float((st.factor >> 8) & 255) / 255.f, float(st.factor & 255) / 255.f, float(st.factor >> 24) / 255.f};
    static std::vector<unsigned char> va, vb;
    std::vector<unsigned char>& quad = batch;
    if (!quad.empty() && (batchFvf != fvf || batchDevice != d)) Flush(batchDevice);
    va.resize(stride); vb.resize(stride);
    if (quad.capacity() < size_t(stride) * 65536) quad.reserve(size_t(stride) * 65536);
    const unsigned char* src = static_cast<const unsigned char*>(vertices);
    const float half = .5f * width, alphaNow = AlphaNow();
    static bool told = false;
    for (DWORD k = 0; k + 1 < indexCount; k += 2) {
        const WORD a = indices[k], b = indices[k + 1];
        if (a >= count || b >= count) continue;
        if (!SafeCopy(va.data(), src + size_t(a) * stride, stride) || !SafeCopy(vb.data(), src + size_t(b) * stride, stride)) continue;
        float pa[4], pb[4], ua[2], ub[2]; DWORD ca = 0, cb = 0;
        memcpy(pa, va.data(), 16); memcpy(pb, vb.data(), 16); memcpy(ua, va.data() + uvOffset, 8); memcpy(ub, vb.data() + uvOffset, 8);
        memcpy(&ca, va.data() + 16, 4); memcpy(&cb, vb.data() + 16, 4);
        const float dx = pb[0] - pa[0], dy = pb[1] - pa[1], len = std::sqrt(dx * dx + dy * dy);
        if (!(len > 1e-3f)) continue;
        const float nx = -dy / len * half, ny = dx / len * half;
        const float span = tx ? (std::max)(std::abs(ub[0] - ua[0]) * float(tx->w), std::abs(ub[1] - ua[1]) * float(tx->h)) : 1.f;
        const int steps = (std::max)(1, (std::min)({256, int(std::ceil(span)), int(std::ceil(len / 1.5f))}));
        if (!told && LogFile) {
            told = true;
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"rain-lines\",\"stage\":[%lu,%lu,%lu,%lu,%lu,%lu],\"factor\":\"%08lx\",\"texture\":[%lu,%lu],\"a\":[%.1f,%.1f,%.4f,%.4f,%.4f,%.4f,\"%08lx\"],\"b\":[%.1f,%.1f,%.4f,%.4f,%.4f,%.4f,\"%08lx\"],\"steps\":%d}\n",
                st.op[0], st.arg1[0], st.arg2[0], st.op[1], st.arg1[1], st.arg2[1], st.factor, tx ? tx->w : 0UL, tx ? tx->h : 0UL,
                pa[0], pa[1], pa[2], pa[3], ua[0], ua[1], ca, pb[0], pb[1], pb[2], pb[3], ub[0], ub[1], cb, steps);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
        const bool paired = std::abs(pa[2] + pa[3] - 1.f) < .002f;
        // Each texel step's colour (0 = transparent), then one quad per run of visible steps (at most rain_run long),
        // its colour going from the run's first texel to its last (the dashes fade linearly: 230, 170, 135, 71, 19).
        DWORD cols[256];
        for (int i = 0; i < steps; ++i) {
            const float tm = (float(i) + .5f) / float(steps);
            float dif[4], tex[4] = {1.f, 1.f, 1.f, 1.f};
            for (int c = 0; c < 4; ++c) {
                const int sh = c < 3 ? 16 - 8 * c : 24;
                dif[c] = (float((ca >> sh) & 255) * (1.f - tm) + float((cb >> sh) & 255) * tm) / 255.f;
            }
            if (tx) {
                const float u = ua[0] + (ub[0] - ua[0]) * tm, v = ua[1] + (ub[1] - ua[1]) * tm;
                const DWORD px = DWORD(int(std::floor((u - std::floor(u)) * float(tx->w)))) % tx->w, py = DWORD(int(std::floor((v - std::floor(v)) * float(tx->h)))) % tx->h;
                const unsigned char* o = &tx->rgba[(size_t(py) * tx->w + px) * 4];
                for (int c = 0; c < 4; ++c) tex[c] = float(o[c]) / 255.f;
            }
            float out[4];
            for (int c = 0; c < 3; ++c) out[c] = StageOp(st.op[0], st.arg1[0], st.arg2[0], c, tex, dif, fac);
            out[3] = StageOp(st.op[1], st.arg1[1], st.arg2[1], 3, tex, dif, fac) * alphaNow;
            DWORD col = 0;
            if (out[3] >= 1.f / 255.f)
                for (int c = 0; c < 4; ++c) { const DWORD v8 = DWORD((std::min)(255.f, (std::max)(0.f, out[c] * 255.f + .5f))); col |= v8 << (c < 3 ? 16 - 8 * c : 24); }
            cols[i] = col;
        }
        for (int i = 0; i < steps;) {
            if (!(cols[i] >> 24)) { ++i; continue; }
            int j = i;
            while (j + 1 < steps && (cols[j + 1] >> 24) && j + 1 - i < runMax) ++j;
            if (quad.size() / stride + 4 > 4 * 65532) break;
            const float t0 = float(i) / float(steps), t1 = float(j + 1) / float(steps);
            for (int v = 0; v < 4; ++v) {
                const float t = v < 2 ? t0 : t1, s = (v & 1) ? -1.f : 1.f;
                const size_t at = quad.size();
                quad.resize(at + stride);
                float p[4];
                p[0] = pa[0] + dx * t + s * nx; p[1] = pa[1] + dy * t + s * ny;
                p[3] = pa[3] + (pb[3] - pa[3]) * t;   // rhw is linear in screen space
                p[2] = paired ? 1.f - p[3] : pa[2] + (pb[2] - pa[2]) * t;
                memcpy(quad.data() + at, p, 16);
                memcpy(quad.data() + at + 16, v < 2 ? &cols[i] : &cols[j], 4);
            }
            i = j + 1;
        }
    }
    if (texture) texture->Release();
    if (quad.empty()) return S_OK;
    // Drawn as one batch (Flush) when the next other draw comes, at EndScene at the latest: about 7 rain draws a frame
    // became 14 Remix draws (~1.8 ms a frame in launch wl2); batched they are 2 (4 above 65532 vertices).
    if (!batchDevice) {
        batchDevice = d; batchFvf = fvf; batchFlags = flags; batchCaller = caller;
        d->GetRenderState(D3DRENDERSTATE_ZENABLE, &batchState[0]); d->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &batchState[1]);
        d->GetRenderState(D3DRENDERSTATE_ZFUNC, &batchState[2]); d->GetRenderState(D3DRENDERSTATE_CULLMODE, &batchState[3]);
        d->GetRenderState(D3DRENDERSTATE_SRCBLEND, &batchState[4]); d->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &batchState[5]);
    }
    return S_OK;
}
static bool Pending() { return batchDevice != nullptr; }
static void Discard() { batch.clear(); batchDevice = nullptr; }
static void Flush(IDirect3DDevice7* d) {
    CpuTimer timer;
    if (!batchDevice || d != batchDevice || batch.empty()) { Discard(); return; }
    const DWORD stride = TlStride(batchFvf), total = DWORD(batch.size() / stride);
    quads += LONG(total / 4); ++flushes;
    static std::vector<WORD> index;
    if (index.size() < 6 * 16383) { index.clear(); for (WORD q = 0; q < 16383; ++q) { const WORD b = WORD(4 * q); const WORD six[6] = {b, WORD(b + 1), WORD(b + 2), WORD(b + 2), WORD(b + 1), WORD(b + 3)}; index.insert(index.end(), six, six + 6); } }
    const D3DRENDERSTATETYPE keys[6] = {D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_ZWRITEENABLE, D3DRENDERSTATE_ZFUNC, D3DRENDERSTATE_CULLMODE, D3DRENDERSTATE_SRCBLEND, D3DRENDERSTATE_ALPHATESTENABLE};
    DWORD was[6] = {}, dst = 0, blend = 0, factor = 0, saved[4] = {};
    for (int k = 0; k < 6; ++k) { d->GetRenderState(keys[k], &was[k]); d->SetRenderState(keys[k], batchState[k]); }
    d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst); d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend); d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &factor);
    d->GetTextureStageState(0, D3DTSS_COLOROP, &saved[0]); d->GetTextureStageState(0, D3DTSS_COLORARG2, &saved[1]);
    d->GetTextureStageState(0, D3DTSS_ALPHAOP, &saved[2]); d->GetTextureStageState(0, D3DTSS_ALPHAARG2, &saved[3]);
    IDirectDrawSurface7* texture = nullptr; d->GetTexture(0, &texture);
    d->SetTexture(0, nullptr);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2); d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2); d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE);
    static std::vector<unsigned char> cover;
    if (mode == 2) {
        // The coverage pass: white x the same alpha, a hair nearer the camera (as blend_display).
        cover = batch;
        for (DWORD i = 0; i < total; ++i) {
            unsigned char* v = cover.data() + size_t(i) * stride;
            DWORD col = 0; memcpy(&col, v + 16, 4); col |= 0x00ffffffu; memcpy(v + 16, &col, 4);
            float xyzw[4]; memcpy(xyzw, v, 16);
            const bool pairedCover = std::abs(xyzw[2] + xyzw[3] - 1.f) < .002f;
            xyzw[3] *= 1.003f; if (pairedCover) xyzw[2] = 1.f - xyzw[3];
            memcpy(v, xyzw, 16);
        }
    }
    for (int pass = 0; pass < (mode == 2 ? 2 : 1); ++pass) {
        if (mode == 2) d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, pass ? 0xFFFEFDF2u : 0xFFFEFDF3u);
        unsigned char* base = pass ? cover.data() : batch.data();
        for (DWORD first = 0; first < total; first += 4 * 16383) {
            const DWORD n = (std::min)(total - first, DWORD(4 * 16383));
            objects_whole::route = 0;
            const double t0 = Now();
            IndexedAtCaller(d, D3DPT_TRIANGLELIST, batchFvf, base + size_t(first) * stride, n, index.data(), n / 4 * 6, batchFlags, batchCaller);
            submitMs += Now() - t0;
        }
    }
    d->SetTexture(0, texture); if (texture) texture->Release();
    d->SetTextureStageState(0, D3DTSS_COLOROP, saved[0]); d->SetTextureStageState(0, D3DTSS_COLORARG2, saved[1]);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, saved[2]); d->SetTextureStageState(0, D3DTSS_ALPHAARG2, saved[3]);
    d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, factor);
    d->SetRenderState(D3DRENDERSTATE_DESTBLEND, dst);
    d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, blend);
    for (int k = 0; k < 6; ++k) d->SetRenderState(keys[k], was[k]);
    Discard();
}
} // namespace rain_lines

// [weather] snow_flakes=2 (29 Nov 2026, engine "weather round 2"): why mode 1 made the flakes fainter, and the fix. A flake is
// a 30 x 30 texel star (u 0.129..0.246, v 0.004..0.121 of the shared 256 x 256 weather texture, set by 0x834900) on a quad a
// few pixels across. Remix samples it with a mip chosen from the ray footprint (as it did the rain's one-texel dashes): at
// that size the star is averaged with the transparent and dark texels round it, so the colour pass AND the coverage pass
// (which kept the texture's alpha) both came out a fraction of the game's, and the path-traced default lost most flakes to
// the stochastic blend and lit the rest grey-blue. Mode 2 samples the star in the bridge (once per texture and uv box: its
// mean alpha and alpha-weighted colour) and draws each flake untextured as a soft blob over the game's own quad (a centre
// vertex at the game's colour x the star's colour, alpha = vertex alpha x 3 x the star's mean alpha (a tent's mean is a
// third of its peak) x snow_alpha, the four corners at alpha 0; 4 triangles), batched into one colour pass and one coverage
// pass through the display-space blend (rtx.bwBlendDisplay). Flakes keep the game's positions, tumble and colour (the sky
// colour). Only draws from the object dispatcher (return 0x82F919) are checked; nothing is done without snow.
// [weather] snow_flakes=1 (28 Nov 2026): the game's snowfall. 0x834BF0 draws 256 small tumbling quads per quarter block
// (texture: the flake in the shared weather texture, SRCALPHA/INVSRCALPHA, no depth writes) through the triangle routine
// 0x81C090 (call 0x834DBE, return 0x834DC3), which submits them through the object dispatcher 0x82F810 (call 0x81C5B1,
// return 0x81C5B6; DrawIndexedPrimitive return 0x82F919). In Remix's stochastic blend the few-pixel flakes were mostly
// lost (launch wl1: a handful of grey-blue discs where 2001 shows a field of white flakes). They take the display-space
// blend as the rain does (a colour pass with the game's texture, factor 0xFFFEFDF3, and a white coverage pass,
// 0xFFFEFDF2; rtx.bwBlendDisplay), alpha x snow_alpha. Recognised by the return into 0x834BF0 (0x834DC3) on the stack (0x81C090 is shared by 18 callers: the influence ring too); its offset is
// learnt once (the search runs only while the weather map has snow under the camera). Not in 2001 raster frames.
// 0 = old. snow_alt=A-B,... (diagnostic): camera frames where it is 0.
// [weather] snow_day_gain=G[,D[,N]] (28 Nov 2026, engine "weather round 3"; N 28 Nov "storm dark"): the flake colour x G by day, x D at dusk, x N (default 1) at night
// (linear in the sky's day/dusk/night blend [0xFA26BC]), clamped to white. Why: a flake takes the game's sky colour, ~140 grey
// under a storm by day; in 2001 it reads white because the 2001 scene under the storm is dark (ground ~70-95 at the flake
// poses), while our ground there is ~130-160, so the same grey flake was level with or darker than the ground behind it
// (launches r5/r6: median flake contrast ~0 by day). The gain gives the flake about 2001's brightness relative to the ground;
// night keeps the game's dark flakes (2001's are invisible at night too). Default 1,1 = old. snow_passes now up to 4: each
// pair of passes raises the flake's peak cover in the display blend (1 - exp(-0.6 x passes x alpha); 2 passes: 70 %).
// snow_alpha_dn=Day,Dusk,Night: snow_alpha x these, by the same blend (default 1,1,1 = old); with snow_passes=4,
// Night 0.5 keeps the night flakes' cover exactly as snow_passes=2 gave it.
// snow_free_alt=A-B,... (diagnostic): camera frames where every recognised flake draw is dropped, in our frames and in the
// 2001 raster frames (the flake-free reference for counting). snow_var1=G,D,P,A / snow_var1_alt=..., snow_var2=... /
// snow_var2_alt=... (diagnostic): another look (day gain, dusk gain, passes, alpha) inside those frames.
namespace snow_flakes {
static int mode = 0;
static float alphaScale = 1.f;
static LONG altFrom[32] = {}, altTo[32] = {}; static int altCount = 0;
static LONG freeFrom[32] = {}, freeTo[32] = {}; static int freeCount = 0;
static float dayGain = 1.f, duskGain = 1.f, nightGain = 1.f;   // snow_day_gain=G,D[,N]
// [weather] snow_night_white=K (28 Nov 2026, engine "storm dark"; user: night flakes white): toward full night (sky blend 1..2)
// each flake's channels go toward their largest by K x the night weight, so the game's dark navy night flake turns a neutral
// grey-white (its level then set by the night value N of snow_day_gain). 0 = the game's colour (old).
static float nightWhite = 0.f;
static DWORD FlakeRgb(const double col[4], const float rgb[3], float gain, float white) {
    double v[3] = {col[2] * rgb[0] * gain, col[1] * rgb[1] * gain, col[0] * rgb[2] * gain};
    if (white > 0.f) { const double m = (std::max)({v[0], v[1], v[2]}); for (double& x : v) x += (m - x) * white; }
    return (DWORD((std::min)(255.0, v[0] + .5)) << 16) | (DWORD((std::min)(255.0, v[1] + .5)) << 8) | DWORD((std::min)(255.0, v[2] + .5));
}
static float alphaBy[3] = {1.f, 1.f, 1.f};   // snow_alpha_dn: x snow_alpha by day, at dusk, at night
struct Variant { float day = 1.f, dusk = 1.f, alpha = 1.f, night = -1.f, white = -1.f, size = -1.f, maxPx = -1.f, minPx = -1.f, copies = -1.f; int passes = 1; LONG from[32] = {}, to[32] = {}; int count = 0; };
static Variant variants[2];
static LONG offset = -1, draws = 0;
static volatile bool snowNear = false;   // set each frame from the weather map under the camera
static bool InWindows(const LONG* from, const LONG* to, int count) {
    if (!count) return false;
    const LONG f = bw_capture::CameraFrameNow();
    for (int k = 0; k < count; ++k) if (f >= from[k] && f <= to[k]) return true;
    return false;
}
static bool AltNow() { return InWindows(altFrom, altTo, altCount); }
static bool FreeNow() { return InWindows(freeFrom, freeTo, freeCount); }
static LONG inner = -1;   // offset of the return into 0x81C090's caller chain (0x81C5B6), checked with offset
static bool Recognise(IDirect3DDevice7* d, void* caller, const void* returnSlot) {
    if (!mode || caller != reinterpret_cast<void*>(0x0082f919) || !returnSlot) return false;
    if (FreeNow()) {   // snow_free_alt: our frames and the 2001 raster's, once the stack offsets are known
        if (offset < 0) return false;
        DWORD v0 = 0, v1 = 0;
        return StackReadDword(returnSlot, size_t(inner) * 4u, v0) && StackReadDword(returnSlot, size_t(offset) * 4u, v1) &&
               v0 == 0x0081c5b6u && v1 == 0x00834dc3u;
    }
    if (BWTourGameColour || AltNow()) return false;
    const DWORD* slot = static_cast<const DWORD*>(returnSlot);
    if (offset >= 0) { DWORD v0 = 0, v1 = 0; return StackReadDword(returnSlot, size_t(inner) * 4u, v0) && StackReadDword(returnSlot, size_t(offset) * 4u, v1) && v0 == 0x0081c5b6u && v1 == 0x00834dc3u; }
    if (!snowNear) return false;
    DWORD blend = 0, zw = 1;
    if (FAILED(d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) || !blend || FAILED(d->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zw)) || zw) return false;
    DWORD window[128] = {};
    if (!SafeCopy(window, slot, sizeof(window))) return false;
    for (LONG k = 1; k < 128; ++k) if (window[k] == 0x0081c5b6u) for (LONG j = k + 1; j < 128; ++j) if (window[j] == 0x00834dc3u) {
        inner = k; offset = j;
        if (LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"snow-flakes\",\"stack_offsets\":[%ld,%ld],\"frame\":%ld}\n", k * 4, j * 4, Frames); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock); }
        return true;
    }
    return false;
}
static HRESULT Draw(IDirect3DDevice7* d, D3DPRIMITIVETYPE type, DWORD fvf, void* vertices, DWORD count, WORD* indices, DWORD indexCount, DWORD flags, void* caller) {
    if (FreeNow()) return S_OK;
    const DWORD stride = TlStride(fvf);
    if (!stride || !vertices || !count) return S_OK;
    static std::vector<unsigned char> colour, cover;
    colour.resize(size_t(count) * stride);
    if (!SafeCopy(colour.data(), vertices, colour.size())) return S_OK;
    if (alphaScale != 1.f) for (DWORD i = 0; i < count; ++i) {
        unsigned char* v = colour.data() + size_t(i) * stride; DWORD c = 0; memcpy(&c, v + 16, 4);
        c = (c & 0x00ffffffu) | (DWORD((std::min)(255.f, float(c >> 24) * alphaScale + .5f)) << 24); memcpy(v + 16, &c, 4);
    }
    cover = colour;
    for (DWORD i = 0; i < count; ++i) {
        unsigned char* v = cover.data() + size_t(i) * stride;
        DWORD c = 0; memcpy(&c, v + 16, 4); c |= 0x00ffffffu; memcpy(v + 16, &c, 4);
        float xyzw[4]; memcpy(xyzw, v, 16);
        const bool paired = std::abs(xyzw[2] + xyzw[3] - 1.f) < .002f;
        xyzw[3] *= 1.003f; if (paired) xyzw[2] = 1.f - xyzw[3];
        memcpy(v, xyzw, 16);
    }
    ++draws;
    DWORD dst = 0, factor = 0, op = 0, arg2 = 0;
    d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst); d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &factor);
    d->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE);
    d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEFDF3u);
    objects_whole::route = 0;
    const HRESULT hr = IndexedAtCaller(d, type, fvf, colour.data(), count, indices, indexCount, flags, caller);
    d->GetTextureStageState(0, D3DTSS_COLOROP, &op); d->GetTextureStageState(0, D3DTSS_COLORARG2, &arg2);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2); d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEFDF2u);
    objects_whole::route = 0;
    IndexedAtCaller(d, type, fvf, cover.data(), count, indices, indexCount, flags, caller);
    d->SetTextureStageState(0, D3DTSS_COLOROP, op); d->SetTextureStageState(0, D3DTSS_COLORARG2, arg2);
    d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, factor);
    d->SetRenderState(D3DRENDERSTATE_DESTBLEND, dst);
    return hr;
}
// Mode 2: the flakes as untextured soft blobs (see above), batched.
static LONG flakes = 0, gridFlakes = 0, blobFlushes = 0;
static float cellPx = 4.f;   // snow_cell: game pixels per grid cell of a near flake
static int passes = 1;       // snow_passes: colour and coverage passes each drawn N times (rtx.bwBlendDisplay scales one pass)
// [weather] snow_size=S, snow_max_px=M, snow_copies=C (4 Dec 2026, engine "snowflakes"; user: "the snowflakes are far too large
// presently"). Why they read large: each flake is drawn over the game's WHOLE quad (the soft blob, or the texel grid when near),
// but the game's star fills only the middle of that quad with thin arms; and the white day look (alpha x1.5, 4 passes through
// the display blend: cover 1 - exp(-0.6 x 4 x 1.5 x a)) saturates the blob's tent, so even its outer half is drawn ~50-70 %
// covered: a flat white disc or square the full size of the quad, where 2001 shows a small faint star inside it.
// snow_size: every flake's quad shrunk about its centre to S of its screen size (game positions, tumble, colour and alpha
// kept); snow_min_px=P: but never shrunk below P game pixels (a flake already smaller is left as it is), so the far flakes,
// already about 2001's size, stay visible and only the mid and near ones shrink (0 = shrink all);
// snow_max_px: then no flake wider than M game pixels (the nearest flakes, worst at ground level; 0 = no cap);
// snow_copies: each game flake drawn C times (C may be fractional: 1.25 = every fourth flake slot gets one extra), the extra ones offset 3..9 flake widths (at the flake's own depth, so they keep
// its perspective) in a direction fixed per flake slot, to keep the field's density when smaller flakes thin it.
// Defaults 1, 0, 0, 1 = old. snow_size_alt=A-B,... (diagnostic): camera frames drawn with the old size (1, 0, 0, 1).
static float sizeScale = 1.f, maxPx = 0.f, minPx = 0.f, copies = 1.f;
static LONG sizeFrom[32] = {}, sizeTo[32] = {}; static int sizeCount = 0;
struct Look { float mean = 0.f, rgb[3] = {1.f, 1.f, 1.f}; };
static Look StarLook(IDirectDrawSurface7* t, const float lo[2], const float hi[2]) {
    static std::unordered_map<unsigned long long, Look> cache;
    const int b[4] = {int(std::floor(lo[0] * 256.f)), int(std::ceil(hi[0] * 256.f)), int(std::floor(lo[1] * 256.f)), int(std::ceil(hi[1] * 256.f))};
    const unsigned long long key = (unsigned long long)(uintptr_t)t << 32 ^ (unsigned long long)(((b[0] & 255) << 24) | ((b[1] & 255) << 16) | ((b[2] & 255) << 8) | (b[3] & 255));
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    Look l;
    const rain_lines::Texels* tx = rain_lines::ReadTexture(t);
    if (tx && hi[0] > lo[0] && hi[1] > lo[1] && hi[0] - lo[0] <= 1.f && hi[1] - lo[1] <= 1.f) {
        const int x0 = int(std::floor(lo[0] * float(tx->w))), x1 = (std::max)(x0 + 1, int(std::ceil(hi[0] * float(tx->w))));
        const int y0 = int(std::floor(lo[1] * float(tx->h))), y1 = (std::max)(y0 + 1, int(std::ceil(hi[1] * float(tx->h))));
        double a = 0, c[3] = {}; long n = 0;
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
            const DWORD px = DWORD(((x % int(tx->w)) + int(tx->w)) % int(tx->w)), py = DWORD(((y % int(tx->h)) + int(tx->h)) % int(tx->h));
            const unsigned char* o = &tx->rgba[(size_t(py) * tx->w + px) * 4];
            const double al = o[3] / 255.0;
            a += al; for (int k = 0; k < 3; ++k) c[k] += al * o[k] / 255.0; ++n;
        }
        if (n) { l.mean = float(a / double(n)); for (int k = 0; k < 3; ++k) l.rgb[k] = a > 0 ? float(c[k] / a) : 1.f; }
        if (LogFile && cache.size() < 4) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"snow-flakes\",\"star\":[%d,%d,%d,%d],\"texture\":[%lu,%lu],\"mean_alpha\":%.3f,\"rgb\":[%.2f,%.2f,%.2f]}\n", x0, x1, y0, y1, tx->w, tx->h, l.mean, l.rgb[0], l.rgb[1], l.rgb[2]);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
    }
    if (cache.size() < 4096) cache[key] = l;
    return l;
}
static std::vector<TLVertex> blobV; static std::vector<WORD> blobI;
static IDirect3DDevice7* blobDevice = nullptr; static DWORD blobFlags = 0, blobState[6] = {}; static void* blobCaller = nullptr;
static int blobPasses = 1;   // the passes of the look the batch was started with
// The look now: snow_day_gain / snow_passes / snow_alpha, or a diagnostic variant inside its windows.
static void LookNow(float& gain, float& alpha, int& pass, float* white = nullptr, float* size = nullptr, float* cap = nullptr, float* copy = nullptr, float* floorPx = nullptr) {
    const float b = sky_time::Blend();   // 0 day, 1 dusk, 2 night
    auto by = [b](float d, float k, float n) { return b <= 1.f ? d + (k - d) * b : k + (n - k) * (b - 1.f); };
    float day = dayGain, dusk = duskGain; alpha = alphaScale * by(alphaBy[0], alphaBy[1], alphaBy[2]); pass = passes;
    float night = nightGain, w = nightWhite;
    float sz = sizeScale, mx = maxPx, mn = minPx, cp = copies;
    if (InWindows(sizeFrom, sizeTo, sizeCount)) { sz = 1.f; mx = 0.f; mn = 0.f; cp = 1.f; }
    for (const Variant& v : variants) if (InWindows(v.from, v.to, v.count)) {
        day = v.day; dusk = v.dusk; if (v.alpha >= 0.f) alpha = v.alpha; pass = v.passes; if (v.night >= 0.f) night = v.night; if (v.white >= 0.f) w = v.white;
        if (v.size >= 0.f) sz = v.size;
        if (v.maxPx >= 0.f) mx = v.maxPx;
        if (v.copies >= 1.f) cp = v.copies;
        if (v.minPx >= 0.f) mn = v.minPx;
        break;
    }
    if (size) *size = sz;
    if (cap) *cap = mx;
    if (copy) *copy = cp;
    if (floorPx) *floorPx = mn;
    gain = by(day, dusk, night);
    if (white) *white = w * (std::max)(0.f, (std::min)(1.f, b - 1.f));
}
static bool Pending() { return blobDevice != nullptr; }
static void Discard() { blobV.clear(); blobI.clear(); blobDevice = nullptr; }
static void Flush(IDirect3DDevice7* d) {
    rain_lines::CpuTimer timer;   // (adds to rain_lines::cpuMs: the weather route's bridge time)
    if (!blobDevice || d != blobDevice || blobI.empty()) { Discard(); return; }
    ++blobFlushes;
    const DWORD fvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1;
    const D3DRENDERSTATETYPE keys[6] = {D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_ZWRITEENABLE, D3DRENDERSTATE_ZFUNC, D3DRENDERSTATE_CULLMODE, D3DRENDERSTATE_SRCBLEND, D3DRENDERSTATE_ALPHATESTENABLE};
    DWORD was[6] = {}, dst = 0, blend = 0, factor = 0, saved[4] = {};
    for (int k = 0; k < 6; ++k) { d->GetRenderState(keys[k], &was[k]); d->SetRenderState(keys[k], blobState[k]); }
    d->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst); d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend); d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &factor);
    d->GetTextureStageState(0, D3DTSS_COLOROP, &saved[0]); d->GetTextureStageState(0, D3DTSS_COLORARG2, &saved[1]);
    d->GetTextureStageState(0, D3DTSS_ALPHAOP, &saved[2]); d->GetTextureStageState(0, D3DTSS_ALPHAARG2, &saved[3]);
    IDirectDrawSurface7* texture = nullptr; d->GetTexture(0, &texture);
    d->SetTexture(0, nullptr);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2); d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2); d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
    d->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE);
    // The coverage pass: white x the same alpha, a hair nearer the camera (as blend_display); with snow_passes > 1 each
    // pass again, each copy a hair nearer still (Remix takes an identical second draw for the same instance).
    static std::vector<TLVertex> pass;
    for (int k = 0; k < 2 * blobPasses; ++k) {
        const bool coverage = (k & 1) != 0;
        pass = blobV;
        const float nudge = 1.f + .003f * float(k);
        for (TLVertex& v : pass) {
            if (coverage) v.diffuse |= 0x00ffffffu;
            if (k) { const bool paired = std::abs(v.z + v.rhw - 1.f) < .002f; v.rhw *= nudge; if (paired) v.z = 1.f - v.rhw; }
        }
        d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, coverage ? (blend_display::Scope::overMark ? 0xFFFEFDF1u : 0xFFFEFDF2u) : 0xFFFEFDF3u);
        objects_whole::route = 0;
        IndexedAtCaller(d, D3DPT_TRIANGLELIST, fvf, pass.data(), DWORD(pass.size()), blobI.data(), DWORD(blobI.size()), blobFlags, blobCaller);
    }
    d->SetTexture(0, texture); if (texture) texture->Release();
    d->SetTextureStageState(0, D3DTSS_COLOROP, saved[0]); d->SetTextureStageState(0, D3DTSS_COLORARG2, saved[1]);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, saved[2]); d->SetTextureStageState(0, D3DTSS_ALPHAARG2, saved[3]);
    d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, factor);
    d->SetRenderState(D3DRENDERSTATE_DESTBLEND, dst);
    d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, blend);
    for (int k = 0; k < 6; ++k) d->SetRenderState(keys[k], was[k]);
    Discard();
}
static HRESULT Blobs(IDirect3DDevice7* d, DWORD fvf, const void* vertices, DWORD count, const WORD* indices, DWORD indexCount, DWORD flags, void* caller) {
    rain_lines::CpuTimer timer;
    const DWORD stride = TlStride(fvf);
    if (FreeNow() || !stride || !vertices || !indices || ((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT) == 0) return S_OK;
    if (blobDevice && blobDevice != d) Flush(blobDevice);
    float gain = 1.f, alphaNow = 1.f; int passesNow = 1;
    float white = 0.f, sizeNow = 1.f, capNow = 0.f, floorNow = 0.f, copiesNow = 1.f;
    LookNow(gain, alphaNow, passesNow, &white, &sizeNow, &capNow, &copiesNow, &floorNow);
    if (blobDevice && passesNow != blobPasses) Flush(d);
    const DWORD uvOffset = 16 + 4 + ((fvf & D3DFVF_SPECULAR) ? 4 : 0);
    IDirectDrawSurface7* texture = nullptr; d->GetTexture(0, &texture);
    const unsigned char* src = static_cast<const unsigned char*>(vertices);
    auto vertex = [&](WORD i, TLVertex& v, float uv[2]) -> bool {
        if (i >= count) return false;
        unsigned char raw[64] = {};
        if (stride > sizeof(raw) || !SafeCopy(raw, src + size_t(i) * stride, stride)) return false;
        memcpy(&v.x, raw, 16); memcpy(&v.diffuse, raw + 16, 4); v.specular = 0; v.u = v.v = 0.f;
        memcpy(uv, raw + uvOffset, 8);
        return std::isfinite(v.x) && std::isfinite(v.y) && v.rhw > 0.f;
    };
    // One blob: corners (2..4 of them as given; 3 = a triangle) round their centre.
    auto blob = [&](const TLVertex* c, const float (*uv)[2], int n) {
        if (blobV.size() + size_t(n) + 1 > 65000) Flush(d);
        float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
        TLVertex m = {}; double col[4] = {};
        for (int k = 0; k < n; ++k) {
            for (int a = 0; a < 2; ++a) { lo[a] = (std::min)(lo[a], uv[k][a]); hi[a] = (std::max)(hi[a], uv[k][a]); }
            m.x += c[k].x / float(n); m.y += c[k].y / float(n); m.z += c[k].z / float(n); m.rhw += c[k].rhw / float(n);
            for (int s = 0; s < 4; ++s) col[s] += double((c[k].diffuse >> (8 * s)) & 255) / double(n);
        }
        if (std::abs(c[0].z + c[0].rhw - 1.f) < .002f) m.z = 1.f - m.rhw;
        const Look l = texture ? StarLook(texture, lo, hi) : Look{1.f / 3.f};
        const float alpha = (std::min)(1.f, float(col[3] / 255.0) * 3.f * l.mean * alphaNow);
        if (alpha < 1.f / 255.f) return;
        const DWORD rgb = FlakeRgb(col, l.rgb, gain, white);
        const WORD base = WORD(blobV.size());
        m.diffuse = rgb | (DWORD(alpha * 255.f + .5f) << 24); m.specular = 0; m.u = m.v = 0.f;
        blobV.push_back(m);
        for (int k = 0; k < n; ++k) { TLVertex e = c[k]; e.diffuse = rgb; blobV.push_back(e); }
        for (int k = 0; k < n; ++k) { blobI.push_back(base); blobI.push_back(WORD(base + 1 + k)); blobI.push_back(WORD(base + 1 + (k + 1) % n)); }
        ++flakes;
    };
    // A flake larger than snow_cell pixels: a grid of G x G cells over the game's quad (G = size / snow_cell, at most 8),
    // each grid point's alpha and colour the star's texels around it (box mean over one cell), so near flakes keep the
    // star's shape; smaller flakes are the soft blob above.
    auto grid = [&](const TLVertex* c, const float (*uv)[2], int g) {
        const size_t need = size_t(g + 1) * size_t(g + 1);
        if (blobV.size() + need > 65000) Flush(d);
        const WORD base = WORD(blobV.size());
        const bool paired = std::abs(c[0].z + c[0].rhw - 1.f) < .002f;
        float du[2];
        for (int a = 0; a < 2; ++a) {
            float lo = uv[0][a], hi = uv[0][a];
            for (int k = 1; k < 4; ++k) { lo = (std::min)(lo, uv[k][a]); hi = (std::max)(hi, uv[k][a]); }
            du[a] = .5f * (hi - lo) / float(g);
        }
        std::vector<unsigned char> seen(need, 0);
        for (int j = 0; j <= g; ++j) for (int i = 0; i <= g; ++i) {
            const float s = float(i) / float(g), t = float(j) / float(g);
            const float w[4] = {(1 - s) * (1 - t), (1 - s) * t, s * t, s * (1 - t)};   // a (0,0), b (0,1), c (1,1), d (1,0)
            TLVertex v = {}; float p[2] = {}; double col[4] = {};
            for (int k = 0; k < 4; ++k) {
                v.x += w[k] * c[k].x; v.y += w[k] * c[k].y; v.z += w[k] * c[k].z; v.rhw += w[k] * c[k].rhw;
                p[0] += w[k] * uv[k][0]; p[1] += w[k] * uv[k][1];
                for (int ch = 0; ch < 4; ++ch) col[ch] += w[k] * double((c[k].diffuse >> (8 * ch)) & 255);
            }
            if (paired) v.z = 1.f - v.rhw;
            const float lo[2] = {p[0] - du[0], p[1] - du[1]}, hi[2] = {p[0] + du[0], p[1] + du[1]};
            const Look l = texture ? StarLook(texture, lo, hi) : Look{1.f};
            const float alpha = (std::min)(1.f, float(col[3] / 255.0) * l.mean * alphaNow);
            if (alpha >= 1.f / 255.f) seen[size_t(j) * (g + 1) + i] = 1;
            v.diffuse = (DWORD(alpha * 255.f + .5f) << 24) | FlakeRgb(col, l.rgb, gain, white);
            blobV.push_back(v);
        }
        for (int j = 0; j < g; ++j) for (int i = 0; i < g; ++i) {
            const WORD v00 = WORD(base + j * (g + 1) + i), v10 = WORD(v00 + 1), v01 = WORD(v00 + g + 1), v11 = WORD(v01 + 1);
            if (!seen[v00 - base] && !seen[v10 - base] && !seen[v01 - base] && !seen[v11 - base]) continue;
            const WORD six[6] = {v00, v10, v11, v00, v11, v01};
            blobI.insert(blobI.end(), six, six + 6);
        }
        ++flakes; ++gridFlakes;
    };
    // snow_size / snow_max_px / snow_copies (see above): the corners shrunk about their centre, then the copies placed.
    LONG slot = 0;
    auto drawn = [&](int copy) -> bool {   // a fractional snow_copies: the last copy only in that share of the flake slots
        if (float(copy) + 1.f <= copiesNow) return true;
        if (float(copy) >= copiesNow) return false;
        unsigned h = unsigned(slot) * 2246822519u + 374761393u; h ^= h >> 15; h *= 2654435761u; h ^= h >> 13;
        return float(h & 65535u) / 65536.f < copiesNow - float(copy);
    };
    auto place = [&](const TLVertex* in, int n, TLVertex* out, int copy) -> float {
        float cx = 0.f, cy = 0.f, w = 0.f;
        for (int k = 0; k < n; ++k) { cx += in[k].x / float(n); cy += in[k].y / float(n); }
        for (int k = 0; k < n; ++k) w = (std::max)(w, 2.f * std::hypot(in[k].x - cx, in[k].y - cy));
        float s = sizeNow;
        if (floorNow > 0.f && w > 0.f) s = (std::max)(s, (std::min)(1.f, floorNow / w));
        if (capNow > 0.f && w * s > capNow) s = capNow / w;
        float ox = 0.f, oy = 0.f;
        if (copy) {   // a direction and distance fixed per flake slot and copy (the game redraws its flakes in the same order)
            unsigned h = unsigned(slot) * 2654435761u ^ unsigned(copy) * 40503u; h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
            const float ang = float(h & 1023u) * (6.2831853f / 1024.f), dist = (3.f + 6.f * float((h >> 10) & 255u) / 255.f) * w;
            ox = dist * std::cos(ang); oy = dist * std::sin(ang);
        }
        for (int k = 0; k < n; ++k) { out[k] = in[k]; out[k].x = cx + ox + (in[k].x - cx) * s; out[k].y = cy + oy + (in[k].y - cy) * s; }
        return w * s;
    };
    for (DWORD k = 0; k + 2 < indexCount;) {
        TLVertex c[4], p[4]; float uv[4][2];
        const WORD* q = indices + k;
        // The game's flake quad: a, b, c, c, d, a (0x834900).
        if (k + 5 < indexCount && q[3] == q[2] && q[5] == q[0] &&
            vertex(q[0], c[0], uv[0]) && vertex(q[1], c[1], uv[1]) && vertex(q[2], c[2], uv[2]) && vertex(q[4], c[3], uv[3])) {
            for (int copy = 0; float(copy) < copiesNow; ++copy) {
                if (!drawn(copy)) continue;
                if (sizeNow == 1.f && capNow <= 0.f && !copy) { for (int i = 0; i < 4; ++i) p[i] = c[i]; }
                else place(c, 4, p, copy);
                const float e1 = std::hypot(p[1].x - p[0].x, p[1].y - p[0].y), e2 = std::hypot(p[3].x - p[0].x, p[3].y - p[0].y);
                const int g = (std::min)(8, int((std::max)(e1, e2) / cellPx));
                if (g >= 2) grid(p, uv, g); else blob(p, uv, 4);
            }
            ++slot; k += 6; continue;
        }
        if (vertex(q[0], c[0], uv[0]) && vertex(q[1], c[1], uv[1]) && vertex(q[2], c[2], uv[2])) {
            for (int copy = 0; float(copy) < copiesNow; ++copy) {
                if (!drawn(copy)) continue;
                if (sizeNow == 1.f && capNow <= 0.f && !copy) { for (int i = 0; i < 3; ++i) p[i] = c[i]; }
                else place(c, 3, p, copy);
                blob(p, uv, 3);
            }
            ++slot;
        }
        k += 3;
    }
    if (texture) texture->Release();
    if (!blobDevice && !blobI.empty()) {
        blobDevice = d; blobFlags = flags; blobCaller = caller; blobPasses = passesNow;
        d->GetRenderState(D3DRENDERSTATE_ZENABLE, &blobState[0]); d->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &blobState[1]);
        d->GetRenderState(D3DRENDERSTATE_ZFUNC, &blobState[2]); d->GetRenderState(D3DRENDERSTATE_CULLMODE, &blobState[3]);
        d->GetRenderState(D3DRENDERSTATE_SRCBLEND, &blobState[4]); d->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &blobState[5]);
    }
    return S_OK;
}
} // namespace snow_flakes

// [weather] flash=1 (29 Nov 2026, engine "weather round 2"): the lightning flash, lost on our path. How 2001 draws it: a
// storm's lightning timer (0x83F900; storm_lightning channel strength 1.0, storm_strikes 0.5) starts the storm's flash
// object at storm +0x70 (0x837290: +0x80 on, +0x84 age, +0x90 strength); each turn 0x837200 makes its level +0x8C =
// (1 - age)^3 x strength (held at 0.1 x strength from 0.2 to 0.5 s), it ends at 0.8 s (0x8372D0), and the level goes ONLY to
// a ground light patch (0x86CFF0 type 1, radius the storm's outer radius) that raises the software light of the terrain
// cells and the objects on them. There is no full-screen quad for lightning: 0x836200/0x836E20 (a full-screen ONE/ONE
// grey quad, level [0xEDC374]) is fed by [0xEDD388] = 1 - alignment / 2 (0x5E2160) and a never-set timer [0xEDD384] (the
// weather log's "flash" read of 0xEDC374 was 0 throughout, rightly). In our picture terrain and objects are path traced and
// the game's vertex light is divided out, so the flash was lost with it. Restored as a display-space add: each frame the
// bridge reads the storms' flash levels (strongest, by the camera's distance to the flash: whole within the storm's radius,
// fading to none at flash_reach radii) and at EndScene draws one full-screen quad, untextured, SRCALPHA/ONE, grey
// = min(peak, flash_gain x level), 4 near planes in front of the camera, which the renderer adds after tone mapping
// (rtx.bwAdditiveDisplay; its soft knee also tempers it over bright ground). 2001 timing and decay are the game's own.
//   flash_gain (default 1.33: 2001's night frames rose 34/255 at level 0.1), flash_peak (largest add at night, 1 = white),
//   flash_day_peak (largest add by day; between them by the game's day/dusk/night blend), flash_reach (3).
//   flash_alt=A-B,... (diagnostic): camera frames where it is off. Not in 2001 raster frames, not indoors. 0 = off (old).
namespace weather_flash {
static int mode = 0;
static float gain = 1.33f, peakNight = 1.f, peakDay = 1.f, reach = 3.f;
// flash_var_day_peak=P / flash_var_alt=A-B,... (diagnostic, 28 Nov 2026 "storm dark"): flash_day_peak P in these camera frames.
static float varPeakDay = -1.f; static LONG varFrom[32] = {}, varTo[32] = {}; static int varCount = 0;
static LONG altFrom[32] = {}, altTo[32] = {}; static int altCount = 0;
static float level = 0.f;   // this frame's add, 0..1
// [weather] flash_light=1 (29 Nov 2026, engine "rain and lightning"; user 28 Nov: lightning should light the scene and cast
// shadows, "Yes"): for each storm whose flash object is on, a data light the renderer turns into a big sphere light
// (rtx.bwLightning; point light, specular alpha 0.9375, sphere radius flash_light_radius in specular red, the game's level
// (1 - age)^3 x strength x flash_light_gain in diffuse) high above the strike inside the storm: the flash object's position
// +0x70 (the storm's centre at its cloud layer) + flash_light_lift in y, moved by a random offset within flash_light_spread x
// the storm's radius, new for each flash (the game's bolt position is not read). Sent at BeginScene the frame the game's level
// is read, removed the frame it ends (lights appear and vanish within a frame). While a light is sent the screen add above is
// x flash_veil (a much reduced veil, so the strike still reads as a flash). Slots flash_light_slot.. (2). Not indoors, not in
// 2001 raster frames. flash_light_alt=A-B,... (diagnostic): camera frames where no light is sent and the veil is the old add.
// 0 = off (old).
static int lightMode = 0, lightSlot = 250, lightActive = 0;
static float lightRadius = 40.f, lightLift = 0.f, lightSpread = .5f, lightGain = 1.f, veil = 1.f;
static LONG lightAltFrom[32] = {}, lightAltTo[32] = {}; static int lightAltCount = 0;
struct Flash { float p[3], radius, level, age; DWORD storm; };
static Flash flashes[4]; static int flashCount = 0;
static float raw = 0.f;   // the strongest flash level at the camera (before gain and peak): for the rain's light
struct Seen { DWORD storm; float age; float off[2]; };
static Seen seen[8]; static int seenCount = 0;
static LONG lightFrames = 0, lightSets = 0; static float lightMax = 0.f, lightAt[3] = {};   // since the last weather line
static bool LightAltNow() {
    if (!lightAltCount) return false;
    const LONG f = bw_capture::CameraFrameNow();
    for (int k = 0; k < lightAltCount; ++k) if (f >= lightAltFrom[k] && f <= lightAltTo[k]) return true;
    return false;
}
static bool LightOn() { return lightMode && !BWTourGameColour && !LightAltNow() && !interior::Inside(); }
static float intensityMax = 0.f, levelMax = 0.f; static LONG frames = 0, draws = 0;   // since the last weather line
static bool AltNow() {
    if (!altCount) return false;
    const LONG f = bw_capture::CameraFrameNow();
    for (int k = 0; k < altCount; ++k) if (f >= altFrom[k] && f <= altTo[k]) return true;
    return false;
}
static void Read(const float eye[3]) {
    level = 0.f; raw = 0.f; flashCount = 0;
    float best = 0.f;
    int guard = 0;
    for (DWORD s = weather_tools::Dword(0x00eea37c); s && guard < 64; s = weather_tools::Dword(s + 0x3bc), ++guard) {
        DWORD dead = 1, on = 0; float f[4] = {};   // +0x70 x, y, z, +0x7C radius
        float inten = 0.f;
        if (!weather_tools::Readable(s + 0x94, &dead, 4) || dead || !weather_tools::Readable(s + 0x80, &on, 4) || !on ||
            !weather_tools::Readable(s + 0x8c, &inten, 4) || !(inten > 0.f) || !std::isfinite(inten) || !weather_tools::Readable(s + 0x70, f, 16)) continue;
        intensityMax = (std::max)(intensityMax, inten);
        if (flashCount < 4 && std::isfinite(f[0]) && std::isfinite(f[1]) && std::isfinite(f[2])) {
            Flash& x = flashes[flashCount++];
            x.p[0] = f[0]; x.p[1] = f[1]; x.p[2] = f[2]; x.radius = std::isfinite(f[3]) && f[3] > 1.f && f[3] < 20000.f ? f[3] : 200.f;
            x.level = inten; x.age = 0.f; weather_tools::Readable(s + 0x84, &x.age, 4); x.storm = s;
        }
        float w = 1.f;
        if (std::isfinite(eye[0]) && std::isfinite(eye[2]) && f[3] > 1.f) {
            const float dx = eye[0] - f[0], dz = eye[2] - f[2], d = std::sqrt(dx * dx + dz * dz);
            if (d > f[3]) w = (std::max)(0.f, 1.f - (d - f[3]) / ((std::max)(.1f, reach - 1.f) * f[3]));
        }
        best = (std::max)(best, inten * w);
    }
    if (!(best > 0.f)) return;
    raw = best;
    float dayPeak = peakDay;
    if (varCount && varPeakDay >= 0.f) { const LONG cf = bw_capture::CameraFrameNow(); for (int k = 0; k < varCount; ++k) if (cf >= varFrom[k] && cf <= varTo[k]) dayPeak = varPeakDay; }
    const float peak = dayPeak + (peakNight - dayPeak) * (std::min)(1.f, sky_time::Blend());
    level = (std::min)(peak, gain * best);
    if (LightOn() && flashCount) level *= veil;   // flash_light: the much reduced veil
    if (level > 0.f) { ++frames; levelMax = (std::max)(levelMax, level); }
}
// At BeginScene (after Read): the lightning lights. A flash is new when its storm was not flashing last frame or its age went
// back; it then gets a new random offset, kept for its life (the light does not move during one strike).
static void Light(IDirect3DDevice7* device) {
    if (!lightMode) return;
    const bool on = LightOn();
    Seen next[8]; int nextCount = 0;
    int sent = 0;
    for (int k = 0; on && k < flashCount && sent < 2; ++k) {
        const Flash& x = flashes[k];
        const float lv = x.level * lightGain;
        if (!(lv > 1.e-3f)) continue;
        float off[2] = {0.f, 0.f};
        bool known = false;
        for (int i = 0; i < seenCount; ++i) if (seen[i].storm == x.storm && x.age >= seen[i].age) { off[0] = seen[i].off[0]; off[1] = seen[i].off[1]; known = true; break; }
        if (!known) {   // a new strike: a point within lightSpread x radius, uniform over the disc
            static unsigned state = 0x9e3779b9u;
            auto rnd = [] { state = state * 1664525u + 1013904223u; return float(state >> 8) / 16777216.f; };
            const float a = 6.2831853f * rnd(), r = lightSpread * x.radius * std::sqrt(rnd());
            off[0] = r * std::cos(a); off[1] = r * std::sin(a);
        }
        if (nextCount < 8) next[nextCount++] = {x.storm, x.age, {off[0], off[1]}};
        D3DLIGHT7 light = {};
        light.dltType = D3DLIGHT_POINT;
        light.dcvDiffuse = {lv, lv, lv, 1.f};
        light.dcvSpecular = {lightRadius, 0.f, 0.f, .9375f};   // the renderer's mark: lightning (rtx.bwLightning)
        light.dvPosition = {x.p[0] + off[0], x.p[1] + lightLift, x.p[2] + off[1]};
        light.dvRange = 20000.f;
        light.dvAttenuation0 = 1.f;
        reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device, DWORD(lightSlot + sent), &light);
        reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, DWORD(lightSlot + sent), TRUE);
        ++lightSets; lightMax = (std::max)(lightMax, lv);
        lightAt[0] = light.dvPosition.x; lightAt[1] = light.dvPosition.y; lightAt[2] = light.dvPosition.z;
        ++sent;
    }
    for (int k = sent; k < lightActive; ++k) reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, DWORD(lightSlot + k), FALSE);
    lightActive = sent;
    if (sent) ++lightFrames;
    for (int i = 0; i < nextCount; ++i) seen[i] = next[i];
    seenCount = nextCount;
}
static void Draw(IDirect3DDevice7* d) {
    if (!mode || level < 1.f / 255.f || BWTourGameColour || AltNow() || interior::Inside()) return;
    const CpuCamera c = CpuCamera::Read();
    if (!c.valid) return;
    const DWORD grey = DWORD((std::min)(1.f, level) * 255.f + .5f);
    TLVertex v[4] = {};
    for (int k = 0; k < 4; ++k) {
        v[k].x = (k & 1) ? 2.f * c.halfW : 0.f; v[k].y = (k & 2) ? 2.f * c.halfH : 0.f;
        v[k].rhw = .25f; v[k].z = 1.f - v[k].rhw;   // 4 near planes out (z = 1 - rhw: the game's CPU projection)
        // Put level in ALPHA (with white RGB) so rtx.vertexColorIsBakedLighting cannot normalise (grey,grey,grey) to full white!
        v[k].diffuse = (grey << 24) | 0x00ffffffu;
    }
    WORD idx[6] = {0, 1, 2, 2, 1, 3};
    const D3DRENDERSTATETYPE keys[9] = {D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_ZWRITEENABLE, D3DRENDERSTATE_ZFUNC, D3DRENDERSTATE_CULLMODE, D3DRENDERSTATE_ALPHABLENDENABLE,
        D3DRENDERSTATE_SRCBLEND, D3DRENDERSTATE_DESTBLEND, D3DRENDERSTATE_ALPHATESTENABLE, D3DRENDERSTATE_TEXTUREFACTOR};
    const DWORD want[9] = {TRUE, FALSE, D3DCMP_LESSEQUAL, D3DCULL_NONE, TRUE, D3DBLEND_SRCALPHA, D3DBLEND_ONE, FALSE, 0xffffffffu};
    DWORD was[9] = {}, st[6] = {};
    for (int k = 0; k < 9; ++k) { d->GetRenderState(keys[k], &was[k]); d->SetRenderState(keys[k], want[k]); }
    const D3DTEXTURESTAGESTATETYPE sk[6] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2};
    for (int k = 0; k < 6; ++k) d->GetTextureStageState(0, sk[k], &st[k]);
    IDirectDrawSurface7* texture = nullptr; d->GetTexture(0, &texture);
    d->SetTexture(0, nullptr);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    objects_whole::route = 0;
    IndexedAtCaller(d, D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1, v, 4, idx, 6, 0, nullptr);
    ++draws;
    d->SetTexture(0, texture); if (texture) texture->Release();
    for (int k = 0; k < 6; ++k) d->SetTextureStageState(0, sk[k], st[k]);
    for (int k = 0; k < 9; ++k) d->SetRenderState(keys[k], was[k]);
}
} // namespace weather_flash

// [weather] storm_cloud_world=1 (29 Nov 2026, engine "weather round 2"): a storm's own clouds kept in the world. A storm makes
// up to 16 clouds (0x83FC90: cloud count +0x28, made +0xB8, the L3D objects at +0xBC + 0x30 i, position at object +0x38,
// scale +0x88) of the same mist class as the fair-weather clouds, coloured by the game as the sky colour darkened by the
// storm's darkness, alpha by its strength. With [sky] cloud_sky=1 they were flattened into the sky with the fair-weather
// clouds. A mist draw whose object (on the stack, at a depth learnt once by also checking the draw's position) is one of a
// live storm's cloud objects is that storm's cloud: it is left out of the sky handling (no infinity, no sky tint, no additive
// cloud blend) and drawn where the game put it, through the display-space blend with the game's own colour and alpha
// (as [effects] blend_display: rtx.bwBlendDisplay composites picture x (1 - coverage) + colour, the 2001 blend), so it is
// neither lit to a dark blob nor brightened. Fair-weather clouds are untouched. storm_cloud_passes=N: the colour and
// coverage passes drawn N times (rtx.bwBlendDisplay is 0.6 of the blend per pass). storm_cloud_alt=A-B,... (diagnostic):
// camera frames where it is off. In 2001 raster frames the storm's cloud is kept in the world too (game blend). 0 = old.
namespace storm_clouds {
static int mode = 0;
static LONG altFrom[32] = {}, altTo[32] = {}; static int altCount = 0;
struct Cloud { float p[3], scale; DWORD object; };
static std::vector<Cloud> clouds;
static LONG objectSlot = -1;   // see Recognise
static LONG matched = 0, unmatched = 0; static float nearestUnmatched = 1e30f;
// [weather] storm_cloud_vb=1 (19 Dec 2026, storm-miracle job): a storm's cloud the game draws through the vertex buffer (the
// mist class's VB route, 0x8847D3 returning to 0x7FA57C at +0xA0; the storm miracle's clouds go this way) is recognised by its
// cloud object on the stack (slot learnt once, separately from the DIP route's) and drawn as the DIP route's storm clouds are
// (blend_display's forced composite) instead of being pinned into the sky by [sky] cloud_vb_sky. The drawing is
// storm_cloud_vb::Draw in RenderBridge.cpp. storm_cloud_vb_at=A-B:M,... (diagnostic): camera frames A..B use mode M.
// 0 = old (the VB route's storm clouds stay with cloud_vb_sky).
static int vbMode = 0;
static LONG vbAtFrom[16] = {}, vbAtTo[16] = {}; static int vbAtMode[16] = {}; static int vbAtCount = 0;
static LONG vbSlot = -1;
// The storm miracle's storm has no cloud objects of its own (made +0xB8 = 0, 19 Dec st2): its puffs are other mist objects drawn
// over it. storm_cloud_vb_reach=R (default 1.5), storm_cloud_vb_lift=L (default 8): for a live storm without cloud objects, a
// mist VB draw whose world centre lies within R x the storm's radius (+0xB0) of its centre (+0xA0) across the ground and at
// least L above it is that storm's cloud. 0 = only storms' own cloud objects.
struct Storm { float p[3], radius; int made; };
static std::vector<Storm> storms;
static float vbReach = 1.5f, vbLift = 8.f;
// storm_cloud_vb_objects=1: the weather storms' own cloud objects drawn through the VB route are taken too (recognised by object;
// Land 4 storm_at, launch st5: their far puffs then read a little softer and greyer than today's sky-pinned ones). Default 0: the
// weather's storms keep today's picture; only storms without cloud objects (the storm miracle's) are handled.
static int vbObjects = 0;
// 19 Dec 2026 follow-up (cost): storm_cloud_vb=1 gathers a frame's puffs into batches (one per texture and stage setting, drawn
// at EndScene), each drawn once as colour and once as coverage with each puff's alpha x storm_cloud_passes (the composite sums colour x alpha and coverage, so the sums are the
// passes x 2 per-puff draws' while alpha x passes <= 1); =2 draws every puff passes x 2 times (commit 718853d, comparison);
// =3 as 1 with alpha x storm_cloud_vb_alpha_alt more (diagnostic). storm_cloud_vb_log=A-B (diagnostic): in camera frames
// A..B one line a frame of where the mist VB draws near a storm land on screen, in 2001 frames and ours.
static float vbAlphaAlt = 2.f;
// storm_cloud_vb_exact=1 (or storm_cloud_vb=4): each puff's coverage as the 2001 blend's (storm_cloud_vb::Draw), for the
// renderer's composite strength storm_cloud_vb_strength (keep equal to rtx.bwBlendDisplay, 0.6). 0 = alpha x passes.
// storm_cloud_vb=5 (diagnostic, cost): as 4 with the coverage pass alone (no colour pass).
// Launches st7/st9/st10: batching took the draws from ~200 to ~2 a frame and the hook's CPU to ~0.1 ms, but the frame time over
// a full storm stays ~+4 ms (also with the coverage pass alone): the cost is the renderer's, for translucent layers in the world.
static int vbExact = 0; static float vbStrength = 0.6f;
static LONG vbLogFrom = 0, vbLogTo = -1;
static int VbNow() {
    if (vbAtCount) {
        const LONG f = bw_capture::CameraFrameNow();
        for (int k = 0; k < vbAtCount; ++k) if (f >= vbAtFrom[k] && f <= vbAtTo[k]) return vbAtMode[k];
    }
    return vbMode;
}
static bool AltNow() {
    if (!altCount) return false;
    const LONG f = bw_capture::CameraFrameNow();
    for (int k = 0; k < altCount; ++k) if (f >= altFrom[k] && f <= altTo[k]) return true;
    return false;
}
static std::vector<Cloud> fair;   // the fair-weather clouds (0x5E23F0: [0xD1A270], count [0xD1A278], 0x14 each, object +0x10)
static void ReadFair() {   // only needed while learning the object slot, and for the log
    fair.clear();
    const DWORD list = weather_tools::Dword(0x00d1a270), n = weather_tools::Dword(0x00d1a278);
    for (DWORD i = 0; list && i < n && i < 200; ++i) {
        const DWORD o = weather_tools::Dword(list + i * 0x14 + 0x10);
        Cloud c = {};
        c.object = o;
        if (o && weather_tools::Readable(o + 0x38, c.p, 12) && std::isfinite(c.p[0]) && std::isfinite(c.p[1]) && std::isfinite(c.p[2])) fair.push_back(c);
    }
}
static void Read() {
    clouds.clear(); storms.clear();
    int guard = 0;
    for (DWORD s = weather_tools::Dword(0x00eea37c); s && guard < 64; s = weather_tools::Dword(s + 0x3bc), ++guard) {
        DWORD dead = 1; int made = 0;
        if (!weather_tools::Readable(s + 0x94, &dead, 4) || dead || !weather_tools::Readable(s + 0xb8, &made, 4)) continue;
        {
            Storm st = {};
            if (weather_tools::Readable(s + 0xa0, st.p, 12) && weather_tools::Readable(s + 0xb0, &st.radius, 4) && std::isfinite(st.p[0]) &&
                std::isfinite(st.p[1]) && std::isfinite(st.p[2]) && std::isfinite(st.radius) && st.radius > 0.f && st.radius <= 2000.f &&
                (st.p[0] != 0.f || st.p[2] != 0.f)) { st.made = made; storms.push_back(st); }   // not one still being built (st3 frame 607: at 0,0 with radius 2608)
        }
        for (int i = 0; i < (std::min)(made, 16); ++i) {
            const DWORD o = weather_tools::Dword(s + 0xbc + DWORD(i) * 0x30);
            Cloud c = {};
            if (!o || !weather_tools::Readable(o + 0x38, c.p, 12) || !weather_tools::Readable(o + 0x88, &c.scale, 4)) continue;
            if (!std::isfinite(c.p[0]) || !std::isfinite(c.p[1]) || !std::isfinite(c.p[2])) continue;
            if (!std::isfinite(c.scale) || c.scale <= 0.f || c.scale > 1000.f) c.scale = 1.f;
            c.object = o;
            clouds.push_back(c);
        }
    }
    if (!clouds.empty() && (objectSlot < 0 || (vbMode || vbAtCount) && vbObjects && vbSlot < 0 || weather_tools::logEvery > 0)) ReadFair(); else fair.clear();
}
// The cloud object being drawn is on the stack at a fixed depth above the DIP's return slot (learnt once: the first mist
// draw holding a storm cloud's object pointer whose vertices also centre nearest that cloud). Afterwards a mist draw is a
// storm's cloud exactly when that slot holds one of the live storms' cloud objects.
static LONG fairAtSlot = 0, stormAtSlot = 0, otherAtSlot = 0;   // since the last weather line (diagnostic)
static bool PositionCheck(const void* vertices, DWORD count, DWORD fvf, DWORD object, float* distance);
// Called for mist-class draws only (sky_time::IsMist).
static bool Recognise(const void* returnSlot, const void* vertices, DWORD count, DWORD fvf) {
    // In 2001 raster frames (tour key 'colour game') the storm's cloud is also kept out of the sky, so the reference shows it
    // where the game drew it (with the game's own blend: the display route below is not used there).
    if (!mode || clouds.empty() || AltNow() || !returnSlot) return false;
    const DWORD* slot = static_cast<const DWORD*>(returnSlot);
    if (objectSlot >= 0) {
        DWORD o = 0;
        if (!SafeCopy(&o, slot + objectSlot, 4)) return false;
        for (const Cloud& c : clouds) if (c.object == o) { ++stormAtSlot; ++matched; return true; }
        bool isFair = false;
        for (const Cloud& c : fair) if (c.object == o) { isFair = true; break; }
        if (isFair) ++fairAtSlot; else ++otherAtSlot;
        ++unmatched;
        return false;
    }
    DWORD window[256] = {};
    if (!SafeCopy(window, slot, sizeof(window))) return false;
    for (LONG k = 1; k < 256; ++k) for (const Cloud& c : clouds) if (window[k] == c.object) {
        float d = 0.f;
        if (!PositionCheck(vertices, count, fvf, c.object, &d)) continue;
        objectSlot = k;
        if (LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"storm-cloud\",\"object_slot\":%ld,\"distance\":%.1f,\"frame\":%ld}\n", k * 4, d, Frames); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock); }
        ++matched;
        return true;
    }
    ++unmatched;
    return false;
}
// The draw's vertices centre nearer this storm cloud object than any other cloud (storm or fair), and within its reach.
static bool PositionCheck(const void* vertices, DWORD count, DWORD fvf, DWORD object, float* distance) {
    const DWORD stride = TlStride(fvf);
    if (!stride || !vertices || !count) return false;
    const CpuCamera camera = CpuCamera::Read();
    if (!camera.valid) return false;
    float sum[3] = {}; int n = 0;
    for (DWORD k = 0; k < count && k < 1024; ++k) {
        TLVertex v;
        if (!SafeCopy(&v, static_cast<const unsigned char*>(vertices) + size_t(k) * stride, sizeof(v)) || !(v.rhw > 0.f)) continue;
        float w[3];
        if (!camera.Unproject(v.x, v.y, v.rhw, 0.f, w)) continue;
        for (int j = 0; j < 3; ++j) sum[j] += w[j];
        ++n;
    }
    if (!n) return false;
    float best = 1e30f; const Cloud* hit = nullptr;
    for (const Cloud& c : clouds) {
        const float dx = c.p[0] - sum[0] / float(n), dy = c.p[1] - sum[1] / float(n), dz = c.p[2] - sum[2] / float(n), d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d < best) { best = d; hit = &c; }
    }
    // A fair-weather cloud nearer than any storm cloud: not a storm's (their billboards can sit near one another).
    float bestFair = 1e30f;
    for (const Cloud& c : fair) {
        const float dx = c.p[0] - sum[0] / float(n), dy = c.p[1] - sum[1] / float(n), dz = c.p[2] - sum[2] / float(n);
        bestFair = (std::min)(bestFair, std::sqrt(dx * dx + dy * dy + dz * dz));
    }
    *distance = best;
    if (hit && hit->object == object && best <= 25.f * hit->scale + 40.f && best < bestFair) return true;
    nearestUnmatched = (std::min)(nearestUnmatched, best);
    return false;
}
} // namespace storm_clouds

// [weather] storm_shade=1 (28 Nov 2026, engine "storm dark"): the live storms to the renderer, so the land under a storm goes
// dark as in 2001 (rtx.bwStorm). How 2001 does it: each frame a storm's cloud routine 0x83FC90 registers a ground shadow patch
// (0x86CFF0(0x28, 1, s, 2, 0), when the detail setting CloudShadows [0xC381F4] is on) of strength
// s = (darkness +0x2C + c [0x8AB238]) x strength now +0xB4, capped at 1; 0x878C70 lowers the light byte of the covered terrain
// cells, so terrain and objects there take a darker vertex colour, which our path tracer divides out. Each frame (BeginScene)
// every live storm of the list [0xEEA37C] (next +0x3BC, dead +0x94) goes to the renderer as a data light (a point light the
// renderer never lights with, specular alpha 0.8125; storm_shade_slot.. , at most 8): position = the storm's centre now
// (+0xA0), range = its radius now (+0xB0), diffuse r = s (as 2001's patch; the strength ramps in and out over the storm's
// fade time, so the shadow fades in with the storm), g = the strength, b = the darkness. Not indoors. 0 = off (old).
// storm_shade_alt=A-B,... (diagnostic): camera frames where no storm is sent (the renderer's storm shade is then off).
namespace storm_shade {
static int mode = 0, slot = 240, active = 0;
static float c = NAN;   // [0x8AB238], read once (checked finite and within -1..2; else 0)
static LONG altFrom[32] = {}, altTo[32] = {}; static int altCount = 0;
static LONG sent = 0, logged = 0;
struct Storm { float p[3], radius, weight, strength, darkness, wind[2], rain; };
static Storm last[8]; static int lastCount = 0;
// [weather] wind=1 (29 Nov 2026, engine "wind and rainbow"; renderer rtx.bwWind / rtx.bwRainbow): each storm light also
// carries the storm's wind and rain in its ambient colour: r, g = its wind bytes x/z (+0x54/+0x55, signed: the bytes it
// writes into the weather map, 0x8400E0) x the map's wind scale [0x8AB620] (as the game's wind query 0x771B10 reads a cell)
// x the strength now; b = its rain byte (+0x51) / 100 x the strength now (0..1; a storm ending has less rain).
static int windMode = 0;
static bool AltNow() {
    if (!altCount) return false;
    const LONG f = bw_capture::CameraFrameNow();
    for (int k = 0; k < altCount; ++k) if (f >= altFrom[k] && f <= altTo[k]) return true;
    return false;
}
// The map's wind scale [0x8AB620] (the game's wind query multiplies a cell's wind bytes by it), read once; 0 if implausible.
static float MapWindScale() {
    static float scale = NAN;
    if (std::isfinite(scale)) return scale;
    float v = NAN;
    scale = weather_tools::Readable(0x008ab620, &v, 4) && std::isfinite(v) && v > 0.f && v < 100.f ? v : 0.f;
    if (LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"wind-scale\",\"scale\":%.5f,\"raw\":%.5f}\n", scale, v); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock); }
    return scale;
}
// [weather] wind=1: the world's wind to the renderer as a data light (point light at slot wind_slot, default 250, specular
// alpha 0.65625, never lit): diffuse r, g = the world climate's wind x / z (GWeather +0x4C / +0x50, the vector 0x774AA0 turns
// slowly between the season's limits each turn; the world climate is [game 0xD0195C + 0x250534], an embedded object or a
// pointer to one: either is taken when its vtable is GWeather's 0x8F9F9C), b = the map's wind scale. Not indoors, not in 2001
// raster frames. Logged in the weather2 line (log_every).
static int windSlot = 250; static bool windActive = false;
static float worldWind[2] = {}; static int worldWindFrom = 0;   // 0 none, 1 embedded, 2 pointer
static void WorldWind() {
    worldWindFrom = 0;
    const DWORD game = weather_tools::Dword(0x00d0195c);
    if (!game) return;
    DWORD climate = game + 0x250534;
    if (weather_tools::Dword(climate) != 0x008f9f9cu) {
        climate = weather_tools::Dword(game + 0x250534);
        if (!climate || weather_tools::Dword(climate) != 0x008f9f9cu) return;
        worldWindFrom = 2;
    } else worldWindFrom = 1;
    float w[2] = {};
    if (!weather_tools::Readable(climate + 0x4c, w, 8) || !std::isfinite(w[0]) || !std::isfinite(w[1]) || std::abs(w[0]) > 500.f || std::abs(w[1]) > 500.f) { worldWindFrom = 0; return; }
    worldWind[0] = w[0]; worldWind[1] = w[1];
}
static void WindLight(IDirect3DDevice7* device) {
    if (!windMode) return;
    bool send = false;
    if (!interior::Inside() && !BWTourGameColour && weather_tools::Dword(0x00edc350) != 0) { WorldWind(); send = worldWindFrom != 0; }
    const DWORD n = DWORD(windSlot);
    if (send) {
        D3DLIGHT7 light = {};
        light.dltType = D3DLIGHT_POINT;
        light.dcvDiffuse = {worldWind[0], worldWind[1], MapWindScale(), 1.f};
        light.dcvSpecular = {0.f, 0.f, 0.f, .65625f};   // the renderer's mark: the world wind (rtx.bwWind), never lit
        light.dvRange = 1.f;
        light.dvAttenuation0 = 1.f;
        reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device, n, &light);
        reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, n, TRUE);
        windActive = true;
    } else if (windActive) {
        reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, n, FALSE);
        windActive = false;
    }
}
static void Lights(IDirect3DDevice7* device) {
    WindLight(device);
    if (!mode) return;
    if (!std::isfinite(c)) {
        float v = NAN;
        c = weather_tools::Readable(0x008ab238, &v, 4) && std::isfinite(v) && v >= -1.f && v <= 2.f ? v : 0.f;
        if (LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"storm-shade\",\"c\":%.4f,\"raw\":%.4f,\"slot\":%d}\n", c, v, slot); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock); }
    }
    lastCount = 0;
    // Not in 2001 raster frames. Only the weather map is required (not LandLoaded: its game-object check is not met on the
    // playground maps, launch sm1); every read is checked (Readable).
    if (!interior::Inside() && !BWTourGameColour && !AltNow() && weather_tools::Dword(0x00edc350) != 0) {
        int guard = 0;
        for (DWORD s = weather_tools::Dword(0x00eea37c); s && guard < 64 && lastCount < 8; s = weather_tools::Dword(s + 0x3bc), ++guard) {
            DWORD dead = 1; Storm st = {};
            if (!weather_tools::Readable(s + 0x94, &dead, 4) || dead || !weather_tools::Readable(s + 0xa0, st.p, 12) || !weather_tools::Readable(s + 0xb0, &st.radius, 4) ||
                !weather_tools::Readable(s + 0xb4, &st.strength, 4) || !weather_tools::Readable(s + 0x2c, &st.darkness, 4)) continue;
            if (!std::isfinite(st.p[0]) || !std::isfinite(st.p[2]) || !std::isfinite(st.radius) || !(st.radius > 1.f) || st.radius > 20000.f ||
                !std::isfinite(st.strength) || !std::isfinite(st.darkness)) continue;
            st.weight = (std::max)(0.f, (std::min)(1.f, (st.darkness + c) * st.strength));
            if (!(st.weight > 0.f)) continue;
            st.wind[0] = st.wind[1] = st.rain = 0.f;
            signed char b[6] = {};
            if (windMode && weather_tools::Readable(s + 0x50, b, 6)) {
                const float k = (std::max)(0.f, (std::min)(1.f, st.strength));
                const float scale = MapWindScale();
                st.wind[0] = float(b[4]) * scale * k; st.wind[1] = float(b[5]) * scale * k;
                st.rain = (std::min)(1.f, float(static_cast<unsigned char>(b[1])) / 100.f) * k;
            }
            last[lastCount++] = st;
        }
    }
    for (int k = 0; k < (std::max)(lastCount, active); ++k) {
        const DWORD n = DWORD(slot + k);
        if (k < lastCount) {
            const Storm& st = last[k];
            D3DLIGHT7 light = {};
            light.dltType = D3DLIGHT_POINT;
            light.dcvDiffuse = {st.weight, (std::max)(0.f, st.strength), (std::max)(0.f, st.darkness), 1.f};
            light.dcvSpecular = {0.f, 0.f, 0.f, .8125f};   // the renderer's mark: a storm (rtx.bwStorm), never lit
            light.dcvAmbient = {st.wind[0], st.wind[1], st.rain, 1.f};   // [weather] wind (0 without it)
            light.dvPosition = {st.p[0], st.p[1], st.p[2]};
            light.dvRange = st.radius;
            light.dvAttenuation0 = 1.f;
            reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device, n, &light);
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, n, TRUE);
        } else {
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, n, FALSE);
        }
    }
    active = lastCount;
    if (lastCount) ++sent;
}
} // namespace storm_shade

// [weather] object_snow=0 (29 Nov 2026, engine "snow look"): the game's own snow on objects left out while the renderer
// draws the settled snow (surface_field, sky_time::fieldOwnsSnow). How 2001 does it (read in the decompilation): an object
// standing in snow (its snow amount, e.g. +0x58 for the generic mesh object of 0x80DB30, +0x1C in 0x7F7960, from the snow
// grid under it via 0x86CB80) is drawn twice: its ordinary pass, then (vfunc +0x124 from 0x80DB30; the pass-1 loop of
// 0x7F7960) the same primitives again with the snow texture [0xEDD394] (data\Textures\snow.raw) forced into stage 0 by
// the texture override [0xECA658] = 1 ([0xECA65C] = 255 - the amount as the alpha reference), alpha test, ONE/ZERO, ZFUNC
// EQUAL. The Z-equal test keeps the white to the pixels the first pass drew, so a tree's cards keep their cut-out shape.
// Remix has no such depth test: the second pass is another mesh over the first with the snow texture on every card's whole
// rectangle: on Land 2's conifers grey rectangles and big grey triangles (the near cards) round our 3D trees, and
// buildings washed grey. A draw while [0xECA658] = 1 whose stage-0 texture object [0xECA64C] is the snow texture
// [0xEDD394] is that pass ([0xECA658] = 1 alone is also the fade pass of 0x826470, alpha reference 10); it is dropped
// (the renderer's caps, rtx.bwSnowField, whiten the objects instead). The code at 0x7F7960 is checked first (another game
// version: nothing dropped, logged). 1 = as the game (default); the pass is also drawn in 2001 raster frames and
// surface_alt / object_snow_alt windows.
namespace object_snow {
static int mode = 1;
static int verified = 0;   // 0 unknown, 1 ok, 2 refused
static LONG dropped = 0, flagged = 0, notSnow = 0;
// object_snow_alt=A-B,... (diagnostic): camera frames where the game's pass is drawn (the installed look, for 'before' shots).
static LONG altFrom[256] = {}, altTo[256] = {}; static int altCount = 0;
static bool AltNow() {
    if (!altCount) return false;
    const LONG f = bw_capture::CameraFrameNow();
    for (int k = 0; k < altCount; ++k) if (f >= altFrom[k] && f <= altTo[k]) return true;
    return false;
}
static bool Verify() {
    if (verified) return verified == 1;
    static constexpr char headDigest[] = "0520b7af8b44ee19a6bbbe4ba313c44d8bd4b606a364fdcf110f6c807804296e";   // 0x7F7960: SUB ESP,1C; PUSH EBX; MOV EBX,ECX; MOV EAX,[EBX+10]
    unsigned char now[9] = {};
    const bool ok = weather_tools::Readable(0x007f7960, now, 9) && bw_signature::Matches(now, 9, headDigest);
    verified = ok ? 1 : 2;
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"object-snow\",\"verified\":%d,\"head\":\"%02x %02x %02x %02x\"}\n", ok ? 1 : 0, now[0], now[1], now[2], now[3]);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    return ok;
}
static bool Drop(IDirect3DDevice7*) {
    if (mode || !sky_time::fieldOwnsSnow || AltNow()) return false;
    // read in place (the game's own static data, always mapped): this test runs for every draw, and ReadProcessMemory
    // would be a system call per draw on the game thread
    if (*reinterpret_cast<const volatile DWORD*>(uintptr_t(0x00eca658)) != 1u || !Verify()) return false;
    const DWORD tex = weather_tools::Dword(0x00edd394);
    if (!tex) return false;
    ++flagged;
    // [0xECA64C]: the texture object bound to stage 0 (0x7ACE50 stores it there; the generic snow pass 0x80E9B5 sets it to
    // its argument, the snow texture handed over by 0x80DB30's vfunc +0x124 call).
    if (weather_tools::Dword(0x00eca64c) != tex) { ++notSnow; return false; }
    InterlockedIncrement(&dropped);
    return true;
}
} // namespace object_snow

// [weather] cloud_shadow=1 (29 Nov 2026, engine "cloud shadows"; user 28 Nov: fair-weather clouds casting drifting shadows
// "Yes, as long as the results don't seem like poor smudging"): the fair-weather clouds to the renderer, which cuts part
// of the direct sun where the sun's ray passes through a cloud (rtx.bwCloudShadow). The clouds (0x5E23F0, 0x5E25C0, read
// in the decompilation): [0xD1A270] an array of [0xD1A278] (at most 200) records of 0x14 bytes: u (along the drift axis),
// y (300..500), v, -, the mist object; world = (u c - v s + C, y, v c + u s + C), c = [0xBF33AC], s = [0xD1A27C] (one
// fixed axis), C = [0x92B2A8] (1280); 0x5E25C0 moves u by [0x92B2C8] (70) x [0x8AC418] (0.001) x [0xEA9EC0] a frame and
// wraps it at +-[0x92B2C4] (8000); a cloud's alpha is the cloud cover's alpha [0xBF3398] >> 24 x its fade at the ends of
// the drift (u below [0x92B2B4] or above [0x92B2AC], +-6000: (8000 - |u|) x [0x92B2B0] (0.1275), of 255); clouds 0 and 1
// are two big fixed ones far out (0xC0); the object's +0x88 is its size (13..50; 300 for those two). The constants are
// read from the game and checked once (else nothing is sent). Each frame (BeginScene) the clouds whose centre lies within
// the land's square plus cloud_shadow_margin go out as data lights (point lights the renderer never lights with,
// specular alpha 0.875; slots cloud_shadow_slot.. (400), at most 32, nearest the camera first): position = the cloud's
// centre, range = its shadow radius (cloud_shadow_size x its size), diffuse r = its weight (alpha / cloud_shadow_cover,
// at most 1), g = its size, b = its fade. Not indoors, not in 2001 raster frames. The billboards' real reach is measured
// from their draws (the game's screen vertices back to world) and logged (a cloud-shadow line every 600 frames) to check
// the size factor. 0 = off (old).
namespace cloud_shadow {
static int mode = 0, slot = 400, active = 0;
static float sizeFactor = 5.f, coverRef = .78f, margin = 2500.f;
static int constState = 0;   // 0 unknown, 1 ok, 2 refused
static float wrap = 8000.f, fadeLo = -6000.f, fadeHi = 6000.f, fadeScale = .1275f, centre = 1280.f;
struct Cloud { float p[3], radius, weight, size, fade; };
static Cloud list[200]; static int count = 0, sent = 0, nearLand = 0;
static DWORD cover = 0;
static double ratioSum = 0.0; static LONG ratioN = 0; static float ratioMin = 1e30f, ratioMax = 0.f;
static float lastObj[3] = {NAN, NAN, NAN}, lastCalc[3] = {NAN, NAN, NAN};
static bool Consts() {
    if (constState) return constState == 1;
    float v[5] = {};
    const bool ok = weather_tools::Readable(0x0092b2c4, &v[0], 4) && weather_tools::Readable(0x0092b2b4, &v[1], 4) &&
                    weather_tools::Readable(0x0092b2ac, &v[2], 4) && weather_tools::Readable(0x0092b2b0, &v[3], 4) &&
                    weather_tools::Readable(0x0092b2a8, &v[4], 4) &&
                    v[0] > 1000.f && v[0] < 100000.f && v[1] < 0.f && v[1] > -v[0] && v[2] > 0.f && v[2] < v[0] && v[3] > 0.f && v[3] < 10.f &&
                    std::isfinite(v[4]) && std::abs(v[4]) < 20000.f;
    if (ok) { wrap = v[0]; fadeLo = v[1]; fadeHi = v[2]; fadeScale = v[3]; centre = v[4]; }
    constState = ok ? 1 : 2;
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"cloud-shadow\",\"consts\":%d,\"wrap\":%.1f,\"fade\":[%.1f,%.1f,%.4f],\"centre\":%.1f}\n", ok ? 1 : 0, v[0], v[1], v[2], v[3], v[4]);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    return ok;
}
static void Read() {
    count = 0; nearLand = 0;
    if (!Consts()) return;
    const DWORD records = weather_tools::Dword(0x00d1a270), n = weather_tools::Dword(0x00d1a278);
    float c = 1.f, s = 0.f;
    if (!records || !n || n > 200 || !weather_tools::Readable(0x00bf33ac, &c, 4) || !weather_tools::Readable(0x00d1a27c, &s, 4) ||
        !std::isfinite(c) || !std::isfinite(s) || std::abs(c * c + s * s - 1.f) > .01f) return;
    cover = weather_tools::Dword(0x00bf3398) >> 24;
    for (DWORD i = 0; i < n; ++i) {
        float r[3] = {}; DWORD object = 0; float size = 0.f;
        if (!weather_tools::Readable(records + i * 0x14, r, 12) || !weather_tools::Readable(records + i * 0x14 + 0x10, &object, 4) || !object ||
            !weather_tools::Readable(object + 0x88, &size, 4)) continue;
        if (!std::isfinite(r[0]) || !std::isfinite(r[1]) || !std::isfinite(r[2]) || !std::isfinite(size) || size < 1.f || size > 1000.f) continue;
        float fade = 255.f;
        if (i < 2) fade = 192.f;
        else if (r[0] < fadeLo) fade = (r[0] + wrap) * fadeScale;
        else if (r[0] > fadeHi) fade = (wrap - r[0]) * fadeScale;
        fade = (std::max)(0.f, (std::min)(255.f, fade));
        Cloud& k = list[count];
        k.p[0] = r[0] * c - r[2] * s + centre; k.p[1] = r[1]; k.p[2] = r[2] * c + r[0] * s + centre;
        k.size = size; k.fade = fade;
        const float ev = sky_time::EvilFactor();
        k.radius = sizeFactor * size * (1.f + .35f * ev);
        k.weight = (std::min)(1.f, float(cover) / 255.f * fade / 255.f / (std::max)(coverRef, .01f) * (1.f + .55f * ev));
        if (i == 2) { memcpy(lastCalc, k.p, 12); if (!weather_tools::Readable(object + 0x38, lastObj, 12)) lastObj[0] = lastObj[1] = lastObj[2] = NAN; }
        ++count;
    }
}
static void Lights(IDirect3DDevice7* device) {
    if (!mode) return;
    int n = 0;
    struct Pick { float d; int i; };
    static Pick picks[200];
    if (!interior::Inside() && !BWTourGameColour && weather_tools::Dword(0x00edc350) != 0) {
        Read();
        float eye[3]; weather_tools::CameraPosition(eye);
        if (!std::isfinite(eye[0]) || !std::isfinite(eye[2])) eye[0] = eye[2] = 2560.f;
        for (int i = 0; i < count; ++i) {
            const Cloud& k = list[i];
            if (!(k.weight > .002f) || k.p[0] < -margin || k.p[2] < -margin || k.p[0] > 5120.f + margin || k.p[2] > 5120.f + margin) continue;
            const float dx = k.p[0] - eye[0], dz = k.p[2] - eye[2];
            picks[n++] = {dx * dx + dz * dz, i};
        }
        nearLand = n;
        std::sort(picks, picks + n, [](const Pick& a, const Pick& b) { return a.d < b.d; });
        n = (std::min)(n, 32);
    } else count = nearLand = 0;
    for (int k = 0; k < (std::max)(n, active); ++k) {
        const DWORD index = DWORD(slot + k);
        if (k < n) {
            const Cloud& c = list[picks[k].i];
            D3DLIGHT7 light = {};
            light.dltType = D3DLIGHT_POINT;
            light.dcvDiffuse = {c.weight, c.size, c.fade / 255.f, 1.f};
            light.dcvSpecular = {0.f, 0.f, 0.f, .875f};   // the renderer's mark: a fair-weather cloud (rtx.bwCloudShadow), never lit
            light.dvPosition = {c.p[0], c.p[1], c.p[2]};
            light.dvRange = c.radius;
            light.dvAttenuation0 = 1.f;
            reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device, index, &light);
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, index, TRUE);
        } else {
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, index, FALSE);
        }
    }
    active = n; sent = n;
}
// A mist-class draw (a cloud billboard): its four screen vertices back to world; the nearest cloud whose centre lies
// within half the billboard's reach gives the measured reach / size (logged; the shadows use cloud_shadow_size).
static LONG mistSeen = 0, mistVertices = 0;
static void Measure(DWORD fvf, const void* vertices, DWORD vertexCount) {
    if (!mode) return;
    ++mistSeen; mistVertices = LONG(vertexCount);
    if (!count || vertexCount < 3 || vertexCount > 64) return;
    const DWORD stride = TlStride(fvf);
    if (!stride || !vertices) return;
    const CpuCamera camera = CpuCamera::Read();
    if (!camera.valid) return;
    float w[64][3], m[3] = {};
    const int nv = int(vertexCount);
    for (int k = 0; k < nv; ++k) {
        TLVertex v;
        if (!SafeCopy(&v, static_cast<const unsigned char*>(vertices) + size_t(k) * stride, sizeof(v)) || !(v.rhw > 0.f) ||
            !camera.Unproject(v.x, v.y, v.rhw, 0.f, w[k])) return;
        for (int j = 0; j < 3; ++j) m[j] += w[k][j] / float(nv);
    }
    float reach = 0.f;
    for (int k = 0; k < nv; ++k) reach = (std::max)(reach, std::sqrt((w[k][0] - m[0]) * (w[k][0] - m[0]) + (w[k][1] - m[1]) * (w[k][1] - m[1]) + (w[k][2] - m[2]) * (w[k][2] - m[2])));
    if (!(reach > 1.f)) return;
    float best = 1e30f; const Cloud* hit = nullptr;
    for (int i = 0; i < count; ++i) {
        const Cloud& c = list[i];
        const float dx = c.p[0] - m[0], dy = c.p[1] - m[1], dz = c.p[2] - m[2], d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d < best) { best = d; hit = &c; }
    }
    if (!hit || best > .5f * reach) return;
    const float ratio = reach / hit->size;
    ratioSum += ratio; ++ratioN; ratioMin = (std::min)(ratioMin, ratio); ratioMax = (std::max)(ratioMax, ratio);
}
static void Log(LONG frame) {
    if (!LogFile || frame % 600) return;
    if (!mode && !object_snow::flagged) return;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"cloud-shadow\",\"frame\":%ld,\"camera_frame\":%ld,\"mode\":%d,\"clouds\":%d,\"near_land\":%d,\"sent\":%d,\"cover\":%lu,\"mist_draws\":[%ld,%ld],\"reach_per_size\":[%ld,%.2f,%.2f,%.2f],\"cloud2\":{\"calc\":[%.1f,%.1f,%.1f],\"object\":[%.1f,%.1f,%.1f]}",
        frame, bw_capture::CameraFrameNow(), mode, count, nearLand, sent, cover, mistSeen, mistVertices, ratioN, ratioN ? float(ratioSum / ratioN) : 0.f, ratioN ? ratioMin : 0.f, ratioMax,
        lastCalc[0], lastCalc[1], lastCalc[2], lastObj[0], lastObj[1], lastObj[2]);
    fprintf(LogFile, ",\"near\":[");
    for (int i = 0, shown = 0; i < count && shown < 6; ++i) {
        const Cloud& c = list[i];
        if (c.p[0] < -margin || c.p[2] < -margin || c.p[0] > 5120.f + margin || c.p[2] > 5120.f + margin) continue;
        fprintf(LogFile, "%s[%.0f,%.0f,%.0f,%.1f,%.0f,%.2f]", shown ? "," : "", c.p[0], c.p[1], c.p[2], c.size, c.fade, c.weight);
        ++shown;
    }
    fprintf(LogFile, "],\"object_snow\":[%ld,%ld,%ld]}\n", object_snow::dropped, object_snow::flagged, object_snow::notSnow);   // dropped, override draws, not the snow texture
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    ratioSum = 0.0; ratioN = 0; ratioMin = 1e30f; ratioMax = 0.f; object_snow::dropped = object_snow::flagged = object_snow::notSnow = 0; mistSeen = 0;
}
} // namespace cloud_shadow

// [weather] surface_field=N (29 Nov 2026, engine "snow and wet"; user 28 Nov: settled snow "Accumulating would be good,
// assuming it's performant", wet ground "If you think it's workable"): the ground's weather state to the renderer as a
// field over the land, for snow and wetness as material states (renderer rtx.bwSnowField / rtx.bwWetField).
// N bit 1 = snow, bit 2 = wet (3 = both). The carrier is a named shared memory block "Local\BWSurfaceFieldV1" (the
// renderer runs in the Remix bridge server, another process; a 128 x 128 field does not fit the data-light route) with
// a seqlock: header (64 bytes, layout below, mirrored in the renderer's rtx_bw_surface_field.cpp), then 128 x 128 cells
// of 4 floats (cell = 40 units, row = z / 40, column = x / 40, the game's own grids), then 512 x 512 bytes of the land's
// hollowness (one per 10-unit height grid point). Per cell:
//  x snow depth: the game's own snow depth grid [0xFA2918] (128 x 128 floats; storms add, 0x86C7A0 melts 2 per 2.4 s
//    everywhere), so where and how deep is the game's simulation;
//  y wetness 0..1: rises while it rains on the cell (full after wet_rise seconds of a full downpour) and dries linearly
//    over wet_dry seconds when the rain stops (the game has no wetness). The rain is what the live storms write into the
//    weather map (0x8400E0: each storm's rain byte +0x51 x strength now inside its radius now), taken from the storm list
//    because the map's cells are only refreshed when queried (stamp byte 7);
//  z rain now 0..1 (ripples);
//  w the highest ground in the cell (world y; objects far above it take no snow: the Hand, birds).
// Hollowness: 128 + 32 x the height grid's curvature (terrain_heights::Curvature: > 0 hollow), for puddles in low spots.
// With snow on, the game's painting of the snow into the colour pages is skipped (sky_time::fieldOwnsSnow; else the
// page went pale under our snow and was counted twice); in 2001 raster frames (tour key 'colour game'), surface_alt
// windows and indoors the block says "off" and the pages are the game's. surface_alt=A-B,... (diagnostic): camera frames
// shown as before (field off, page snow as the game). Option wet_rise=S (default 20), wet_dry=S (default 100),
// surface_every=N (frames between updates, default 2). 0 = off (old; nothing created).
namespace surface_field {
static int mode = 0;
static float wetRise = 20.f, wetDry = 100.f;
static int every = 2;
static LONG altFrom[256] = {}, altTo[256] = {}; static int altCount = 0;
struct Header {
    DWORD magic, version; volatile LONG seq; DWORD size;
    float cell, maxSnow, maxWet, maxRain;
    DWORD hollowSize; float hollowCell; DWORD hollowSeq, flags;   // flags: 1 snow, 2 wet, 4 off this frame
    DWORD frame, pad[3];
};
static_assert(sizeof(Header) == 64, "surface field header is 64 bytes");
#include "ScriptStreams.inc"
static const int N = 128, H = 512;
static HANDLE mapping = nullptr;
static unsigned char* view = nullptr;
static float wet[N * N] = {};
static float snow[N * N] = {};
static float groundTop[N * N] = {};
static LONG groundCount = -1; static DWORD groundFirst = 0;
static LARGE_INTEGER last = {};
static LONG updates = 0; static float lastMax[3] = {};
static bool AltNow() {
    if (!altCount) return false;
    const LONG f = bw_capture::CameraFrameNow();
    for (int k = 0; k < altCount; ++k) if (f >= altFrom[k] && f <= altTo[k]) return true;
    return false;
}
static bool Open() {
    if (view) return true;
    const DWORD bytes = DWORD(sizeof(Header) + size_t(N) * N * 16 + size_t(H) * H);
    mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, bytes, L"Local\\BWSurfaceFieldV1");
    if (!mapping) return false;
    view = static_cast<unsigned char*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, bytes));
    if (!view) { CloseHandle(mapping); mapping = nullptr; return false; }
    memset(view, 0, bytes);
    Header* h = reinterpret_cast<Header*>(view);
    h->magic = 0x46535742u; h->version = 1; h->size = N; h->cell = 40.f; h->hollowSize = H; h->hollowCell = 10.f; h->flags = 4;
    return true;
}
// The ground's highest point per 40-unit cell and the hollowness plane, from the whole land's heights (once per land).
static bool Ground(Header* h) {
    using namespace terrain_heights;
    if (filledCount <= 1 || (groundCount == filledCount && groundFirst == filledFirst)) return false;
    for (int i = 0; i < N * N; ++i) groundTop[i] = 0.f;
    for (int gz = 0; gz < Side; ++gz) for (int gx = 0; gx < Side; ++gx) {
        const float y = At(gx, gz);
        if (!std::isfinite(y)) continue;
        const int c = (std::min)(N - 1, gx / 4), r = (std::min)(N - 1, gz / 4);
        groundTop[r * N + c] = (std::max)(groundTop[r * N + c], y);
    }
    unsigned char* hollow = view + sizeof(Header) + size_t(N) * N * 16;
    for (int gz = 0; gz < H; ++gz) for (int gx = 0; gx < H; ++gx) {
        float v = 0.f;
        if (!Curvature(gx, gz, v) || !std::isfinite(v)) v = 0.f;
        hollow[gz * H + gx] = static_cast<unsigned char>((std::max)(0.f, (std::min)(255.f, 128.f + 32.f * v)));
    }
    groundCount = filledCount; groundFirst = filledFirst;
    ++h->hollowSeq;
    return true;
}
static void Update(LONG frame) {
    if (!mode || (every > 1 && frame % every)) return;
    if (!Open()) return;
    Header* h = reinterpret_cast<Header*>(view);
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    static LARGE_INTEGER freq = {}; if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    const float dt = last.QuadPart ? (std::min)(.25f, (std::max)(0.f, float(double(now.QuadPart - last.QuadPart) / double(freq.QuadPart)))) : 0.f;
    last = now;
    const bool off = BWTourGameColour || AltNow() || interior::Inside() || weather_tools::Dword(0x00edc350) == 0;
    sky_time::fieldOwnsSnow = (mode & 1) && !off;
    InterlockedIncrement(&h->seq);   // odd: writing
    MemoryBarrier();
    Ground(h);
    script_streams::Update(h,off);
    // Snow: the game's grid, checked (finite, 0..1000).
    float maxSnow = 0.f;
    const DWORD grid = weather_tools::Dword(0x00fa2918);
    if ((mode & 1) && grid && weather_tools::Readable(grid, snow, sizeof(snow))) {
        for (float& v : snow) { if (!std::isfinite(v) || v < 0.f) v = 0.f; else if (v > 1000.f) v = 1000.f; maxSnow = (std::max)(maxSnow, v); }
    } else memset(snow, 0, sizeof(snow));
    // Rain now: the live storms' rain inside their radius (as 0x8400E0 writes it into the weather map).
    static float rain[N * N];
    memset(rain, 0, sizeof(rain));
    float maxRain = 0.f, maxWet = 0.f;
    if (mode & 2) {
        int guard = 0;
        for (DWORD s = weather_tools::Dword(0x00eea37c); s && guard < 64; s = weather_tools::Dword(s + 0x3bc), ++guard) {
            DWORD dead = 1; float p[3] = {}, radius = 0.f, strength = 0.f; signed char b[6] = {};
            if (!weather_tools::Readable(s + 0x94, &dead, 4) || dead || !weather_tools::Readable(s + 0xa0, p, 12) ||
                !weather_tools::Readable(s + 0xb0, &radius, 4) || !weather_tools::Readable(s + 0xb4, &strength, 4) ||
                !weather_tools::Readable(s + 0x50, b, 6)) continue;
            if (!std::isfinite(p[0]) || !std::isfinite(p[2]) || !std::isfinite(radius) || radius < 1.f || radius > 20000.f || !std::isfinite(strength)) continue;
            const float amount = float(static_cast<unsigned char>(b[1])) / 100.f * (std::max)(0.f, (std::min)(1.f, strength));
            if (!(amount > .05f)) continue;   // the game draws no rain below byte 5
            const int c0 = (std::max)(0, int((p[0] - radius) / 40.f)), c1 = (std::min)(N - 1, int((p[0] + radius) / 40.f) + 1);
            const int r0 = (std::max)(0, int((p[2] - radius) / 40.f)), r1 = (std::min)(N - 1, int((p[2] + radius) / 40.f) + 1);
            for (int r = r0; r <= r1; ++r) for (int c = c0; c <= c1; ++c) {
                const float dx = c * 40.f - p[0], dz = r * 40.f - p[2], d = std::sqrt(dx * dx + dz * dz);
                if (d >= radius) continue;
                const float t = (std::min)(1.f, (std::max)(0.f, (radius - d) / (.15f * radius)));
                rain[r * N + c] = (std::min)(1.f, rain[r * N + c] + amount * t * t * (3.f - 2.f * t));
            }
        }
        for (int i = 0; i < N * N; ++i) {
            float& w = wet[i];
            if (rain[i] > 0.f) w = (std::min)(1.f, w + dt * rain[i] / (std::max)(wetRise, .1f));
            else w = (std::max)(0.f, w - dt / (std::max)(wetDry, .1f));
            maxWet = (std::max)(maxWet, w); maxRain = (std::max)(maxRain, rain[i]);
        }
    } else memset(wet, 0, sizeof(wet));
    float* out = reinterpret_cast<float*>(view + sizeof(Header));
    for (int i = 0; i < N * N; ++i) { out[4 * i] = snow[i]; out[4 * i + 1] = wet[i]; out[4 * i + 2] = rain[i]; out[4 * i + 3] = groundTop[i]; }
    h->maxSnow = maxSnow; h->maxWet = maxWet; h->maxRain = maxRain;
    h->flags = DWORD(mode & 3) | (off ? 4u : 0u);
    h->frame = DWORD(frame);
    MemoryBarrier();
    InterlockedIncrement(&h->seq);   // even: complete
    ++updates; lastMax[0] = maxSnow; lastMax[1] = maxWet; lastMax[2] = maxRain;
}
static void Configure(const wchar_t* configuration) {
    mode = (std::max)(0, (std::min)(3, int(GetPrivateProfileIntW(L"weather", L"surface_field", 0, configuration))));
    sky_time::fieldOwner = (mode & 1) != 0;
    if (mode) script_streams::Configure(configuration);
    every = (std::max)(1, (std::min)(60, int(GetPrivateProfileIntW(L"weather", L"surface_every", 2, configuration))));
    wchar_t v[64] = {};
    GetPrivateProfileStringW(L"weather", L"wet_rise", L"", v, 64, configuration);
    if (v[0]) { const float f = float(_wtof(v)); if (std::isfinite(f) && f > 0.f && f < 10000.f) wetRise = f; }
    GetPrivateProfileStringW(L"weather", L"wet_dry", L"", v, 64, configuration);
    if (v[0]) { const float f = float(_wtof(v)); if (std::isfinite(f) && f > 0.f && f < 10000.f) wetDry = f; }
    static wchar_t list[8192] = {};
    GetPrivateProfileStringW(L"weather", L"surface_alt", L"", list, 8192, configuration);
    altCount = 0;
    for (wchar_t* q = list; *q && altCount < 256;) {
        wchar_t* end = nullptr; const long a = wcstol(q, &end, 10);
        if (end == q || *end != L'-') break;
        const long b = wcstol(end + 1, &end, 10);
        altFrom[altCount] = a; altTo[altCount++] = b;
        q = end; while (*q == L',' || *q == L' ') ++q;
    }
}
} // namespace surface_field

// [weather] real_weather=1 (9 Dec 2026): reads <game>\weather-live.ini (written by tools/Update-RealWeather.ps1 from
// Open-Meteo's free keyless JSON API, mapped to Scripts\weatherinfo.lhw's 13 storm presets). If present and fresh
// (< real_weather_max_age seconds, default 7200 = 2 hours), gently drives a matching LH3DStorm and world wind; when
// real_weather=0 (default, keeps automated tours 100% deterministic), missing, or stale, falls back seamlessly to the
// game's native weather cycle.
namespace real_weather {
static bool enabled = false;
static long long maxAgeSec = 7200;
static DWORD activeStorm = 0;
static LONG lastCheckFrame = -10000;
static int lastStatus = 0;   // 0 none, 1 active, 2 fallback-missing, 3 fallback-stale
static long long UnixTimeNow() {
    FILETIME ft = {};
    GetSystemTimeAsFileTime(&ft);
    const unsigned long long ticks = (unsigned long long(ft.dwHighDateTime) << 32) | unsigned long long(ft.dwLowDateTime);
    return long long(ticks / 10000000ULL) - 11644473600LL;
}
static bool StormAlive(DWORD target) {
    if (!target) return false;
    int guard = 0;
    for (DWORD s = weather_tools::Dword(0x00eea37c); s && guard < 64; s = weather_tools::Dword(s + 0x3bc), ++guard) {
        if (s != target) continue;
        DWORD dead = 1;
        return weather_tools::Readable(s + 0x94, &dead, 4) && !dead;
    }
    return false;
}
static void NudgeWorldWind(float wx, float wz) {
    const DWORD game = weather_tools::Dword(0x00d0195c);
    if (!game) return;
    DWORD climate = game + 0x250534;
    if (weather_tools::Dword(climate) != 0x008f9f9cu) {
        climate = weather_tools::Dword(game + 0x250534);
        if (!climate || weather_tools::Dword(climate) != 0x008f9f9cu) return;
    }
    float w[2] = {};
    if (!weather_tools::Readable(climate + 0x4c, w, 8) || !std::isfinite(w[0]) || !std::isfinite(w[1])) return;
    w[0] += (wx - w[0]) * .25f;
    w[1] += (wz - w[1]) * .25f;
    SIZE_T done = 0;
    WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(climate + 0x4c)), w, 8, &done);
}
static void Tick(LONG frame) {
    if (!enabled || interior::Inside() || BWTourGameColour || !weather_tools::LandLoaded()) return;
    const LONG camera = bw_capture::CameraFrameNow();
    if (camera < 180) return;
    if (frame - lastCheckFrame < 600) return;
    lastCheckFrame = frame;
    wchar_t path[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, path, MAX_PATH)) return;
    if (wchar_t* slash = wcsrchr(path, L'\\')) *slash = 0;
    wcscat_s(path, L"\\weather-live.ini");
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        if (lastStatus != 2 && LogFile) {
            lastStatus = 2;
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"real-weather\",\"frame\":%ld,\"status\":\"fallback-missing\"}\n", frame);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
        return;
    }
    wchar_t buf[64] = {};
    GetPrivateProfileStringW(L"real_weather", L"updated_utc", L"", buf, 64, path);
    const long long updated = _wcstoi64(buf, nullptr, 10);
    const long long age = UnixTimeNow() - updated;
    if (updated <= 0 || age > maxAgeSec || age < -300) {
        if (lastStatus != 3 && LogFile) {
            lastStatus = 3;
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"real-weather\",\"frame\":%ld,\"status\":\"fallback-stale\",\"age_sec\":%lld}\n", frame, age);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
        return;
    }
    auto rf = [&](const wchar_t* key, float def, float lo, float hi) {
        wchar_t t[64] = {};
        GetPrivateProfileStringW(L"real_weather", key, L"", t, 64, path);
        if (!t[0]) return def;
        const float v = float(_wtof(t));
        return std::isfinite(v) ? (std::max)(lo, (std::min)(hi, v)) : def;
    };
    const int preset = int(GetPrivateProfileIntW(L"real_weather", L"preset", 0, path));
    const int rain = (std::max)(0, (std::min)(100, int(GetPrivateProfileIntW(L"real_weather", L"rain", 0, path))));
    const int snow = (std::max)(0, (std::min)(100, int(GetPrivateProfileIntW(L"real_weather", L"snow", 0, path))));
    const int clouds = (std::max)(0, (std::min)(16, int(GetPrivateProfileIntW(L"real_weather", L"clouds", 0, path))));
    const float darkness = rf(L"darkness", 0.f, 0.f, 1.f);
    const float cloudHeight = rf(L"cloud_height", 160.f, 60.f, 400.f);
    const float tempC = rf(L"temperature_c", 12.f, -50.f, 50.f);
    const float lightLo = rf(L"lightning_lo", 0.f, 0.f, 120.f);
    const float lightHi = rf(L"lightning_hi", 0.f, 0.f, 120.f);
    const float strikeLo = rf(L"strike_lo", 0.f, 0.f, 120.f);
    const float strikeHi = rf(L"strike_hi", 0.f, 0.f, 120.f);
    const float windX = rf(L"wind_x", 4.f, -40.f, 40.f);
    const float windZ = rf(L"wind_z", 0.f, -40.f, 40.f);
    const float radius = rf(L"radius", 1500.f, 200.f, 2500.f);
    NudgeWorldWind(windX, windZ);
    const bool wantStorm = rain > 0 || snow > 0 || darkness > .15f;
    if (wantStorm && !StormAlive(activeStorm) && weather_tools::CreatorOk()) {
        float cam[3]; weather_tools::CameraPosition(cam);
        const float sx = std::isfinite(cam[0]) && cam[0] > 0.f && cam[0] < 5120.f ? cam[0] : 2560.f;
        const float sz = std::isfinite(cam[2]) && cam[2] > 0.f && cam[2] < 5120.f ? cam[2] : 2560.f;
        alignas(4) unsigned char block[0x50] = {};
        auto put = [&](int off, float v) { memcpy(block + off, &v, 4); };
        put(0x00, sx); put(0x04, 300.f); put(0x08, sz);
        put(0x0C, radius); put(0x10, radius * 1.1f);
        put(0x14, 20.f); put(0x18, 600.f); put(0x1C, 1.f);
        memcpy(block + 0x20, &clouds, 4);
        put(0x24, darkness); put(0x28, cloudHeight); put(0x2C, 1.f);
        put(0x30, lightLo); put(0x34, lightHi); put(0x38, strikeLo); put(0x3C, strikeHi);
        put(0x40, 1.2f);
        block[0x48] = static_cast<unsigned char>(static_cast<signed char>(int(tempC)));
        block[0x49] = static_cast<unsigned char>(rain);
        block[0x4A] = static_cast<unsigned char>(snow);
        block[0x4B] = 100;
        block[0x4C] = static_cast<unsigned char>(static_cast<signed char>(int(windX)));
        block[0x4D] = static_cast<unsigned char>(static_cast<signed char>(int(windZ)));
        DWORD code = 0;
        void* s = weather_tools::CallCreator(block, &code);
        activeStorm = s && !code ? DWORD(uintptr_t(s)) : 0;
        if (LogFile) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"real-weather\",\"frame\":%ld,\"status\":\"spawned\",\"preset\":%d,\"rain\":%d,\"snow\":%d,\"darkness\":%.2f,\"clouds\":%d,\"storm\":\"%p\",\"age_sec\":%lld}\n",
                frame, preset, rain, snow, darkness, clouds, s, age);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
        lastStatus = 1;
    } else if (lastStatus != 1 && LogFile) {
        lastStatus = 1;
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"real-weather\",\"frame\":%ld,\"status\":\"active-clear\",\"preset\":%d,\"age_sec\":%lld}\n", frame, preset, age);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
static void Configure(const wchar_t* configuration) {
    enabled = GetPrivateProfileIntW(L"weather", L"real_weather", 0, configuration) != 0;
    wchar_t envBuf[16] = {};
    const DWORD envLen = GetEnvironmentVariableW(L"BW_REAL_WEATHER", envBuf, _countof(envBuf));
    if (envLen == 1 && envBuf[0] == L'0') enabled = false;
    else if (envLen == 1 && envBuf[0] == L'1') enabled = true;
    maxAgeSec = (std::max)(60LL, (long long)GetPrivateProfileIntW(L"weather", L"real_weather_max_age", 7200, configuration));
}
} // namespace real_weather

namespace weather_tools {
static void LogWeather(LONG frame) {
    if (!LogFile || logEvery <= 0 || frame % logEvery != 0) return;
    float cam[3]; CameraPosition(cam);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"weather\",\"frame\":%ld,\"camera_frame\":%ld,\"camera\":[%.1f,%.1f,%.1f]", frame, bw_capture::CameraFrameNow(), cam[0], cam[1], cam[2]);
    // the storm list [0xEEA37C] (next at +0x3BC): position now +0xA0, radius now +0xB0, age +0x58, life +0x20,
    // strength +0x24 (now +0xB4), darkness +0x2C, bytes +0x50..+0x55, dead +0x94
    int storms = 0;
    fprintf(LogFile, ",\"storms\":[");
    for (DWORD s = Dword(0x00eea37c); s && storms < 64; s = Dword(s + 0x3bc), ++storms) {
        if (storms >= 6) continue;
        float p[3] = {}, f[6] = {}; signed char b[6] = {}; DWORD dead = 0;
        Readable(s + 0xa0, p, 12); Readable(s + 0xb0, &f[0], 4); Readable(s + 0x58, &f[1], 4); Readable(s + 0x20, &f[2], 4);
        Readable(s + 0xb4, &f[3], 4); Readable(s + 0x2c, &f[4], 4); Readable(s + 0x50, b, 6); Readable(s + 0x94, &dead, 4);
        float timer[2] = {}; Readable(s + 0x98, timer, 8);
        fprintf(LogFile, "%s{\"at\":[%.0f,%.0f,%.0f],\"radius\":%.0f,\"age\":%.1f,\"life\":%.0f,\"strength\":%.2f,\"darkness\":%.2f,\"bytes\":[%d,%d,%d,%d,%d,%d],\"dead\":%lu,\"lightning_timers\":[%.2f,%.2f]}",
            storms ? "," : "", p[0], p[1], p[2], f[0], f[1], f[2], f[3], f[4], b[0], b[1], b[2], b[3], b[4], b[5], dead, timer[0], timer[1]);
    }
    fprintf(LogFile, "],\"storm_count\":%d", storms);
    if (std::isfinite(cam[0]) && std::isfinite(cam[2])) {
        const int cx = int(std::floor(cam[0] / 40.f)), cz = int(std::floor(cam[2] / 40.f));
        signed char cell[8] = {}; float depth = NAN;
        if (cx >= 0 && cz >= 0 && cx < 128 && cz < 128) {
            const DWORD map = Dword(0x00edc350); if (map) Readable(map + DWORD(cz * 128 + cx) * 8, cell, 8);
            const DWORD snow = Dword(0x00fa2918); if (snow) Readable(snow + DWORD(cz * 128 + cx) * 4, &depth, 4);
        }
        unsigned char stamp = 0; Readable(0x00edc340, &stamp, 1);
        fprintf(LogFile, ",\"cell\":[%d,%d],\"temperature\":%d,\"cell_rain\":%d,\"cell_snow\":%d,\"b3\":%d,\"wind\":[%d,%d],\"snow_byte\":%d,\"stamp\":[%u,%u],\"snow_depth\":%.2f",
            cx, cz, cell[0], cell[1], cell[2], cell[3], cell[4], cell[5], int(static_cast<unsigned char>(cell[6])), unsigned(static_cast<unsigned char>(cell[7])), unsigned(stamp), depth);
    }
    float top = NAN; Readable(0x00c38e10, &top, 4);
    const double nl = rain_lines::lines > 0 ? double(rain_lines::lines) : 1.0;
    fprintf(LogFile, ",\"flash\":[%ld,%.2f],\"rain_top\":%.1f,\"rain\":{\"mode\":%d,\"draws\":%ld,\"lines\":%ld,\"quads\":%ld,\"length_px\":%.1f,\"slant\":%.3f,\"alpha\":%.3f,\"colour\":[%.0f,%.0f,%.0f],\"flushes\":%ld,\"cpu_ms\":%.2f,\"walk_ms\":%.2f,\"submit_ms\":%.2f},\"snow_flake_draws\":%ld}\n",
        flashFrames, flashMax, top, rain_lines::Active() ? rain_lines::mode : 0, rain_lines::draws, rain_lines::lines, rain_lines::quads, rain_lines::sumLen / nl, rain_lines::sumSlant / nl,
        rain_lines::sumAlpha / nl, rain_lines::sumColour[0] / nl, rain_lines::sumColour[1] / nl, rain_lines::sumColour[2] / nl, rain_lines::flushes, rain_lines::cpuMs, rain_lines::walkMs, rain_lines::submitMs, snow_flakes::draws);
    fprintf(LogFile, "{\"event\":\"weather2\",\"frame\":%ld,\"camera_frame\":%ld,\"flash_screen\":{\"mode\":%d,\"frames\":%ld,\"level_max\":%.3f,\"game_max\":%.3f,\"draws\":%ld,\"light\":[%d,%ld,%ld,%.3f,%.0f,%.0f,%.0f]},\"flakes\":{\"mode\":%d,\"flakes\":%ld,\"grid\":%ld,\"flushes\":%ld},\"storm_shade\":{\"mode\":%d,\"frames\":%ld,\"n\":%d,\"weight\":%.3f,\"strength\":%.3f,\"radius\":%.0f},\"storm_clouds\":{\"mode\":%d,\"fair\":%zu,\"objects\":%zu,\"matched\":%ld,\"unmatched\":%ld,\"nearest_unmatched\":%.1f,\"slot\":[%ld,%ld,%ld,%ld]}}\n",
        frame, bw_capture::CameraFrameNow(), weather_flash::mode, weather_flash::frames, weather_flash::levelMax, weather_flash::intensityMax, weather_flash::draws,
        weather_flash::lightMode, weather_flash::lightFrames, weather_flash::lightSets, weather_flash::lightMax, weather_flash::lightAt[0], weather_flash::lightAt[1], weather_flash::lightAt[2],
        snow_flakes::mode, snow_flakes::flakes, snow_flakes::gridFlakes, snow_flakes::blobFlushes, storm_shade::mode, storm_shade::sent, storm_shade::lastCount,
        storm_shade::lastCount ? storm_shade::last[0].weight : 0.f, storm_shade::lastCount ? storm_shade::last[0].strength : 0.f, storm_shade::lastCount ? storm_shade::last[0].radius : 0.f, storm_clouds::mode, storm_clouds::fair.size(), storm_clouds::clouds.size(), storm_clouds::matched, storm_clouds::unmatched,
        storm_clouds::nearestUnmatched < 1e29f ? storm_clouds::nearestUnmatched : -1.f,
        storm_clouds::objectSlot * 4, storm_clouds::stormAtSlot, storm_clouds::fairAtSlot, storm_clouds::otherAtSlot);
    fprintf(LogFile, "{\"event\":\"surface-field\",\"frame\":%ld,\"camera_frame\":%ld,\"mode\":%d,\"updates\":%ld,\"max\":[%.2f,%.3f,%.3f],\"owns_page_snow\":%d,\"ground_land\":%ld,\"cam_cell\":[%.2f,%.3f,%.3f,%.1f]}\n",
        frame, bw_capture::CameraFrameNow(), surface_field::mode, surface_field::updates, surface_field::lastMax[0], surface_field::lastMax[1], surface_field::lastMax[2],
        sky_time::fieldOwnsSnow ? 1 : 0, surface_field::groundCount,
        [&] { const int cx = int(cam[0] / 40.f + .5f), cz = int(cam[2] / 40.f + .5f); return cx >= 0 && cz >= 0 && cx < 128 && cz < 128 ? surface_field::snow[cz * 128 + cx] : -1.f; }(),
        [&] { const int cx = int(cam[0] / 40.f + .5f), cz = int(cam[2] / 40.f + .5f); return cx >= 0 && cz >= 0 && cx < 128 && cz < 128 ? surface_field::wet[cz * 128 + cx] : -1.f; }(),
        0.f, 0.f);
    if (storm_shade::windMode)   // [weather] wind
        fprintf(LogFile, "{\"event\":\"wind\",\"frame\":%ld,\"camera_frame\":%ld,\"world\":[%.3f,%.3f],\"from\":%d,\"map_scale\":%.5f,\"storm0\":[%.3f,%.3f,%.3f]}\n",
            frame, bw_capture::CameraFrameNow(), storm_shade::worldWind[0], storm_shade::worldWind[1], storm_shade::worldWindFrom, storm_shade::MapWindScale(),
            storm_shade::lastCount ? storm_shade::last[0].wind[0] : 0.f, storm_shade::lastCount ? storm_shade::last[0].wind[1] : 0.f, storm_shade::lastCount ? storm_shade::last[0].rain : 0.f);
    surface_field::updates = 0;
    storm_clouds::stormAtSlot = storm_clouds::fairAtSlot = storm_clouds::otherAtSlot = 0;
    weather_flash::frames = weather_flash::draws = 0; weather_flash::levelMax = weather_flash::intensityMax = 0.f;
    weather_flash::lightFrames = weather_flash::lightSets = 0; weather_flash::lightMax = 0.f;
    snow_flakes::flakes = snow_flakes::gridFlakes = snow_flakes::blobFlushes = 0; storm_shade::sent = 0;
    storm_clouds::matched = storm_clouds::unmatched = 0; storm_clouds::nearestUnmatched = 1e30f;
    rain_lines::flushes = 0; rain_lines::cpuMs = rain_lines::walkMs = rain_lines::submitMs = 0; flashFrames = 0; flashMax = 0.f;
    snow_flakes::draws = 0;
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    rain_rich::LogLine(frame);
    rain_lines::draws = rain_lines::lines = rain_lines::quads = 0; rain_lines::sumLen = rain_lines::sumSlant = rain_lines::sumAlpha = 0;
    for (double& c : rain_lines::sumColour) c = 0;
}
static void BeginFrame(LONG frame) {
    if (requestCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int i = 0; i < requestCount; ++i) {
            StormRequest& r = requests[i];
            if (r.done || camera < r.frame || !LandLoaded()) continue;
            MakeStorm(r);
        }
    }
    if (rainOverOn && LandLoaded()) RainOver();
    real_weather::Tick(frame);
    if (snow_flakes::mode && frame % 30 == 0) {   // snow_flakes: search the stack only while it snows under the camera
        float cam[3]; CameraPosition(cam);
        signed char cell[8] = {};
        const DWORD map = Dword(0x00edc350);
        if (map && std::isfinite(cam[0]) && cam[0] >= 0.f && cam[2] >= 0.f && cam[0] < 5120.f && cam[2] < 5120.f)
            Readable(map + DWORD(int(cam[2] / 40.f) * 128 + int(cam[0] / 40.f)) * 8, cell, 8);
        snow_flakes::snowNear = cell[2] > 5;
    }
    if (logEvery > 0) {   // [0xEDC374]: the game's full-screen grey quad level (an int, 0..90; alignment-driven, not lightning)
        int raw = 0; Readable(0x00edc374, &raw, 4);
        if (raw > 0) { ++flashFrames; flashMax = (std::max)(flashMax, float(raw)); }
    }
    snow_flakes::Discard();   // [weather] snow_flakes=2: a batch is never carried into the next frame
    if ((weather_flash::mode || weather_flash::lightMode || rain_rich::mode || logEvery > 0) && Dword(0x00eea37c)) { float eye[3]; CameraPosition(eye); weather_flash::Read(eye); }
    else { weather_flash::level = weather_flash::raw = 0.f; weather_flash::flashCount = 0; }
    if (storm_clouds::mode) storm_clouds::Read();
    surface_field::Update(frame);   // [weather] surface_field
    LogWeather(frame);
    cloud_shadow::Log(frame);   // [weather] cloud_shadow, object_snow
}
// At EndScene: the batched flakes, then the lightning flash over everything drawn.
static void EndScene(IDirect3DDevice7* d) {
    if (rain_lines::Pending()) rain_lines::Flush(d);
    if (::storm_cloud_vb::Pending()) ::storm_cloud_vb::Flush(d);   // [weather] storm_cloud_vb batch
    rain_rich::Draw(d);   // [weather] rain_rich (RainRich.inc)
    if (snow_flakes::Pending()) snow_flakes::Flush(d);
    weather_flash::Draw(d);
}
static void Configure(const wchar_t* configuration) {
    wchar_t text[512] = {};
    GetPrivateProfileStringW(L"weather", L"storm_at", L"", text, 512, configuration);
    requestCount = 0;
    for (wchar_t* q = text; *q && requestCount < 8;) {
        StormRequest r;
        wchar_t kind[8] = {};
        float x, z, rad, dark;
        if (swscanf_s(q, L"%f,%f,%f,%7[a-z],%f", &x, &z, &rad, kind, unsigned(_countof(kind)), &dark) != 5) break;
        r.x = x; r.z = z; r.radius = (std::max)(10.f, (std::min)(2000.f, rad)); r.darkness = (std::max)(0.f, (std::min)(1.f, dark));
        r.snow = !_wcsicmp(kind, L"snow");
        wchar_t* end = wcschr(q, L';');
        wchar_t* at = wcschr(q, L'@');
        if (at && (!end || at < end)) r.frame = (std::max)(1L, wcstol(at + 1, nullptr, 10));
        wchar_t* tilde = wcschr(q, L'~');   // 29 Nov 2026: ~L = this storm's life in seconds (default storm_life)
        if (tilde && (!end || tilde < end)) { const float l = float(_wtof(tilde + 1)); if (std::isfinite(l) && l > 1.f) r.life = l; }
        if (std::isfinite(r.x) && std::isfinite(r.z)) requests[requestCount++] = r;
        if (!end) break;
        q = end + 1;
    }
    GetPrivateProfileStringW(L"weather", L"storm_life", L"", text, 64, configuration);
    if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v) && v > 1.f) stormLife = v; }
    stormClouds = (std::max)(0, (std::min)(16, int(GetPrivateProfileIntW(L"weather", L"storm_clouds", 8, configuration))));
    GetPrivateProfileStringW(L"weather", L"storm_lightning", L"", text, 64, configuration);
    if (text[0]) swscanf_s(text, L"%f,%f", &lightning[0], &lightning[1]);
    GetPrivateProfileStringW(L"weather", L"storm_strikes", L"", text, 64, configuration);
    if (text[0]) swscanf_s(text, L"%f,%f", &strikes[0], &strikes[1]);
    GetPrivateProfileStringW(L"weather", L"rain_over", L"", text, 128, configuration);
    rainOverOn = text[0] && swscanf_s(text, L"%f,%f,%f,%f,%f", &rainOver[0], &rainOver[1], &rainOver[2], &rainOver[3], &rainOver[4]) == 5 && rainOver[2] > 0.f;
    logEvery = LONG(GetPrivateProfileIntW(L"weather", L"log_every", 0, configuration));
    rain_lines::mode = (std::max)(0, (std::min)(2, int(GetPrivateProfileIntW(L"weather", L"rain_lines", 0, configuration))));
    snow_flakes::mode = (std::max)(0, (std::min)(2, int(GetPrivateProfileIntW(L"weather", L"snow_flakes", 0, configuration))));
    auto readAlt = [&](const wchar_t* key, LONG* from, LONG* to, int& count) {
        wchar_t list[1024] = {};
        GetPrivateProfileStringW(L"weather", key, L"", list, 1024, configuration);
        count = 0;
        for (wchar_t* q = list; *q && count < 32;) {
            wchar_t* end = nullptr; const long a = wcstol(q, &end, 10);
            if (end == q || *end != L'-') break;
            const long b = wcstol(end + 1, &end, 10);
            from[count] = a; to[count++] = b;
            q = end; while (*q == L',' || *q == L' ') ++q;
        }
    };
    auto readFloat = [&](const wchar_t* key, float& out, float lo, float hi) {
        wchar_t v[64] = {};
        GetPrivateProfileStringW(L"weather", key, L"", v, 64, configuration);
        if (v[0]) { const float f = float(_wtof(v)); if (std::isfinite(f) && f >= lo && f <= hi) out = f; }
    };
    readFloat(L"snow_cell", snow_flakes::cellPx, 1.f, 64.f);
    readFloat(L"snow_night_white", snow_flakes::nightWhite, 0.f, 1.f);
    snow_flakes::passes = (std::max)(1, (std::min)(4, int(GetPrivateProfileIntW(L"weather", L"snow_passes", 1, configuration))));
    GetPrivateProfileStringW(L"weather", L"snow_day_gain", L"", text, 64, configuration);
    if (text[0]) {
        float g[3] = {1.f, -1.f, 1.f};
        swscanf_s(text, L"%f,%f,%f", &g[0], &g[1], &g[2]);
        if (!(g[1] >= 0.f)) g[1] = g[0];
        snow_flakes::dayGain = (std::max)(0.f, (std::min)(4.f, g[0])); snow_flakes::duskGain = (std::max)(0.f, (std::min)(4.f, g[1]));
        snow_flakes::nightGain = (std::max)(0.f, (std::min)(16.f, g[2]));
    }
    GetPrivateProfileStringW(L"weather", L"snow_alpha_dn", L"", text, 64, configuration);
    if (text[0]) {
        float a[3] = {1.f, 1.f, 1.f};
        if (swscanf_s(text, L"%f,%f,%f", &a[0], &a[1], &a[2]) == 3) for (int k = 0; k < 3; ++k) snow_flakes::alphaBy[k] = (std::max)(0.f, (std::min)(4.f, a[k]));
    }
    readAlt(L"snow_free_alt", snow_flakes::freeFrom, snow_flakes::freeTo, snow_flakes::freeCount);
    readFloat(L"snow_size", snow_flakes::sizeScale, .05f, 1.f);
    readFloat(L"snow_max_px", snow_flakes::maxPx, 0.f, 4096.f);
    readFloat(L"snow_min_px", snow_flakes::minPx, 0.f, 4096.f);
    readFloat(L"snow_copies", snow_flakes::copies, 1.f, 4.f);
    readAlt(L"snow_size_alt", snow_flakes::sizeFrom, snow_flakes::sizeTo, snow_flakes::sizeCount);
    for (int k = 0; k < 2; ++k) {
        snow_flakes::Variant& v = snow_flakes::variants[k];
        const wchar_t* key = k ? L"snow_var2" : L"snow_var1";
        const wchar_t* altKey = k ? L"snow_var2_alt" : L"snow_var1_alt";
        v.count = 0;
        GetPrivateProfileStringW(L"weather", key, L"", text, 64, configuration);
        // day, dusk, passes, alpha[, night gain, night white (28 Nov)[, size, max px, copies, min px (4 Dec)]]; < 0 = as configured
        float g[10] = {1.f, 1.f, 1.f, 1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f};
        if (text[0] && swscanf_s(text, L"%f,%f,%f,%f,%f,%f,%f,%f,%f,%f", &g[0], &g[1], &g[2], &g[3], &g[4], &g[5], &g[6], &g[7], &g[8], &g[9]) >= 4) {
            v.minPx = g[9] >= 0.f ? (std::min)(4096.f, g[9]) : -1.f;
            v.size = g[6] >= 0.f ? (std::max)(.05f, (std::min)(1.f, g[6])) : -1.f; v.maxPx = g[7] >= 0.f ? (std::min)(4096.f, g[7]) : -1.f;
            v.copies = g[8] >= 1.f ? (std::min)(4.f, g[8]) : -1.f;
            v.night = g[4] >= 0.f ? (std::min)(16.f, g[4]) : -1.f; v.white = g[5] >= 0.f ? (std::min)(1.f, g[5]) : -1.f;
            v.day = (std::max)(0.f, (std::min)(4.f, g[0])); v.dusk = (std::max)(0.f, (std::min)(4.f, g[1]));
            v.passes = (std::max)(1, (std::min)(4, int(g[2] + .5f))); v.alpha = g[3] < 0.f ? -1.f : (std::min)(8.f, g[3]);   // < 0: the configured alpha (snow_alpha x snow_alpha_dn)
            readAlt(altKey, v.from, v.to, v.count);
        }
    }
    weather_flash::mode = GetPrivateProfileIntW(L"weather", L"flash", 0, configuration) != 0 ? 1 : 0;
    readFloat(L"flash_gain", weather_flash::gain, 0.f, 16.f);
    readFloat(L"flash_peak", weather_flash::peakNight, 0.f, 1.f);
    weather_flash::peakDay = weather_flash::peakNight;
    readFloat(L"flash_day_peak", weather_flash::peakDay, 0.f, 1.f);
    readFloat(L"flash_reach", weather_flash::reach, 1.f, 20.f);
    readAlt(L"flash_alt", weather_flash::altFrom, weather_flash::altTo, weather_flash::altCount);
    weather_flash::lightMode = GetPrivateProfileIntW(L"weather", L"flash_light", 0, configuration) != 0 ? 1 : 0;
    weather_flash::lightSlot = (std::max)(1, (std::min)(1000, int(GetPrivateProfileIntW(L"weather", L"flash_light_slot", 250, configuration))));
    readFloat(L"flash_light_radius", weather_flash::lightRadius, 1.f, 999.f);
    readFloat(L"flash_light_lift", weather_flash::lightLift, -1000.f, 2000.f);
    readFloat(L"flash_light_spread", weather_flash::lightSpread, 0.f, 2.f);
    readFloat(L"flash_light_gain", weather_flash::lightGain, 0.f, 16.f);
    readFloat(L"flash_veil", weather_flash::veil, 0.f, 1.f);
    readAlt(L"flash_light_alt", weather_flash::lightAltFrom, weather_flash::lightAltTo, weather_flash::lightAltCount);
    rain_rich::Configure(configuration);
    readFloat(L"flash_var_day_peak", weather_flash::varPeakDay, 0.f, 1.f);
    readAlt(L"flash_var_alt", weather_flash::varFrom, weather_flash::varTo, weather_flash::varCount);
    storm_clouds::mode = GetPrivateProfileIntW(L"weather", L"storm_cloud_world", 0, configuration) != 0 ? 1 : 0;
    surface_field::Configure(configuration);
    real_weather::Configure(configuration);
    object_snow::mode = GetPrivateProfileIntW(L"weather", L"object_snow", 1, configuration) != 0 ? 1 : 0;
    {
        static wchar_t list[8192] = {};
        GetPrivateProfileStringW(L"weather", L"object_snow_alt", L"", list, 8192, configuration);
        object_snow::altCount = 0;
        for (wchar_t* q = list; *q && object_snow::altCount < 256;) {
            wchar_t* end = nullptr; const long a = wcstol(q, &end, 10);
            if (end == q || *end != L'-') break;
            const long b = wcstol(end + 1, &end, 10);
            object_snow::altFrom[object_snow::altCount] = a; object_snow::altTo[object_snow::altCount++] = b;
            q = end; while (*q == L',' || *q == L' ') ++q;
        }
    }
    cloud_shadow::mode = GetPrivateProfileIntW(L"weather", L"cloud_shadow", 0, configuration) != 0 ? 1 : 0;
    cloud_shadow::slot = (std::max)(1, (std::min)(1000, int(GetPrivateProfileIntW(L"weather", L"cloud_shadow_slot", 400, configuration))));
    {
        wchar_t v[64] = {};
        GetPrivateProfileStringW(L"weather", L"cloud_shadow_size", L"", v, 64, configuration);
        if (v[0]) { const float f = float(_wtof(v)); if (std::isfinite(f) && f > 0.f && f < 100.f) cloud_shadow::sizeFactor = f; }
        GetPrivateProfileStringW(L"weather", L"cloud_shadow_cover", L"", v, 64, configuration);
        if (v[0]) { const float f = float(_wtof(v)); if (std::isfinite(f) && f > .01f && f <= 1.f) cloud_shadow::coverRef = f; }
        GetPrivateProfileStringW(L"weather", L"cloud_shadow_margin", L"", v, 64, configuration);
        if (v[0]) { const float f = float(_wtof(v)); if (std::isfinite(f) && f >= 0.f && f < 20000.f) cloud_shadow::margin = f; }
    }
    storm_shade::mode = GetPrivateProfileIntW(L"weather", L"storm_shade", 0, configuration) != 0 ? 1 : 0;
    storm_shade::windMode = GetPrivateProfileIntW(L"weather", L"wind", 0, configuration) != 0 ? 1 : 0;
    storm_shade::windSlot = (std::max)(1, (std::min)(1000, int(GetPrivateProfileIntW(L"weather", L"wind_slot", 250, configuration))));
    storm_shade::slot = (std::max)(1, (std::min)(1000, int(GetPrivateProfileIntW(L"weather", L"storm_shade_slot", 240, configuration))));
    readAlt(L"storm_shade_alt", storm_shade::altFrom, storm_shade::altTo, storm_shade::altCount);
    readFloat(L"rain_var", rain_lines::varAlpha, 0.f, 8.f);
    readAlt(L"rain_var_alt", rain_lines::varFrom, rain_lines::varTo, rain_lines::varCount);
    readAlt(L"storm_cloud_alt", storm_clouds::altFrom, storm_clouds::altTo, storm_clouds::altCount);
    storm_clouds::vbMode = (std::max)(0, (std::min)(5, int(GetPrivateProfileIntW(L"weather", L"storm_cloud_vb", 0, configuration))));
    readFloat(L"storm_cloud_vb_alpha_alt", storm_clouds::vbAlphaAlt, 0.f, 16.f);
    storm_clouds::vbExact = GetPrivateProfileIntW(L"weather", L"storm_cloud_vb_exact", 0, configuration) != 0 ? 1 : 0;
    readFloat(L"storm_cloud_vb_strength", storm_clouds::vbStrength, 0.05f, 4.f);
    {   // [weather] storm_cloud_vb_log=A-B (diagnostic)
        wchar_t t[64] = {}; GetPrivateProfileStringW(L"weather", L"storm_cloud_vb_log", L"", t, 64, configuration);
        wchar_t* e = nullptr; const long a = wcstol(t, &e, 10);
        if (e != t && *e == L'-') { storm_clouds::vbLogFrom = a; storm_clouds::vbLogTo = wcstol(e + 1, nullptr, 10); }
    }
    readFloat(L"storm_cloud_vb_reach", storm_clouds::vbReach, 0.f, 10.f);
    storm_clouds::vbObjects = GetPrivateProfileIntW(L"weather", L"storm_cloud_vb_objects", 0, configuration) != 0 ? 1 : 0;
    readFloat(L"storm_cloud_vb_lift", storm_clouds::vbLift, -100.f, 1000.f);
    {   // [weather] storm_cloud_vb_at=A-B:M,... (diagnostic)
        wchar_t t[512] = {}; GetPrivateProfileStringW(L"weather", L"storm_cloud_vb_at", L"", t, 512, configuration);
        storm_clouds::vbAtCount = 0;
        for (wchar_t* q = t; *q && storm_clouds::vbAtCount < 16;) {
            wchar_t* e = nullptr; const long a = wcstol(q, &e, 10);
            if (e == q || *e != L'-') break;
            const long b = wcstol(e + 1, &e, 10);
            if (*e != L':') break;
            const long m = wcstol(e + 1, &e, 10);
            storm_clouds::vbAtFrom[storm_clouds::vbAtCount] = a; storm_clouds::vbAtTo[storm_clouds::vbAtCount] = b; storm_clouds::vbAtMode[storm_clouds::vbAtCount++] = int(m);
            q = e; while (*q == L',' || *q == L' ') ++q;
        }
    }
    blend_display::Scope::forcePasses = (std::max)(1, (std::min)(3, int(GetPrivateProfileIntW(L"weather", L"storm_cloud_passes", 1, configuration))));
    // [weather] over_mark=1 (28 Nov 2026, "weather round 3"): storm clouds and snowflakes (snow_flakes=2) mark their coverage
    // pass 0xFFFEFDF1 for the renderer's rtx.bwBlendDisplayOverMarked, so the mean-colour composite (rtx.bwBlendDisplayOver,
    // needed by the overlapping storm clouds) no longer reaches the water miracle's cloud and rain, which keep the summed
    // composite they were approved with (launch w3m1: with Over on every layer the 22.5 h cloud lost its pink and the 0 h and
    // 22.5 h streaks were dimmer). Needs a renderer with that option. 0 = 0xFFFEFDF2 (old).
    blend_display::Scope::overMark = GetPrivateProfileIntW(L"weather", L"over_mark", 0, configuration) != 0;
    GetPrivateProfileStringW(L"weather", L"snow_alpha", L"", text, 64, configuration);
    if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v) && v >= 0.f && v <= 8.f) snow_flakes::alphaScale = v; }
    GetPrivateProfileStringW(L"weather", L"snow_alt", L"", text, 512, configuration);
    snow_flakes::altCount = 0;
    for (wchar_t* q = text; *q && snow_flakes::altCount < 32;) {
        wchar_t* end = nullptr; const long a = wcstol(q, &end, 10);
        if (end == q || *end != L'-') break;
        const long b = wcstol(end + 1, &end, 10);
        snow_flakes::altFrom[snow_flakes::altCount] = a; snow_flakes::altTo[snow_flakes::altCount++] = b;
        q = end; while (*q == L',' || *q == L' ') ++q;
    }
    GetPrivateProfileStringW(L"weather", L"rain_width", L"", text, 64, configuration);
    if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v) && v > 0.f && v <= 16.f) rain_lines::width = v; }
    rain_lines::runMax = (std::max)(1, (std::min)(64, int(GetPrivateProfileIntW(L"weather", L"rain_run", 8, configuration))));
    GetPrivateProfileStringW(L"weather", L"rain_alpha", L"", text, 64, configuration);
    if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v) && v >= 0.f && v <= 8.f) rain_lines::alphaScale = v; }
    GetPrivateProfileStringW(L"weather", L"rain_alt", L"", text, 512, configuration);
    rain_lines::altCount = 0;
    for (wchar_t* q = text; *q && rain_lines::altCount < 32;) {
        wchar_t* end = nullptr; const long a = wcstol(q, &end, 10);
        if (end == q || *end != L'-') break;
        const long b = wcstol(end + 1, &end, 10);
        rain_lines::altFrom[rain_lines::altCount] = a; rain_lines::altTo[rain_lines::altCount++] = b;
        q = end; while (*q == L',' || *q == L' ') ++q;
    }
    if (LogFile && (requestCount || rainOverOn || logEvery > 0 || rain_lines::mode || snow_flakes::mode || weather_flash::mode || storm_clouds::mode)) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"weather-config\",\"storms\":%d,\"rain_over\":%d,\"log_every\":%ld,\"rain_lines\":%d,\"rain_width\":%.2f,\"rain_alpha\":%.2f,\"rain_alt\":%d,\"snow_flakes\":%d,\"snow_alpha\":%.2f,\"flash\":[%d,%.2f,%.2f,%.2f,%.2f,%d],\"storm_cloud_world\":[%d,%d],\"snow_look\":[%.2f,%.2f,%d,%d,%d,%d]}\n",
            requestCount, rainOverOn ? 1 : 0, logEvery, rain_lines::mode, rain_lines::width, rain_lines::alphaScale, rain_lines::altCount, snow_flakes::mode, snow_flakes::alphaScale,
            weather_flash::mode, weather_flash::gain, weather_flash::peakNight, weather_flash::peakDay, weather_flash::reach, weather_flash::altCount, storm_clouds::mode, storm_clouds::altCount,
            snow_flakes::dayGain, snow_flakes::duskGain, snow_flakes::passes, snow_flakes::freeCount, snow_flakes::variants[0].count, snow_flakes::variants[1].count);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
} // namespace weather_tools
