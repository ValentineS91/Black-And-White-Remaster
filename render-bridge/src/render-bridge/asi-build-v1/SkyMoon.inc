// [sky] moon_file=<file> (19 Dec 2026): the moon drawn from a smooth high-resolution copy of the 2001 moon picture.
// Included inside namespace sky_time (SkyTime.inc), after SkyHires.inc.
//
// How the game draws the moon (runblack.exe, static analysis 19 Dec 2026):
//  - the picture is Data\Textures\Weather.raw (+ WeatherA.raw alpha), loaded by 0x81E820 into [0xEB9954]: a 256 x 256
//    atlas, the moon disc in the top-left quarter (centre 64,64, radius ~61.6 texels), two sun glows top right;
//  - the moon is Data\WeatherSystem\moon.l3d ([0xFA272C], object [0xFA2728], material set to [0xEB9954] at load), a
//    65-vertex hemisphere of radius ~103 (a pole and 4 rings of 16 vertices, 112 triangles);
//  - 0x86A890 (each frame, from 0x86AC60) writes its texture coordinates from the vertex positions turned by the phase
//    angle [0xFA2724] (0x86A7F0: from the PC date): u = 0.25 + 0.0025 (cos p x - sin p z), v = 0.25 + 0.0025 y. The
//    picture is projected through the sphere from a direction that turns with the phase, so at most phases the
//    projection folds back on itself, and where it grazes the sphere the picture's rim is stretched across the screen:
//    that stretched rim is the moon's terminator;
//  - 0x86A930 draws a camera-facing halo quad first (0x81C090, 4 vertices, 2 triangles, the moon colour / 6, / 5, / 4)
//    and then the mesh through the object's vtable +0x108 (return 0x86AC1F), which reaches the device as
//    DrawIndexedPrimitiveVB from 0x8847D3, like the dome (SkyHires.inc), so Classify never sees it.
// The 2001 rim is a hard per-texel colour step (about 190 to 0 within one texel, a different column on every row)
// with a soft alpha fringe 3-4 texels wide outside it. At the fold each row's step is magnified sideways into a
// horizontal streak: the jagged band and the tick marks at 4K. A replacement through the Remix texture route keeps the
// game's texture coordinates and coarse facets, so any rim feature it carries is stretched the same way along the
// fold (the thin bright lines seen on 18 Dec).
// This option binds, for the moon's draws only, a texture made offline from the game's own atlas (tools/sky/moon_hires.py):
// the same layout magnified, the moon quarter with the picture's colour and a round anti-aliased rim at the same radius
// and widths as the 2001 rim (alpha and colour edge measured from the picture). Same texture coordinates, same shape,
// phase and colour; nothing invented.
// What the renderer does with the moon (launches moon-1 / moon-2, 19 Dec 2026): the game draws the mesh alpha-blended
// (SRCALPHA, INVSRCALPHA; ARGB4444 256 x 256, wrap, bilinear). The smooth texture alone took the per-row steps out of the
// band but left the band itself (brighter than the face) and the evenly spaced horizontal tick lines: they come from
// how Remix shades the partly transparent fringe, not from the picture (the same with the halo left out, with the unlit
// mark, and with the 2001 texture). Drawn alpha-tested and unblended (ALPHAREF moon_cut) the band and the ticks are gone
// and the edge is a clean curve, so the option draws the mesh that way; the soft dark fringe of the 2001 edge is lost.
// Alpha-tested, the moon also has the 2001 phase shapes (crescents, the two-lobed fold): blended, the renderer showed
// parts of the disc the 2001 moon leaves transparent (a full disc where 2001 shows a thin crescent, launch moon-3).
//
// The file (.bwmoon): "BWMOON01", width, height, source width, source height (uint32), the 2001 atlas as source
// BGRA (matched against the game's bound texture, so no names or lands are written into the bridge), then width x
// height BGRA. A path without a drive is taken from the game's folder. Empty = off (old behaviour exactly).
//   moon_cut=N            the mesh is drawn alpha-tested at ALPHAREF N (1..255, default 128) and unblended; 0 = the game's
//                         alpha blend kept (the band and ticks stay)
//   moon_glow=N           the mesh carries texture factor 0xFFFEFCnn (nn = N, 1..255), which the renderer shades with
//                         emission = its own texture x N / 32 x rtx.bwScaledEmissive, on top of the lit surface
//                         (default 8; 0 = no mark); moon_glow_alt=N@A-B[,...] sets it for camera frames A..B.
//                         The game draws the moon unlit at full brightness; in the renderer it is lit by the scene's
//                         light through the hemisphere's normals, so at some phases the crescent was in shadow (launch
//                         moon-3, PC date + 15 days: a dark crescent). Glow 8 (emission = texture x 0.25) shows the
//                         crescent evenly with its craters (launch moon-4); 16 starts to wash the craters out, 32 is flat.
//   moon_alt=M@A-B[,...]  mode M for camera frames A..B (in-run comparisons): 0 off, 1 on; diagnostic bits added to 1:
//                         2 the game's alpha blend kept (no cut), 4 the mesh carries the unlit mark (texture factor
//                         0xFFFEFDF7, rtx.bwCloudEmissive), 8 the draws Classify calls Moon (the halo) left out
//   moon_fit=E            largest mean difference between the sampled game texels and the file's source, in the game
//                         texture's own quantisation steps, for the texture to be taken as the moon picture (default 1.0)
//   moon_days=D@A-B[,...] (diagnostic, works without moon_file) for camera frames A..B the game's moon phase is that of
//                         the PC date plus D days: the time value 0x86A7F0 reads ([0xFA276C], refreshed by the game
//                         from time() when GetTickCount passes [0xFA2770] + 2000 ms) is written each frame, so other
//                         phases can be seen within one run. The phase is frac((t / 86400 - 10962) / 29.53) of a turn.
//   moon_sky=1             (19 Dec 2026, launches moon-d3..d5) the mesh is drawn with its viewport depth pinned to 1
//                         (rtx.skyMinZThreshold), so Remix rasterises it into the sky with the game's own blend, stages
//                         and vertex colour, as the 2001 view does: no scene light or specular on it (drawn as a lit
//                         world surface it was a shiny sphere reflecting the sky, moon-d2), the 2001 phase shapes at
//                         all four phases tried, the soft 2001 rim, no band, no ticks, dark side transparent. moon_cut,
//                         moon_glow and moon_emit do not apply then. Its brightness is the night sky's: a white sky
//                         raster reaches only ~98/255 on screen at night (rtx.bwSkyViewNight 0, tone-mapped), so it
//                         stays dimmer and bluer than 2001 (moon-d4: gain 4 already clips the craters, 8/16 flat grey).
//   moon_sky_mark=1       (19 Dec 2026, with moon_sky) the mesh carries texture factor 0xFFFEFDFD (no stage reads it): the
//                         renderer keeps its coverage in the sky matte's alpha and, with rtx.bwSkyMoonDisplay, shows it as
//                         the game drew it at night too (display-referred, like the day sky), while the rest of the night
//                         sky and clouds passing in front stay tone-mapped. 0 = no mark (default).
//                         moon_sky_mark_alt=M@A-B[,...] sets it (0 / 1) for camera frames A..B (in-run comparisons).
//   moon_sky_light=1      (19 Dec 2026, with moon_sky) the mesh is lit as the game lights it, by the game's lights only. The game
//                         lights the moon by ambient alone (material diffuse 0): colour = material ambient x (render-state
//                         ambient + the enabled lights' ambient). The bridge's own light ([sky] own_light) carries the sky state
//                         to the renderer in its ambient, so in the remaster that sum also held the sky state and the moon in
//                         the sky raster came out dark and blue (launch moon-n2: about (27,35,48) display-referred against
//                         2001's (116,110,140)). With this the draw carries that colour as material emissive, summed over the
//                         game's lights (slots 0-7 but own_light; 8 and up are the bridge's), material ambient 0 so no other
//                         light adds to it; the material's diffuse alpha is kept. 0 = off (default).
//                         moon_sky_light_alt=M@A-B[,...] sets it (0 / 1) for camera frames A..B.
//   moon_sky_gain=G       1, 2, 4, 8, 16: colour = texture x vertex colour x G (stage 0 MODULATE/2X/4X, x2 per extra
//                         ADD stage; each stage clamps at 1). moon_sky_gain_alt=G@A-B[,...]
//   moon_sky_level=r,g,b  the picture's colour x r,g,b (0..4, clamped at 255) before upload; moon_sky_level_alt=r:g:b@A-B
//   moon_emit=E           (not in sky mode) emission texture x E with albedo = texture / moon_lit_div (default 16);
//                         moon_emit_alt=E@A-B. Tried in moon-d2: the specular sky reflection stays, rejected.
//   moon_copy=1           (default) the mesh is drawn from the bridge's own vertex buffer, see Geometry below.
//   moon_log=N            (diagnostic) sky-moon-vb lines: the vertex buffer's texture coordinates every N frames and
//                         on every compare-view frame. moon_alt bits: 16 no sky/emit, 32 no copy, 64 sky, 128 halo to sky.
namespace moon {
static wchar_t file[MAX_PATH] = {};
static int altMode[8] = {}; static long altFrom[8] = {}, altTo[8] = {}; static int altCount = 0;
static float fitMax = 1.f;
static int cut = 128;
static float emit = 0.f; static int litDiv = 16;
static float emitBy[8] = {}; static long emitFrom[8] = {}, emitTo[8] = {}; static int emitCount = 0;
static float Emit(int mode) {
    if (mode & 16) return 0.f;   // moon_alt bit 16: the glow mark instead (diagnostic)
    const LONG camera = ::bw_capture::CameraFrameNow();
    for (int k = 0; k < emitCount; ++k) if (camera >= emitFrom[k] && camera <= emitTo[k]) return emitBy[k];
    return emit;
}
static int copyOn = 1;
static int skyMark = 0, skyLight = 0;
static int skyLightBy[8] = {}; static long skyLightFrom[8] = {}, skyLightTo[8] = {}; static int skyLightCount = 0;
static int SkyLight() {
    const LONG camera = ::bw_capture::CameraFrameNow();
    for (int k = 0; k < skyLightCount; ++k) if (camera >= skyLightFrom[k] && camera <= skyLightTo[k]) return skyLightBy[k];
    return skyLight;
}
static float skyLightSum[3] = {-1.f, -1.f, -1.f}, skyLightAll[3] = {-1.f, -1.f, -1.f};
static int skyMarkBy[8] = {}; static long skyMarkFrom[8] = {}, skyMarkTo[8] = {}; static int skyMarkCount = 0;
static int SkyMark() {
    const LONG camera = ::bw_capture::CameraFrameNow();
    for (int k = 0; k < skyMarkCount; ++k) if (camera >= skyMarkFrom[k] && camera <= skyMarkTo[k]) return skyMarkBy[k];
    return skyMark;
}
static int skyOn = 0; static float skyLevel[3] = {1.f, 1.f, 1.f}; static int skyGain = 1;
static int skyGainBy[8] = {}; static long skyGainFrom[8] = {}, skyGainTo[8] = {}; static int skyGainCount = 0;
static float skyLevelBy[8][3] = {}; static long skyLevelFrom[8] = {}, skyLevelTo[8] = {}; static int skyLevelCount = 0;
static const float* SkyLevel() {
    const LONG camera = ::bw_capture::CameraFrameNow();
    for (int k = 0; k < skyLevelCount; ++k) if (camera >= skyLevelFrom[k] && camera <= skyLevelTo[k]) return skyLevelBy[k];
    return skyLevel;
}
static int SkyGain() {
    const LONG camera = ::bw_capture::CameraFrameNow();
    for (int k = 0; k < skyGainCount; ++k) if (camera >= skyGainFrom[k] && camera <= skyGainTo[k]) return skyGainBy[k];
    return skyGain;
}
static bool Sky(int mode) { return (mode & 64) != 0 || (skyOn && !(mode & 16) && !(mode & 32)); }
static int glow = 8;
static int glowBy[8] = {}; static long glowFrom[8] = {}, glowTo[8] = {}; static int glowCount = 0;
static int Glow() {
    const LONG camera = ::bw_capture::CameraFrameNow();
    for (int k = 0; k < glowCount; ++k) if (camera >= glowFrom[k] && camera <= glowTo[k]) return glowBy[k];
    return glow;
}
static long daysBy[8] = {}, daysFrom[8] = {}, daysTo[8] = {}; static int daysCount = 0;
static volatile LONG phaseWrites = 0;
static void Phase() {
    if (!daysCount) return;
    const LONG camera = ::bw_capture::CameraFrameNow();
    for (int k = 0; k < daysCount; ++k) {
        if (camera < daysFrom[k] || camera > daysTo[k]) continue;
        FILETIME ft = {}; GetSystemTimeAsFileTime(&ft);   // time(): seconds since 1970
        const long t = long((((ULONGLONG(ft.dwHighDateTime) << 32) | ft.dwLowDateTime) / 10000000ULL) - 11644473600ULL) + daysBy[k] * 86400L;
        const DWORD tick = GetTickCount();
        SIZE_T done = 0;
        WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(0x00fa276c)), &t, 4, &done);
        WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(0x00fa2770)), &tick, 4, &done);
        InterlockedIncrement(&phaseWrites);
        return;
    }
}
static int On() {   // the mode: 0 off, bit 0 the smooth texture, bits 1-3 diagnostics (moon_alt)
    if (!file[0]) return 0;
    if (altCount) {
        const LONG camera = ::bw_capture::CameraFrameNow();
        for (int k = 0; k < altCount; ++k) if (camera >= altFrom[k] && camera <= altTo[k]) return altMode[k];
    }
    return 1;
}
static int state = 0;                         // 0 not loaded, 1 loaded, -1 failed
static int w = 0, h = 0, sw = 0, sh = 0;
static std::vector<DWORD> source, pixels;     // BGRA
static IDirectDrawSurface7* surface = nullptr;
static volatile LONG uploads = 0, copies = 0, skyDraws = 0;
static volatile LONG swaps = 0, haloSwaps = 0, fallbacks = 0, misfits = 0, checks = 0;
static double loadMs = 0.0, uploadMs = 0.0, checkMs = 0.0;
static float lastFit = -1.f;
// "BWMOON02" (30 Dec 2026, the public package) holds no 2001 picture: the source is the player's own weather.raw (RGB) and
// weathera.raw (alpha). Missing or another size: the moon stays the game's.
static bool PlayersAtlas() {
    const size_t n = source.size();
    std::vector<unsigned char> rgb(n * 3), alpha(n);
    const wchar_t* names[2] = {L"Data\\Textures\\weather.raw", L"Data\\Textures\\weathera.raw"};
    std::vector<unsigned char>* into[2] = {&rgb, &alpha};
    for (int i = 0; i < 2; ++i) {
        const std::wstring path = hires::GameFile(names[i]);
        FILE* f = nullptr;
        if (path.empty() || _wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
        const bool ok = fseek(f, 0, SEEK_END) == 0 && ftell(f) == long(into[i]->size()) && fseek(f, 0, SEEK_SET) == 0 &&
            fread(into[i]->data(), 1, into[i]->size(), f) == into[i]->size();
        fclose(f);
        if (!ok) return false;
    }
    for (size_t i = 0; i < n; ++i) source[i] = DWORD(alpha[i]) << 24 | DWORD(rgb[i * 3]) << 16 | DWORD(rgb[i * 3 + 1]) << 8 | rgb[i * 3 + 2];
    return true;
}
static void Load() {
    LARGE_INTEGER t0, t1, fq; QueryPerformanceCounter(&t0);
    state = -1;
    FILE* f = nullptr;
    if (_wfopen_s(&f, file, L"rb") == 0 && f) {
        char magic[8] = {}; DWORD head[4] = {};
        if (fread(magic, 1, 8, f) == 8 && (!memcmp(magic, "BWMOON01", 8) || !memcmp(magic, "BWMOON02", 8)) && fread(head, 4, 4, f) == 4 &&
            head[0] >= 16 && head[1] >= 16 && head[0] <= 4096 && head[1] <= 4096 && head[2] >= 16 && head[3] >= 16 && head[2] <= 1024 && head[3] <= 1024) {
            w = int(head[0]); h = int(head[1]); sw = int(head[2]); sh = int(head[3]);
            try { source.resize(size_t(sw) * sh); pixels.resize(size_t(w) * h); } catch (...) { source.clear(); pixels.clear(); }
            const bool have = !pixels.empty() && (magic[7] == '1' ? fread(source.data(), 4, source.size(), f) == source.size() : PlayersAtlas());
            if (have && fread(pixels.data(), 4, pixels.size(), f) == pixels.size()) state = 1;
        }
        fclose(f);
    }
    if (state != 1) { std::vector<DWORD>().swap(source); std::vector<DWORD>().swap(pixels); }
    QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&fq);
    loadMs = double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(fq.QuadPart);
}
static float uploadedScale[3] = {-1.f, -1.f, -1.f};
static bool Upload(IDirect3DDevice7* device, const float scale[3]) {
    LARGE_INTEGER t0, t1, fq; QueryPerformanceCounter(&t0);
    IDirect3D7* d3d = nullptr; IDirectDraw7* dd = nullptr;
    if (!surface && SUCCEEDED(device->GetDirect3D(&d3d)) && d3d) {
        if (SUCCEEDED(d3d->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&dd))) && dd) {
            DDSURFACEDESC2 cd = {}; cd.dwSize = sizeof(cd);
            cd.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
            cd.dwWidth = DWORD(w); cd.dwHeight = DWORD(h);
            cd.ddsCaps.dwCaps = DDSCAPS_TEXTURE; cd.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
            cd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT); cd.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
            cd.ddpfPixelFormat.dwRGBBitCount = 32; cd.ddpfPixelFormat.dwRBitMask = 0x00ff0000; cd.ddpfPixelFormat.dwGBitMask = 0x0000ff00;
            cd.ddpfPixelFormat.dwBBitMask = 0x000000ff; cd.ddpfPixelFormat.dwRGBAlphaBitMask = 0xff000000;
            if (FAILED(dd->CreateSurface(&cd, &surface, nullptr))) surface = nullptr;
            dd->Release();
        }
        d3d->Release();
    }
    bool ok = false;
    if (surface) {
        DDSURFACEDESC2 ld = {}; ld.dwSize = sizeof(ld);
        if (SUCCEEDED(surface->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr)) && ld.lpSurface) {
            const bool plain = scale[0] == 1.f && scale[1] == 1.f && scale[2] == 1.f;
            static const float bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
            for (int y = 0; y < h; ++y) {
                DWORD* row = reinterpret_cast<DWORD*>(static_cast<unsigned char*>(ld.lpSurface) + size_t(y) * ld.lPitch);
                const DWORD* src = &pixels[size_t(y) * w];
                if (plain) { memcpy(row, src, size_t(w) * 4); continue; }
                for (int x = 0; x < w; ++x) {   // colour x scale per channel, ordered dither (the scaled picture has few levels)
                    const DWORD p = src[x]; const float d = (bayer[(y & 3) * 4 + (x & 3)] + .5f) / 16.f;
                    const DWORD r = DWORD((std::min)(255.f, float((p >> 16) & 0xff) * scale[0] + d));
                    const DWORD g = DWORD((std::min)(255.f, float((p >> 8) & 0xff) * scale[1] + d));
                    const DWORD b = DWORD((std::min)(255.f, float(p & 0xff) * scale[2] + d));
                    row[x] = (p & 0xff000000u) | (r << 16) | (g << 8) | b;
                }
            }
            surface->Unlock(nullptr);
            ok = true;
            for (int c = 0; c < 3; ++c) uploadedScale[c] = scale[c];
            InterlockedIncrement(&uploads);
        }
        if (!ok) { surface->Release(); surface = nullptr; }
    }
    QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&fq);
    uploadMs = double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(fq.QuadPart);
    return ok;
}
// Is this bound texture the 2001 moon atlas? A 32 x 32 grid of its texels against the file's source, per channel in the
// texture's own quantisation steps (a 16-bit copy is off by up to one step). Checked once per surface.
static std::unordered_map<IDirectDrawSurface7*, int> known;   // 1 the atlas, 0 not
static void LogTexture(IDirectDrawSurface7* texture, const DDSURFACEDESC2& sd, float fit, int verdict, const char* path, IDirect3DDevice7* device, DWORD count, DWORD indexCount);
static bool IsAtlas(IDirect3DDevice7* device, IDirectDrawSurface7* texture, const char* path, DWORD count, DWORD indexCount) {
    auto it = known.find(texture);
    if (it != known.end()) return it->second == 1;
    LARGE_INTEGER t0, t1, fq; QueryPerformanceCounter(&t0);
    InterlockedIncrement(&checks);
    DDSURFACEDESC2 sd = {}; sd.dwSize = sizeof(sd);
    float fit = 1e9f;
    if (SUCCEEDED(texture->GetSurfaceDesc(&sd)) && int(sd.dwWidth) == sw && int(sd.dwHeight) == sh &&
        (sd.ddpfPixelFormat.dwRGBBitCount == 16 || sd.ddpfPixelFormat.dwRGBBitCount == 32)) {
        const DWORD masks[4] = {sd.ddpfPixelFormat.dwRBitMask, sd.ddpfPixelFormat.dwGBitMask, sd.ddpfPixelFormat.dwBBitMask,
            (sd.ddpfPixelFormat.dwFlags & DDPF_ALPHAPIXELS) ? sd.ddpfPixelFormat.dwRGBAlphaBitMask : 0u};
        int shift[4], bits[4];
        for (int c = 0; c < 4; ++c) MaskShift(masks[c], shift[c], bits[c]);
        DDSURFACEDESC2 ld = {}; ld.dwSize = sizeof(ld);
        if (bits[0] && bits[1] && bits[2] && SUCCEEDED(texture->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr)) && ld.lpSurface) {
            double sum = 0.0; int n = 0;
            const int bytes = int(sd.ddpfPixelFormat.dwRGBBitCount / 8);
            for (int y = sh / 64; y < sh; y += (std::max)(1, sh / 32))
                for (int x = sw / 64; x < sw; x += (std::max)(1, sw / 32)) {
                    const unsigned char* p = static_cast<const unsigned char*>(ld.lpSurface) + size_t(y) * ld.lPitch + size_t(x) * bytes;
                    const DWORD t = bytes == 2 ? DWORD(*reinterpret_cast<const WORD*>(p)) : *reinterpret_cast<const DWORD*>(p);
                    const DWORD s = source[size_t(y) * sw + x];
                    const int want[4] = {int((s >> 16) & 0xff), int((s >> 8) & 0xff), int(s & 0xff), int(s >> 24)};
                    for (int c = 0; c < 4; ++c) {
                        if (!bits[c]) continue;
                        const float top = float((1u << bits[c]) - 1u);
                        const float got = float((t >> shift[c]) & ((1u << bits[c]) - 1u));
                        sum += std::abs(got - float(want[c]) * top / 255.f);
                        ++n;
                    }
                }
            texture->Unlock(nullptr);
            if (n) fit = float(sum / n);
        }
    }
    const int verdict = fit <= fitMax ? 1 : 0;
    known[texture] = verdict;
    lastFit = fit;
    if (!verdict) InterlockedIncrement(&misfits);
    QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&fq);
    checkMs += double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(fq.QuadPart);
    LogTexture(texture, sd, fit, verdict, path, device, count, indexCount);
    return verdict == 1;
}
static void LogTexture(IDirectDrawSurface7* texture, const DDSURFACEDESC2& sd, float fit, int verdict, const char* path, IDirect3DDevice7* device, DWORD count, DWORD indexCount) {
    if (!LogFile) return;
    DWORD st[6] = {};
    const D3DTEXTURESTAGESTATETYPE q[6] = {D3DTSS_ADDRESSU, D3DTSS_ADDRESSV, D3DTSS_MAGFILTER, D3DTSS_MINFILTER, D3DTSS_MIPFILTER, D3DTSS_COLOROP};
    for (int k = 0; k < 6; ++k) device->GetTextureStageState(0, q[k], &st[k]);
    DWORD rs[5] = {};
    const D3DRENDERSTATETYPE r[5] = {D3DRENDERSTATE_ALPHABLENDENABLE, D3DRENDERSTATE_SRCBLEND, D3DRENDERSTATE_DESTBLEND, D3DRENDERSTATE_ALPHATESTENABLE, D3DRENDERSTATE_ZENABLE};
    for (int k = 0; k < 5; ++k) device->GetRenderState(r[k], &rs[k]);
    AcquireSRWLockExclusive(&LogLock);
    // one line per texture first seen in a moon draw: the path, its size and pixel format (bits, masks), the fit in
    // quantisation steps, whether it is taken as the moon atlas, stage 0 (address u, v, mag, min, mip, colour op),
    // blend / alpha test / z states, vertex and index counts of the draw
    fprintf(LogFile, "{\"event\":\"sky-moon-texture\",\"frame\":%ld,\"camera\":%ld,\"path\":\"%s\",\"texture\":\"%p\",\"size\":[%lu,%lu],\"bits\":%lu,"
        "\"masks\":[\"%08lx\",\"%08lx\",\"%08lx\",\"%08lx\"],\"fit\":%.3f,\"atlas\":%d,\"stage0\":[%lu,%lu,%lu,%lu,%lu,%lu],\"states\":[%lu,%lu,%lu,%lu,%lu],\"count\":%lu,\"indices\":%lu}\n",
        Frames, ::bw_capture::CameraFrameNow(), path, static_cast<void*>(texture), sd.dwWidth, sd.dwHeight, sd.ddpfPixelFormat.dwRGBBitCount,
        sd.ddpfPixelFormat.dwRBitMask, sd.ddpfPixelFormat.dwGBitMask, sd.ddpfPixelFormat.dwBBitMask, sd.ddpfPixelFormat.dwRGBAlphaBitMask,
        fit, verdict, st[0], st[1], st[2], st[3], st[4], st[5], rs[0], rs[1], rs[2], rs[3], rs[4], count, indexCount);
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
}
// The moon mesh's draw: DrawIndexedPrimitiveVB from 0x8847D3 with 0x86A930's return from the mesh draw (0x86AC1F) up the stack.
static bool IsVbMoon(void* caller, const void* slot) {
    if (caller != reinterpret_cast<void*>(0x008847d3) || !slot) return false;
    const size_t n = StackAvailableDwords(slot, 64);
    const DWORD* s = static_cast<const DWORD*>(slot);
    for (size_t i = 1; i < n; ++i) if (s[i] == 0x0086ac1fu) return true;
    return false;
}
// Binds the smooth moon texture for the game's own draw when the bound texture is the 2001 moon atlas, and restores
// the game's texture afterwards. mesh: the VB draw recognised by IsVbMoon; else a draw Classify called Moon (the halo).
struct Scope {
    IDirect3DDevice7* device = nullptr; IDirectDrawSurface7* previous = nullptr;
    DWORD was[5] = {}; int bits = 0; D3DMATERIAL7 matWas = {}; D3DVIEWPORT7 vpWas = {}; DWORD stageWas[3][5] = {}; int stagesSet = 0; DWORD nextWas[2] = {};
    Scope(IDirect3DDevice7* d, bool moonDraw, bool mesh, DWORD count, DWORD indexCount) {
        const int mode = moonDraw ? On() : 0;
        if (!(mode & 1)) return;
        if (state == 0) Load();
        if (state != 1) return;
        IDirectDrawSurface7* texture = nullptr;
        if (FAILED(d->GetTexture(0, &texture)) || !texture) return;
        if (texture == surface || !IsAtlas(d, texture, mesh ? "mesh" : "halo", count, indexCount)) { texture->Release(); return; }
        // [sky] moon_emit: the picture tinted by the game's own moon colour (its material ambient: the game lights the moon
        // with ambient light only, material diffuse 0) and divided by moon_lit_div, shown by emission x moon_lit_div
        const bool sky = Sky(mode) && (mesh || (mode & 128));
        const float emitNow = sky ? 0.f : Emit(mode);
        float scale[3] = {1.f, 1.f, 1.f};
        if (sky && mesh) { const float* lv = SkyLevel(); for (int c = 0; c < 3; ++c) scale[c] = lv[c]; }
        if (mesh && emitNow > 0.f) {
            D3DMATERIAL7 mat = {}; d->GetMaterial(&mat);
            const float tint[3] = {mat.ambient.r, mat.ambient.g, mat.ambient.b};
            for (int c = 0; c < 3; ++c) scale[c] = std::round((std::min)(1.f, (std::max)(0.f, std::isfinite(tint[c]) ? tint[c] : 1.f)) * 32.f) / 32.f / float(litDiv);
        }
        if (!surface || ((scale[0] != uploadedScale[0] || scale[1] != uploadedScale[1] || scale[2] != uploadedScale[2]) && mesh)) {
            if (!Upload(d, scale)) { state = -1; InterlockedIncrement(&fallbacks); texture->Release(); return; }
        }
        if (FAILED(d->SetTexture(0, surface))) { InterlockedIncrement(&fallbacks); texture->Release(); return; }
        InterlockedIncrement(mesh ? &swaps : &haloSwaps);
        device = d; previous = texture;
        const int level = emitNow > 0.f ? (std::max)(1, (std::min)(255, int(emitNow * float(litDiv) * 32.f + .5f))) : Glow();
        const int want = sky ? 16 : (cut > 0 && !(mode & 2) ? 2 : 0) | (mode & 4) | (level > 0 && !(mode & 4) ? 8 : 0);   // 2: alpha test, 4: unlit mark, 8: glow mark, 16: sky
        if (want & 16) {   // [sky] moon_sky: viewport depth pinned to 1 (rtx.skyMinZThreshold): Remix rasterises it into the sky
            if (SUCCEEDED(d->GetViewport(&vpWas))) {
                D3DVIEWPORT7 skyVp = vpWas; skyVp.dvMinZ = 0.9999f; skyVp.dvMaxZ = 1.f;
                if (SUCCEEDED(d->SetViewport(&skyVp))) { bits = 16; InterlockedIncrement(&skyDraws); }
            }
            if (mesh && SkyLight() && SUCCEEDED(d->GetMaterial(&matWas))) {   // [sky] moon_sky_light: the game's own lighting
                float game[3] = {}, all[3] = {};
                DWORD rsAmbient = 0; d->GetRenderState(D3DRENDERSTATE_AMBIENT, &rsAmbient);
                const float rs[3] = {float((rsAmbient >> 16) & 0xff) / 255.f, float((rsAmbient >> 8) & 0xff) / 255.f, float(rsAmbient & 0xff) / 255.f};
                for (int c = 0; c < 3; ++c) game[c] = all[c] = rs[c];
                for (DWORD slot = 0; slot < 8; ++slot) {
                    BOOL on = FALSE; D3DLIGHT7 L = {};
                    if (FAILED(d->GetLightEnable(slot, &on)) || !on || FAILED(d->GetLight(slot, &L))) continue;
                    const float a[3] = {L.dcvAmbient.r, L.dcvAmbient.g, L.dcvAmbient.b};
                    for (int c = 0; c < 3; ++c) { all[c] += a[c]; if (int(slot) != ownLight) game[c] += a[c]; }
                }
                D3DMATERIAL7 m = matWas;
                const float amb[3] = {matWas.ambient.r, matWas.ambient.g, matWas.ambient.b}, emi[3] = {matWas.emissive.r, matWas.emissive.g, matWas.emissive.b};
                float out[3];
                for (int c = 0; c < 3; ++c) { out[c] = (std::min)(1.f, (std::max)(0.f, emi[c] + amb[c] * game[c])); skyLightSum[c] = game[c]; skyLightAll[c] = all[c]; }
                m.emissive.r = out[0]; m.emissive.g = out[1]; m.emissive.b = out[2];
                m.ambient.r = m.ambient.g = m.ambient.b = 0.f;
                if (SUCCEEDED(d->SetMaterial(&m))) bits |= 64;
            }
            if (mesh && SkyMark()) {   // [sky] moon_sky_mark: rtx.bwSkyMoonDisplay
                d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &was[4]);
                if (SUCCEEDED(d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEFDFDu))) bits |= 32;
            }
            // [sky] moon_sky_gain=G (1, 2, 4, 8, 16): the colour texture x vertex colour x G, as the fixed-function stages
            // do it: stage 0 MODULATE / 2X / 4X, then x2 per extra stage (ADD current + current)
            const int g = mesh ? SkyGain() : 1;
            if (g > 1) {
                const int extra = g >= 16 ? 2 : g >= 8 ? 1 : 0;
                stagesSet = 1 + extra;
                for (int st = 0; st < stagesSet; ++st) {
                    d->GetTextureStageState(st, D3DTSS_COLOROP, &stageWas[st][0]); d->GetTextureStageState(st, D3DTSS_COLORARG1, &stageWas[st][1]);
                    d->GetTextureStageState(st, D3DTSS_COLORARG2, &stageWas[st][2]); d->GetTextureStageState(st, D3DTSS_ALPHAOP, &stageWas[st][3]);
                    d->GetTextureStageState(st, D3DTSS_ALPHAARG1, &stageWas[st][4]);
                }
                d->GetTextureStageState(stagesSet, D3DTSS_COLOROP, &nextWas[0]); d->GetTextureStageState(stagesSet, D3DTSS_ALPHAOP, &nextWas[1]);
                d->SetTextureStageState(0, D3DTSS_COLOROP, g >= 4 ? D3DTOP_MODULATE4X : D3DTOP_MODULATE2X);
                d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE); d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
                for (int st = 1; st < stagesSet; ++st) {
                    d->SetTextureStageState(st, D3DTSS_COLOROP, D3DTOP_ADD);
                    d->SetTextureStageState(st, D3DTSS_COLORARG1, D3DTA_CURRENT); d->SetTextureStageState(st, D3DTSS_COLORARG2, D3DTA_CURRENT);
                    d->SetTextureStageState(st, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1); d->SetTextureStageState(st, D3DTSS_ALPHAARG1, D3DTA_CURRENT);
                }
                d->SetTextureStageState(stagesSet, D3DTSS_COLOROP, D3DTOP_DISABLE); d->SetTextureStageState(stagesSet, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
            }
        } else if (mesh && want) {
            bits = want;
            d->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &was[0]); d->GetRenderState(D3DRENDERSTATE_ALPHAREF, &was[1]);
            d->GetRenderState(D3DRENDERSTATE_ALPHAFUNC, &was[2]); d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &was[3]);
            d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &was[4]);
            if (bits & 2) {
                d->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, TRUE); d->SetRenderState(D3DRENDERSTATE_ALPHAREF, DWORD(cut));
                d->SetRenderState(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATEREQUAL); d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
            }
            if (bits & 4) d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEFDF7u);
            if (bits & 8) d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEFC00u | DWORD(level));
        }
    }
    ~Scope() {
        if (!device) return;
        if (bits & 2) {
            device->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, was[0]); device->SetRenderState(D3DRENDERSTATE_ALPHAREF, was[1]);
            device->SetRenderState(D3DRENDERSTATE_ALPHAFUNC, was[2]); device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, was[3]);
        }
        if (bits & 44) device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, was[4]);
        if (bits & 16) device->SetViewport(&vpWas);
        if (bits & 64) device->SetMaterial(&matWas);
        if (stagesSet) {
            for (int st = 0; st < stagesSet; ++st) {
                device->SetTextureStageState(st, D3DTSS_COLOROP, stageWas[st][0]); device->SetTextureStageState(st, D3DTSS_COLORARG1, stageWas[st][1]);
                device->SetTextureStageState(st, D3DTSS_COLORARG2, stageWas[st][2]); device->SetTextureStageState(st, D3DTSS_ALPHAOP, stageWas[st][3]);
                device->SetTextureStageState(st, D3DTSS_ALPHAARG1, stageWas[st][4]);
            }
            device->SetTextureStageState(stagesSet, D3DTSS_COLOROP, nextWas[0]); device->SetTextureStageState(stagesSet, D3DTSS_ALPHAOP, nextWas[1]);
        }
        device->SetTexture(0, previous); previous->Release();
    }
};
static DWORD FvfStride(DWORD fvf, DWORD& uvOffset) {
    DWORD size = 0;
    switch (fvf & D3DFVF_POSITION_MASK) {
    case D3DFVF_XYZ: size = 12; break; case D3DFVF_XYZRHW: size = 16; break; case D3DFVF_XYZB1: size = 16; break;
    case D3DFVF_XYZB2: size = 20; break; case D3DFVF_XYZB3: size = 24; break; case D3DFVF_XYZB4: size = 28; break; case D3DFVF_XYZB5: size = 32; break;
    default: return 0;
    }
    if (fvf & D3DFVF_NORMAL) size += 12;
    if (fvf & D3DFVF_RESERVED1) size += 4;
    if (fvf & D3DFVF_DIFFUSE) size += 4;
    if (fvf & D3DFVF_SPECULAR) size += 4;
    uvOffset = size;
    const DWORD sets = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    return size + 8 * sets;
}
// The moon's own copy of its vertices (moon_copy=1, the default with moon_file). The game draws the mesh from a shared
// dynamic vertex buffer and rewrites only the texture coordinates when the phase is recomputed (0x86A890, on the frames
// 0x86A7F0 refreshes its time value). Launch moon-d1 (19 Dec 2026): the buffer held the right coordinates on both the
// compare (2001) frames and the Remix frames (the same buffer, start, indices; error 0 against the formula), but the
// Remix picture kept the shape of the coordinates the game wrote before its first phase computation (the start-up ones,
// seen until camera frame ~80) until the compare window had switched ray tracing off and on again: Remix kept the moon
// geometry it had built while its positions and indices stayed the same. So the bridge draws the mesh from a vertex buffer
// of its own, made anew (and its positions scaled by 1 +- 1e-5, alternately) whenever the game's vertices change, so the
// renderer always builds the moon from the coordinates the 2001 view draws with. moon_alt bit 32 leaves it out (diagnostic).
struct Geometry {
    IDirect3DVertexBuffer7* vb = nullptr;
    Geometry(IDirect3DDevice7* d, bool moonDraw, IDirect3DVertexBuffer7* buffer, DWORD start, DWORD count) {
        static IDirect3DVertexBuffer7* mine = nullptr; static std::vector<unsigned char> last; static LONG version = 0; static DWORD lastFvf = 0;
        const int mode = moonDraw ? On() : 0;
        if (!(mode & 1) || !copyOn || (mode & 32) || !buffer || !count || count > 4096) return;
        D3DVERTEXBUFFERDESC vd = {}; vd.dwSize = sizeof(vd);
        if (FAILED(buffer->GetVertexBufferDesc(&vd)) || start + count > vd.dwNumVertices) return;
        DWORD uvOff = 0; const DWORD stride = FvfStride(vd.dwFVF, uvOff);
        if (!stride || (vd.dwFVF & D3DFVF_POSITION_MASK) != D3DFVF_XYZ) return;
        std::vector<unsigned char> now(size_t(count) * stride);
        void* data = nullptr; DWORD size = 0;
        if (FAILED(buffer->Lock(DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, &data, &size)) || !data) return;
        memcpy(now.data(), static_cast<const unsigned char*>(data) + size_t(start) * stride, now.size());
        buffer->Unlock();
        if (!mine || now != last || vd.dwFVF != lastFvf) {
            IDirect3D7* d3d = nullptr; IDirect3DVertexBuffer7* made = nullptr;
            if (SUCCEEDED(d->GetDirect3D(&d3d)) && d3d) {
                D3DVERTEXBUFFERDESC nd = {}; nd.dwSize = sizeof(nd); nd.dwCaps = D3DVBCAPS_WRITEONLY; nd.dwFVF = vd.dwFVF; nd.dwNumVertices = count;
                if (FAILED(d3d->CreateVertexBuffer(&nd, &made, 0))) made = nullptr;
                d3d->Release();
            }
            void* out = nullptr; DWORD outSize = 0;
            if (made && SUCCEEDED(made->Lock(DDLOCK_WRITEONLY | DDLOCK_WAIT | DDLOCK_DISCARDCONTENTS, &out, &outSize)) && out) {
                memcpy(out, now.data(), now.size());
                const float k = (version & 1) ? 1.00001f : 0.99999f;
                for (DWORD i = 0; i < count; ++i) { float* v = reinterpret_cast<float*>(static_cast<unsigned char*>(out) + size_t(i) * stride); v[0] *= k; v[1] *= k; v[2] *= k; }
                made->Unlock();
                if (mine) mine->Release();
                mine = made; last.swap(now); lastFvf = vd.dwFVF; ++version; InterlockedIncrement(&copies);
            } else if (made) { made->Release(); }
        }
        vb = mine;
    }
};
static volatile LONG haloDropped = 0;
static bool DropHalo() { if (!(On() & 8)) return false; InterlockedIncrement(&haloDropped); return true; }
// [sky] moon_log=N (diagnostic, capture only): every N frames, and on every compare-view (2001) frame, one line about the
// moon mesh's draw: its vertex buffer (FVF, stride), start / count / index range, cull mode, world matrix, and the texture
// coordinates in the buffer and in the game's mesh array (moon.l3d, [0xFA272C] -> +0x10 -> [0] -> +8 -> [k] -> +0x14 / +0x10)
// against u = 0.25 + 0.0025 (cos p x - sin p z), v = 0.25 + 0.0025 y with p = [0xFA2724]. 0 = off.
static int logEvery = 0;
static void LogVb(IDirect3DDevice7* device, IDirect3DVertexBuffer7* buffer, DWORD start, DWORD count, const WORD* indices, DWORD indexCount, bool original) {
    if (!LogFile || logEvery <= 0 || !buffer) return;
    static LONG lastFrame = -1000000; static LONG lastSeq = 0; static LONG drawFrame = -1, drawsThisFrame = 0;
    if (drawFrame != Frames) { drawFrame = Frames; drawsThisFrame = 0; }
    ++drawsThisFrame;
    static LONG loggedFrame = -1;
    if (Frames != loggedFrame) {
        if (!original && Frames - lastFrame < logEvery) return;
        lastFrame = Frames; loggedFrame = Frames;
    }
    float phase = 0.f; Read(reinterpret_cast<const void*>(uintptr_t(0x00fa2724)), &phase, 4);
    const float c = std::cos(phase), sn = std::sin(phase);
    D3DVERTEXBUFFERDESC vd = {}; vd.dwSize = sizeof(vd);
    buffer->GetVertexBufferDesc(&vd);
    DWORD uvOff = 0; const DWORD stride = FvfStride(vd.dwFVF, uvOff);
    DWORD cull = 0; device->GetRenderState(D3DRENDERSTATE_CULLMODE, &cull);
    DWORD lighting = 0, ambient = 0, op[4] = {}; device->GetRenderState(D3DRENDERSTATE_LIGHTING, &lighting); device->GetRenderState(D3DRENDERSTATE_AMBIENT, &ambient);
    device->GetTextureStageState(0, D3DTSS_COLOROP, &op[0]); device->GetTextureStageState(0, D3DTSS_COLORARG1, &op[1]); device->GetTextureStageState(0, D3DTSS_COLORARG2, &op[2]); device->GetTextureStageState(0, D3DTSS_ALPHAOP, &op[3]);
    D3DMATERIAL7 mat = {}; device->GetMaterial(&mat);
    D3DMATRIX world = {}; device->GetTransform(D3DTRANSFORMSTATE_WORLD, &world);
    DWORD imin = 0xffff, imax = 0;
    for (DWORD k = 0; indices && k < indexCount; ++k) { imin = (std::min)(imin, DWORD(indices[k])); imax = (std::max)(imax, DWORD(indices[k])); }
    float vbErr[2] = {-1.f, -1.f}, uvLo[2] = {9.f, 9.f}, uvHi[2] = {-9.f, -9.f}; float first[5] = {}; int locked = 0; DWORD n = 0;
    void* data = nullptr; DWORD size = 0;
    if (stride && SUCCEEDED(buffer->Lock(DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, &data, &size)) && data) {
        locked = 1; vbErr[0] = vbErr[1] = 0.f;
        for (DWORD i = start; i < start + count && i < vd.dwNumVertices; ++i, ++n) {
            const float* v = reinterpret_cast<const float*>(static_cast<const unsigned char*>(data) + size_t(i) * stride);
            const float* t = reinterpret_cast<const float*>(static_cast<const unsigned char*>(data) + size_t(i) * stride + uvOff);
            const float eu = 0.25f + 0.0025f * (c * v[0] - sn * v[2]), ev = 0.25f + 0.0025f * v[1];
            vbErr[0] = (std::max)(vbErr[0], std::abs(t[0] - eu)); vbErr[1] = (std::max)(vbErr[1], std::abs(t[1] - ev));
            for (int j = 0; j < 2; ++j) { uvLo[j] = (std::min)(uvLo[j], t[j]); uvHi[j] = (std::max)(uvHi[j], t[j]); }
            if (i == start) { first[0] = v[0]; first[1] = v[1]; first[2] = v[2]; first[3] = t[0]; first[4] = t[1]; }
        }
        buffer->Unlock();
    }
    // the game's mesh array
    float meshErr[2] = {-1.f, -1.f}, vbVsMesh = -1.f; DWORD meshCount = 0;
    DWORD mesh = 0, list = 0, sub = 0, elems = 0, elem = 0, verts = 0, vcount = 0;
    if (Read(reinterpret_cast<const void*>(uintptr_t(0x00fa272c)), &mesh, 4) && mesh && Read(reinterpret_cast<const void*>(uintptr_t(mesh + 0x10)), &list, 4) && list &&
        Read(reinterpret_cast<const void*>(uintptr_t(list)), &sub, 4) && sub && Read(reinterpret_cast<const void*>(uintptr_t(sub + 8)), &elems, 4) && elems &&
        Read(reinterpret_cast<const void*>(uintptr_t(elems)), &elem, 4) && elem && Read(reinterpret_cast<const void*>(uintptr_t(elem + 0x14)), &verts, 4) && verts &&
        Read(reinterpret_cast<const void*>(uintptr_t(elem + 0x10)), &vcount, 4) && vcount && vcount <= 4096) {
        std::vector<float> m(size_t(vcount) * 8);
        if (Read(reinterpret_cast<const void*>(uintptr_t(verts)), m.data(), m.size() * 4)) {
            meshCount = vcount; meshErr[0] = meshErr[1] = 0.f;
            for (DWORD i = 0; i < vcount; ++i) {
                const float* v = &m[size_t(i) * 8];
                meshErr[0] = (std::max)(meshErr[0], std::abs(v[3] - (0.25f + 0.0025f * (c * v[0] - sn * v[2]))));
                meshErr[1] = (std::max)(meshErr[1], std::abs(v[4] - (0.25f + 0.0025f * v[1])));
            }
            if (locked && n) vbVsMesh = (std::abs(first[3] - m[3]) + std::abs(first[4] - m[4]));
        }
    }
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"sky-moon-vb\",\"seq\":%ld,\"frame\":%ld,\"camera\":%ld,\"view\":\"%s\",\"vb\":\"%p\",\"fvf\":\"%08lx\",\"stride\":%lu,\"vb_vertices\":%lu,\"caps\":\"%08lx\","
        "\"start\":%lu,\"count\":%lu,\"indices\":%lu,\"index_range\":[%lu,%lu],\"cull\":%lu,\"phase\":%.4f,\"locked\":%d,\"vb_uv\":[%.4f,%.4f,%.4f,%.4f],\"vb_err\":[%.4f,%.4f],"
        "\"first\":[%.2f,%.2f,%.2f,%.4f,%.4f],\"mesh_vertices\":%lu,\"mesh_err\":[%.4f,%.4f],\"vb_vs_mesh0\":%.4f,"
        "\"world\":[%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.1f,%.1f,%.1f],\"draw_in_frame\":%ld,\"lighting\":%lu,\"ambient\":\"%08lx\",\"stage0\":[%lu,%lu,%lu,%lu],"
        "\"material\":{\"diffuse\":[%.3f,%.3f,%.3f,%.3f],\"ambient\":[%.3f,%.3f,%.3f],\"emissive\":[%.3f,%.3f,%.3f]}}\n",
        ++lastSeq, Frames, ::bw_capture::CameraFrameNow(), original ? "2001" : "remix", static_cast<void*>(buffer), vd.dwFVF, stride, vd.dwNumVertices, vd.dwCaps,
        start, count, indexCount, imin, imax, cull, phase, locked, uvLo[0], uvHi[0], uvLo[1], uvHi[1], vbErr[0], vbErr[1],
        first[0], first[1], first[2], first[3], first[4], meshCount, meshErr[0], meshErr[1], vbVsMesh,
        world._11, world._12, world._13, world._21, world._22, world._23, world._31, world._32, world._33, world._41, world._42, world._43, drawsThisFrame, lighting, ambient, op[0], op[1], op[2], op[3],
        mat.diffuse.r, mat.diffuse.g, mat.diffuse.b, mat.diffuse.a, mat.ambient.r, mat.ambient.g, mat.ambient.b, mat.emissive.r, mat.emissive.g, mat.emissive.b);
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
}
static void Configure(const wchar_t* configuration) {
    wchar_t text[MAX_PATH] = {};
    GetPrivateProfileStringW(L"sky", L"moon_file", L"", text, MAX_PATH, configuration);
    wcsncpy_s(file, text, _TRUNCATE);
    if (file[0] && file[1] != L':' && !(file[0] == L'\\' && file[1] == L'\\')) {   // relative: from the game's folder
        wchar_t exe[MAX_PATH] = {};
        const DWORD got = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        wchar_t* slash = got && got < MAX_PATH ? wcsrchr(exe, L'\\') : nullptr;
        if (slash) { slash[1] = 0; const std::wstring full = std::wstring(exe) + (file[0] == L'\\' || file[0] == L'/' ? file + 1 : file); if (full.size() < MAX_PATH) wcsncpy_s(file, full.c_str(), _TRUNCATE); }
    }
    glow = (std::max)(0, (std::min)(255, int(GetPrivateProfileIntW(L"sky", L"moon_glow", 8, configuration))));
    GetPrivateProfileStringW(L"sky", L"moon_glow_alt", L"", text, MAX_PATH, configuration);
    glowCount = 0;
    for (wchar_t* q = text; *q && glowCount < 8;) {
        wchar_t* end = nullptr; const long g = wcstol(q, &end, 10);
        if (end == q || *end != L'@') break;
        const long a = wcstol(end + 1, &end, 10);
        if (*end != L'-') break;
        const long b = wcstol(end + 1, &end, 10);
        glowBy[glowCount] = int((std::max)(0L, (std::min)(255L, g))); glowFrom[glowCount] = a; glowTo[glowCount++] = b;
        q = end; while (*q == L',' || *q == L' ') ++q;
    }
    GetPrivateProfileStringW(L"sky", L"moon_emit", L"", text, 32, configuration);
    if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v) && v >= 0.f && v <= 8.f) emit = v; }
    litDiv = (std::max)(1, (std::min)(64, int(GetPrivateProfileIntW(L"sky", L"moon_lit_div", 16, configuration))));
    skyOn = GetPrivateProfileIntW(L"sky", L"moon_sky", 0, configuration) != 0 ? 1 : 0;
    skyMark = GetPrivateProfileIntW(L"sky", L"moon_sky_mark", 0, configuration) != 0 ? 1 : 0;
    skyLight = GetPrivateProfileIntW(L"sky", L"moon_sky_light", 0, configuration) != 0 ? 1 : 0;
    GetPrivateProfileStringW(L"sky", L"moon_sky_light_alt", L"", text, MAX_PATH, configuration);
    skyLightCount = 0;
    for (wchar_t* q = text; *q && skyLightCount < 8;) {
        wchar_t* end = nullptr; const long m = wcstol(q, &end, 10);
        if (end == q || *end != L'@') break;
        const long a = wcstol(end + 1, &end, 10);
        if (*end != L'-') break;
        const long b = wcstol(end + 1, &end, 10);
        skyLightBy[skyLightCount] = m != 0 ? 1 : 0; skyLightFrom[skyLightCount] = a; skyLightTo[skyLightCount++] = b;
        q = end; while (*q == L',' || *q == L' ') ++q;
    }
    GetPrivateProfileStringW(L"sky", L"moon_sky_mark_alt", L"", text, MAX_PATH, configuration);
    skyMarkCount = 0;
    for (wchar_t* q = text; *q && skyMarkCount < 8;) {
        wchar_t* end = nullptr; const long m = wcstol(q, &end, 10);
        if (end == q || *end != L'@') break;
        const long a = wcstol(end + 1, &end, 10);
        if (*end != L'-') break;
        const long b = wcstol(end + 1, &end, 10);
        skyMarkBy[skyMarkCount] = m != 0 ? 1 : 0; skyMarkFrom[skyMarkCount] = a; skyMarkTo[skyMarkCount++] = b;
        q = end; while (*q == L',' || *q == L' ') ++q;
    }
    GetPrivateProfileStringW(L"sky", L"moon_sky_level", L"", text, 64, configuration);
    if (text[0]) {
        float v[3] = {}; const int n = swscanf_s(text, L"%f,%f,%f", &v[0], &v[1], &v[2]);
        for (int c = 0; c < 3; ++c) { const float x = n >= 3 ? v[c] : v[0]; if (n >= 1 && std::isfinite(x) && x >= 0.f && x <= 4.f) skyLevel[c] = x; }
    }
    { const int g = int(GetPrivateProfileIntW(L"sky", L"moon_sky_gain", 1, configuration)); skyGain = g >= 16 ? 16 : g >= 8 ? 8 : g >= 4 ? 4 : g >= 2 ? 2 : 1; }
    GetPrivateProfileStringW(L"sky", L"moon_sky_gain_alt", L"", text, MAX_PATH, configuration);
    skyGainCount = 0;
    for (wchar_t* q = text; *q && skyGainCount < 8;) {
        wchar_t* end = nullptr; const long g = wcstol(q, &end, 10);
        if (end == q || *end != L'@') break;
        const long a = wcstol(end + 1, &end, 10);
        if (*end != L'-') break;
        const long b = wcstol(end + 1, &end, 10);
        skyGainBy[skyGainCount] = g >= 16 ? 16 : g >= 8 ? 8 : g >= 4 ? 4 : g >= 2 ? 2 : 1; skyGainFrom[skyGainCount] = a; skyGainTo[skyGainCount++] = b;
        q = end; while (*q == L',' || *q == L' ') ++q;
    }
    // moon_sky_level_alt=r:g:b@A-B,...
    GetPrivateProfileStringW(L"sky", L"moon_sky_level_alt", L"", text, MAX_PATH, configuration);
    skyLevelCount = 0;
    for (wchar_t* q = text; *q && skyLevelCount < 8;) {
        float v[3] = {}; wchar_t* end = q; bool ok = true;
        for (int c = 0; c < 3 && ok; ++c) { wchar_t* e2 = nullptr; v[c] = float(wcstod(end, &e2)); ok = e2 != end && std::isfinite(v[c]) && v[c] >= 0.f && v[c] <= 4.f; end = e2; if (c < 2) { if (*end == L':') ++end; else ok = false; } }
        if (!ok || *end != L'@') break;
        const long a = wcstol(end + 1, &end, 10);
        if (*end != L'-') break;
        const long b = wcstol(end + 1, &end, 10);
        for (int c = 0; c < 3; ++c) skyLevelBy[skyLevelCount][c] = v[c]; skyLevelFrom[skyLevelCount] = a; skyLevelTo[skyLevelCount++] = b;
        q = end; while (*q == L',' || *q == L' ') ++q;
    }
    copyOn = GetPrivateProfileIntW(L"sky", L"moon_copy", 1, configuration) != 0 ? 1 : 0;
    GetPrivateProfileStringW(L"sky", L"moon_emit_alt", L"", text, MAX_PATH, configuration);
    emitCount = 0;
    for (wchar_t* q = text; *q && emitCount < 8;) {
        wchar_t* end = nullptr; const double e = wcstod(q, &end);
        if (end == q || *end != L'@') break;
        const long a = wcstol(end + 1, &end, 10);
        if (*end != L'-') break;
        const long b = wcstol(end + 1, &end, 10);
        emitBy[emitCount] = float((std::max)(0.0, (std::min)(8.0, e))); emitFrom[emitCount] = a; emitTo[emitCount++] = b;
        q = end; while (*q == L',' || *q == L' ') ++q;
    }
    logEvery = (std::max)(0, int(GetPrivateProfileIntW(L"sky", L"moon_log", 0, configuration)));
    cut = (std::max)(0, (std::min)(255, int(GetPrivateProfileIntW(L"sky", L"moon_cut", 128, configuration))));
    GetPrivateProfileStringW(L"sky", L"moon_fit", L"", text, 32, configuration);
    if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v) && v > 0.f && v < 64.f) fitMax = v; }
    GetPrivateProfileStringW(L"sky", L"moon_days", L"", text, MAX_PATH, configuration);
    daysCount = 0;
    for (wchar_t* q = text; *q && daysCount < 8;) {
        wchar_t* end = nullptr; const long d = wcstol(q, &end, 10);
        if (end == q || *end != L'@') break;
        const long a = wcstol(end + 1, &end, 10);
        if (*end != L'-') break;
        const long b = wcstol(end + 1, &end, 10);
        daysBy[daysCount] = d; daysFrom[daysCount] = a; daysTo[daysCount++] = b;
        q = end; while (*q == L',' || *q == L' ') ++q;
    }
    GetPrivateProfileStringW(L"sky", L"moon_alt", L"", text, MAX_PATH, configuration);
    altCount = 0;
    for (wchar_t* q = text; *q && altCount < 8;) {
        wchar_t* end = nullptr; const long m = wcstol(q, &end, 10);
        if (end == q || *end != L'@') break;
        const long a = wcstol(end + 1, &end, 10);
        if (*end != L'-') break;
        const long b = wcstol(end + 1, &end, 10);
        altMode[altCount] = (m >= 0 && m <= 255) ? int(m) : 0; altFrom[altCount] = a; altTo[altCount++] = b;
        q = end; while (*q == L',' || *q == L' ') ++q;
    }
}
static void Log(FILE* f) {
    if (!file[0] && !daysCount) return;
    MEMORYSTATUSEX ms = {}; ms.dwLength = sizeof(ms); GlobalMemoryStatusEx(&ms);
    // [sky] moon_file: [mode, loaded (1) / failed (-1), mesh draws with the smooth texture, halo draws with it, fallbacks,
    //   textures checked, misfits, last fit (steps), file read ms, upload ms, check ms, address space used MB,
    //   [sky] moon_days frames written, the phase angle [0xFA2724] (radians), halo draws left out (moon_alt bit 8),
    //   texture uploads, vertex copies made (moon_copy), emission level now, draws put in the sky (moon_sky),
    //   moon_sky_light: the game lights' ambient sum r,g,b used, the sum with the bridge's own light r,g,b (-1 = not yet)]
    float phase = 0.f; Read(reinterpret_cast<const void*>(uintptr_t(0x00fa2724)), &phase, 4);
    fprintf(f, ",\"moon\":[%d,%d,%ld,%ld,%ld,%ld,%ld,%.3f,%.1f,%.1f,%.2f,%.0f,%ld,%.3f,%ld,%ld,%ld,%.3f,%ld,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f]", On(), state, swaps, haloSwaps, fallbacks, checks, misfits, lastFit,
        loadMs, uploadMs, checkMs, double(ms.ullTotalVirtual - ms.ullAvailVirtual) / 1048576.0, phaseWrites, phase, haloDropped, uploads, copies, Emit(On()), skyDraws,
        skyLightSum[0], skyLightSum[1], skyLightSum[2], skyLightAll[0], skyLightAll[1], skyLightAll[2]);
}
} // namespace moon
