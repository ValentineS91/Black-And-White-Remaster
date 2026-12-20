// Colour probe (render-bridge.ini [diagnostics] colour_probe=N, 18 Nov 2026):
// every N frames one "colour-probe" line with, per class of game draw, the
// number of draws and vertices, the mean TL diffuse colour, and the last
// texture factor and stage-0 colour operation seen; plus the unlit objects'
// constant colour [0xC37D8C], the ambient render state and the material.
// Classes: terrain (landscape submissions), rigid objects (the five object
// routes), skinned objects (the same routes, submesh flag bit 0), sprites
// (renderer 0x840530, DIP parent 0x840C5C), other dispatcher draws (0x82F919)
// and everything else. Used to find where the game tints the land and objects
// at dusk (Task: dusk colour). [objects] log_frames also logs every sprite
// draw of those frames with its caller chain.
namespace colour_probe {
static LONG every = 0;
enum { Terrain = 0, Rigid, Skinned, Sprite, Dispatcher, Other, Classes };
static const char* names[Classes] = {"terrain", "rigid", "skinned", "sprite", "dispatcher", "other"};
struct Accumulator { LONG draws = 0, vertices = 0; double r = 0, g = 0, b = 0; DWORD factor = 0, op = 0, arg1 = 0, arg2 = 0, lighting = 0; };
static Accumulator acc[Classes];
static void Configure(const wchar_t* configuration) {
    every = LONG(GetPrivateProfileIntW(L"diagnostics", L"colour_probe", 0, configuration));
}
static DWORD Parent(const void* returnSlot) {
    DWORD parent = 0;
    if (returnSlot) SafeCopy(&parent, static_cast<const unsigned char*>(returnSlot) + 0x30, 4);
    return parent;
}
static bool IsSprite(void* caller, const void* returnSlot) {
    return caller == reinterpret_cast<void*>(0x0082f919) && Parent(returnSlot) == 0x00840c5cu;
}
// One sprite draw of a log frame: counts, texture, screen extent, colour and
// the code addresses found on the stack above the DIP (its callers).
static void LogSprite(IDirect3DDevice7* device, const void* returnSlot, DWORD fvf, const void* vertices, DWORD count, DWORD indexCount) {
    if (!LogFile) return;
    IDirectDrawSurface7* texture = nullptr;
    device->GetTexture(0, &texture);
    DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
    if (texture) texture->GetSurfaceDesc(&desc);
    float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f}, zlo = 1e30f, zhi = -1e30f;
    DWORD diffuse = 0;
    if (fvf == 0x1c4u && vertices) {
        for (DWORD i = 0; i < count && i < 4096; ++i) {
            TLVertex v;
            if (!SafeCopy(&v, static_cast<const unsigned char*>(vertices) + i * 32, sizeof(v))) break;
            lo[0] = (std::min)(lo[0], v.x); hi[0] = (std::max)(hi[0], v.x);
            lo[1] = (std::min)(lo[1], v.y); hi[1] = (std::max)(hi[1], v.y);
            zlo = (std::min)(zlo, v.z); zhi = (std::max)(zhi, v.z);
            if (!i) diffuse = v.diffuse;
        }
    }
    DWORD stack[128] = {};
    SafeCopy(stack, returnSlot, sizeof(stack));
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"sprite-draw\",\"frame\":%ld,\"count\":%lu,\"indices\":%lu,\"texture\":\"%p\",\"tex_size\":[%lu,%lu],\"x\":[%.1f,%.1f],\"y\":[%.1f,%.1f],\"z\":[%.4f,%.4f],\"diffuse\":\"%08lx\",\"callers\":[",
        Frames, count, indexCount, static_cast<void*>(texture), desc.dwWidth, desc.dwHeight, lo[0], hi[0], lo[1], hi[1], zlo, zhi, diffuse);
    int written = 0;
    for (int k = 1; k < 128 && written < 10; ++k)
        if (stack[k] >= 0x00401000u && stack[k] < 0x008a0000u) { fprintf(LogFile, "%s\"+%x:%08lx\"", written ? "," : "", k * 4, stack[k]); ++written; }
    fprintf(LogFile, "]}\n");
    ReleaseSRWLockExclusive(&LogLock);
    if (texture) texture->Release();
}
// Called for every indexed draw (TraceIndexed), before any route takes it.
static void Observe(IDirect3DDevice7* device, void* caller, const void* returnSlot, DWORD fvf, const void* vertices, DWORD count,
        DWORD indexCount, bool terrain, DWORD terrainFactor, int objectRoute) {
    const bool logThis = objects_whole::LogThisFrame(Frames);
    if (every <= 0 && !logThis) return;
    const bool sprite = IsSprite(caller, returnSlot);
    if (sprite && logThis) LogSprite(device, returnSlot, fvf, vertices, count, indexCount);
    if (every <= 0) return;
    int c = Other;
    if (terrain) c = Terrain;
    else if (objectRoute) {
        DWORD submesh = 0, flags = 0;
        c = SafeCopy(&submesh, reinterpret_cast<const void*>(0x00fa93bc), 4) && submesh &&
            SafeCopy(&flags, reinterpret_cast<const void*>(static_cast<uintptr_t>(submesh)), 4) && (flags & 1u) ? Skinned : Rigid;
    }
    else if (sprite) c = Sprite;
    else if (caller == reinterpret_cast<void*>(0x0082f919)) c = Dispatcher;
    Accumulator& a = acc[c];
    ++a.draws;
    if (fvf == 0x1c4u && vertices) {
        // At most 64 vertices per draw, spread over the draw.
        const DWORD step = (std::max)(DWORD(1), count / 64);
        for (DWORD i = 0; i < count; i += step) {
            DWORD d = 0;
            if (!SafeCopy(&d, static_cast<const unsigned char*>(vertices) + i * 32 + 16, 4)) break;
            a.r += (d >> 16) & 0xff; a.g += (d >> 8) & 0xff; a.b += d & 0xff; ++a.vertices;
        }
    }
    if (terrain) a.factor = terrainFactor; else device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &a.factor);
    device->GetTextureStageState(0, D3DTSS_COLOROP, &a.op);
    device->GetTextureStageState(0, D3DTSS_COLORARG1, &a.arg1);
    device->GetTextureStageState(0, D3DTSS_COLORARG2, &a.arg2);
    device->GetRenderState(D3DRENDERSTATE_LIGHTING, &a.lighting);
}
static void Log(IDirect3DDevice7* device, LONG frame) {
    if (every <= 0 || frame % every != 0 || !LogFile) return;
    DWORD constant = 0, ambient = 0;
    SafeCopy(&constant, reinterpret_cast<const void*>(0x00c37d8c), 4);
    device->GetRenderState(D3DRENDERSTATE_AMBIENT, &ambient);
    D3DMATERIAL7 material = {};
    device->GetMaterial(&material);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"colour-probe\",\"frame\":%ld,\"hour\":%.3f,\"blend\":%.3f,\"sky_colour\":\"%08lx\",\"object_constant\":\"%08lx\",\"ambient\":\"%08lx\","
        "\"material_diffuse\":[%.3f,%.3f,%.3f],\"material_ambient\":[%.3f,%.3f,%.3f]",
        frame, sky_time::Hour(), sky_time::Blend(), [] { DWORD v = 0; SafeCopy(&v, reinterpret_cast<const void*>(0x00fa26a4), 4); return v; }(),
        constant, ambient, material.diffuse.r, material.diffuse.g, material.diffuse.b, material.ambient.r, material.ambient.g, material.ambient.b);
    for (int c = 0; c < Classes; ++c) {
        const Accumulator& a = acc[c];
        const double n = a.vertices ? double(a.vertices) : 1.0;
        fprintf(LogFile, ",\"%s\":{\"draws\":%ld,\"vertices\":%ld,\"mean_diffuse\":[%.1f,%.1f,%.1f],\"factor\":\"%08lx\",\"op\":%lu,\"arg1\":%lu,\"arg2\":%lu,\"lighting\":%lu}",
            names[c], a.draws, a.vertices, a.r / n, a.g / n, a.b / n, a.factor, a.op, a.arg1, a.arg2, a.lighting);
    }
    fprintf(LogFile, "}\n");
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
    for (Accumulator& a : acc) a = Accumulator();
}
} // namespace colour_probe
// Texture watch (render-bridge.ini [diagnostics] texture_watch=KEY (16 hex digits, the Remix texture key, XXH3 of the
// texels), texture_watch_frames=A-B (camera frames), 11 Dec 2026, agent "sites"): one "texture-watch" line per kind of
// draw (caller, parent, route, landscape submission, blend state, vertex-alpha range) that binds that texture on stage 0
// in those frames. Answers which game draw puts a texture where it should not be. Off by default.
namespace bw_capture { LONG CameraFrameNow(); }
namespace texture_watch {
static std::uint64_t key = 0;
static LONG from = 0, to = -1;
static void Configure(const wchar_t* configuration) {
    wchar_t t[64] = {};
    GetPrivateProfileStringW(L"diagnostics", L"texture_watch", L"", t, 64, configuration);
    key = t[0] ? std::uint64_t(_wcstoui64(t, nullptr, 16)) : 0;
    GetPrivateProfileStringW(L"diagnostics", L"texture_watch_frames", L"", t, 64, configuration);
    wchar_t* e = nullptr;
    const long a = wcstol(t, &e, 10);
    if (e != t && *e == L'-') { from = a; to = wcstol(e + 1, nullptr, 10); }
}
static void Observe(IDirect3DDevice7* device, void* caller, const void* returnSlot, DWORD fvf, const void* vertices, DWORD count,
        DWORD indexCount, bool marked, unsigned submission, DWORD factorBefore, int objectRoute) {
    if (!key || !LogFile) return;
    const LONG camera = bw_capture::CameraFrameNow();
    if (camera < from || camera > to) return;
    IDirectDrawSurface7* s = nullptr;
    if (FAILED(device->GetTexture(0, &s)) || !s) return;
    static std::unordered_map<const void*, std::uint64_t> keys;   // surface -> key, per watch window
    const void* sp = s; s->Release();
    auto it = keys.find(sp);
    const std::uint64_t k = it != keys.end() ? it->second : (keys[sp] = objects_whole::TextureKey(device));
    if (k != key) return;
    DWORD lo = 255, hi = 0; float x[2] = {1e30f, -1e30f}, y[2] = {1e30f, -1e30f}; DWORD d0 = 0;
    if (fvf == 0x1c4u && vertices)
        for (DWORD i = 0; i < count && i < 8192; ++i) {
            TLVertex v;
            if (!SafeCopy(&v, static_cast<const unsigned char*>(vertices) + i * 32, sizeof(v))) break;
            const DWORD a = v.diffuse >> 24; lo = (std::min)(lo, a); hi = (std::max)(hi, a);
            x[0] = (std::min)(x[0], v.x); x[1] = (std::max)(x[1], v.x); y[0] = (std::min)(y[0], v.y); y[1] = (std::max)(y[1], v.y);
            if (!i) d0 = v.diffuse;
        }
    const DWORD parent = colour_probe::Parent(returnSlot);
    static std::unordered_set<std::uint64_t> seen;
    const std::uint64_t id = (std::uint64_t(reinterpret_cast<uintptr_t>(caller)) << 32) ^ parent ^ (std::uint64_t(submission) << 56) ^ (std::uint64_t(hi >> 4) << 60) ^ (marked ? 1ull << 59 : 0);
    if (seen.size() > 400 || !seen.insert(id).second) return;
    DWORD blend = 0, src = 0, dst = 0, zw = 0, at = 0, aref = 0, cop = 0, c1 = 0, c2 = 0, aop = 0, a1 = 0, a2 = 0, tf = 0;
    device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend); device->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src);
    device->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst); device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zw);
    device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &at); device->GetRenderState(D3DRENDERSTATE_ALPHAREF, &aref);
    device->GetTextureStageState(0, D3DTSS_COLOROP, &cop); device->GetTextureStageState(0, D3DTSS_COLORARG1, &c1); device->GetTextureStageState(0, D3DTSS_COLORARG2, &c2);
    device->GetTextureStageState(0, D3DTSS_ALPHAOP, &aop); device->GetTextureStageState(0, D3DTSS_ALPHAARG1, &a1); device->GetTextureStageState(0, D3DTSS_ALPHAARG2, &a2);
    device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &tf);
    DWORD stack[64] = {};
    SafeCopy(stack, returnSlot, sizeof(stack));
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"texture-watch\",\"camera\":%ld,\"caller\":\"%p\",\"parent\":\"%08lx\",\"marked\":%d,\"submission\":%u,\"route\":%d,\"fvf\":\"%lx\",\"count\":%lu,\"indices\":%lu,"
        "\"blend\":%lu,\"src\":%lu,\"dst\":%lu,\"zwrite\":%lu,\"alpha_test\":%lu,\"aref\":%lu,\"colorop\":%lu,\"c1\":%lu,\"c2\":%lu,\"alphaop\":%lu,\"a1\":%lu,\"a2\":%lu,"
        "\"tfactor\":\"%08lx\",\"tfactor_game\":\"%08lx\",\"alpha\":[%lu,%lu],\"diffuse0\":\"%08lx\",\"x\":[%.0f,%.0f],\"y\":[%.0f,%.0f],\"callers\":[",
        camera, caller, parent, marked ? 1 : 0, submission, objectRoute, fvf, count, indexCount, blend, src, dst, zw, at, aref, cop, c1, c2, aop, a1, a2,
        tf, marked ? factorBefore : tf, lo, hi, d0, x[0], x[1], y[0], y[1]);
    int written = 0;
    for (int i = 1; i < 64 && written < 8; ++i)
        if (stack[i] >= 0x00401000u && stack[i] < 0x008a0000u) { fprintf(LogFile, "%s\"+%x:%08lx\"", written ? "," : "", i * 4, stack[i]); ++written; }
    fprintf(LogFile, "]}\n");
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
} // namespace texture_watch
