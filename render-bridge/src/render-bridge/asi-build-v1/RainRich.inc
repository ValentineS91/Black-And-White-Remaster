// [weather] rain_rich=1 (29 Nov 2026, engine "rain and lightning"; user 28 Nov: rain "Denser, longer and lit by the scene").
// Included by RenderBridge.cpp after BurstLight.inc (it reads fire_lights and burst_pool's glows); declared in Weather.inc.
//
// The game's rain stays the driver: every frame the live storms of [0xEEA37C] (centre now +0xA0, radius now +0xB0, strength
// now +0xB4 (ramps in and out with the storm's fade), bytes +0x50: temperature, rain 0..100, snow, -, wind x, wind z) give the
// rain intensity at any point (sum of rain/100 x strength, soft edge over the outer quarter of the radius; what 0x8400E0 writes
// into the weather map the game's own rain reads), the wind (intensity-weighted bytes, x rain_wind units/s, smoothed) and the
// rain's top (the storm's cloud layer). The game's line draws (0x81BBAA) are dropped while this is on.
// Streaks: world-space drops on four jittered grids that fall with the rain (the grid itself moves by (wind, -rain_fall, wind)
// x time, so a drop never wraps or pops), one drop per cell at full intensity (fewer, by a hash against the intensity, in a
// drizzle; each fades in over the last 15 % of its threshold). The grids are layers by view depth (rain_layers near..far:
// 1.5-8, 8-30, 30-100, 100-320 units; cells sized so each layer holds about rain_drops drops in a reference view), each fading
// over rain_overlap of its range into the next, so a drop moving across a boundary cross-fades; the last layer fades out far
// away (the fine, faint drops there read as a rain haze). Each drop is a camera-facing quad from its head to its tail
// (head - velocity x rain_shutter x 0.8..1.2), rain_widths game pixels across by layer (near ones wider; their length on
// screen comes from the perspective: near streaks long, far ones short), alpha rain_alphas by layer, the tail at a quarter.
// Lit in display space (the lighting choice: a path-traced particle field of this size would be noisy and costly): the light
// at the drop is the sky light by hour (rain_light = day, dusk, night levels: about a white object's brightness on screen under
// the storm-darkened sky, tinted half-way toward the game's sky colour [0xFA26A4]: grey by day, moonlit blue and dim at night)
// + each fire light near it (the fire_lights flames, warm, rain_fire = gain, radius; only from dusk, as the fire lights) +
// miracle glows (burst_pool's pools, rain_glow gain) + the lightning flash at the camera (the game's level x rain_flash, cool
// white); the streak's colour = rain_albedo x that light, at most white: never brighter than a white object in that light.
// Drawn once a frame at EndScene, two passes through the display-space blend (colour 0xFFFEFDF3, coverage 0xFFFEFDF2:
// rtx.bwBlendDisplay, the 2001 blend), depth tested (Remix's ray tracing hides drops behind roofs, walls and ground). Nothing is
// done (no draw, about 1 us) when no storm with rain reaches the camera's surroundings. Not indoors, not in 2001 raster frames.
// rain_rich_alt=A-B,... (diagnostic): camera frames where it is off (the old rain_lines look). 0 = off (old).
namespace rain_rich {
static const int Layers = 4;
static LONG altFrom[32] = {}, altTo[32] = {}; static int altCount = 0;
static float nearD[Layers] = {1.5f, 8.f, 30.f, 100.f}, farD[Layers] = {8.f, 30.f, 100.f, 320.f};
static float dropsL[Layers] = {700.f, 1000.f, 1200.f, 1500.f};
static float widthPx[Layers] = {3.f, 2.5f, 2.f, 2.f};
static float alphaL[Layers] = {.45f, .35f, .22f, .12f};
static float cellL[Layers] = {};
static float fall = 9.f, shutter = .1f, windGain = .25f, overlap = .25f, tailAlpha = .25f;
static float tailAlphaNight = -1.f, shutterNight = -1.f;   // [weather] rain_tail_night / rain_shutter_night (9 Dec 2026): < 0 = use day value (old)
static float albedo = .9f, lightDn[3] = {.75f, .5f, .3f};
static float fireGain = .6f, fireRadius = 10.f, glowGain = 1.f, flashGain = 3.f;
static int maxQuads = 16000;
// rain_passes=2: colour + coverage through the display-space blend (picture x (1 - a) + colour x a, the 2001 blend); 1: the colour
// pass only, additive, with the colour less rain_bg x the light (what the covered background would have given: a streak over
// ground of that share of white adds no more than the blend would), half the vertices.
static int passes = 2; static float bg = .35f;
// rain_keep=F: the share of drops kept (a drop exists where its hash < intensity x F: the same grids, sparser), 1 = all.
// rain_keep_var1=F / rain_keep_alt1=A-B,... and rain_keep_var2 / rain_keep_alt2 (diagnostic): another share in these camera frames.
static float keep = 1.f, keepVar[2] = {-1.f, -1.f}; static LONG keepFrom[2][32] = {}, keepTo[2][32] = {}; static int keepCount[2] = {};
static float KeepNow() {
    const LONG f = bw_capture::CameraFrameNow();
    for (int v = 0; v < 2; ++v) if (keepVar[v] >= 0.f) for (int k = 0; k < keepCount[v]; ++k) if (f >= keepFrom[v][k] && f <= keepTo[v][k]) return keepVar[v];
    return keep;
}
// statistics since the last weather line
static LONG frames = 0, quadsSum = 0, quadsMax = 0, cellsSum = 0, skipped = 0, idle = 0; static double genMs = 0, submitMs = 0;
static float intensityCam = 0.f;
static double offset[3] = {}, lastT = -1.0;
static float windNow[2] = {};
struct Storm { float p[3], r, rain, strength, wind[2]; };
static Storm storms[16]; static int stormCount = 0;
static bool AltNow() {
    if (!altCount) return false;
    const LONG f = bw_capture::CameraFrameNow();
    for (int k = 0; k < altCount; ++k) if (f >= altFrom[k] && f <= altTo[k]) return true;
    return false;
}
static bool Active() { return mode != 0 && !BWTourGameColour && !AltNow() && !interior::Inside(); }
static void ReadStorms() {
    stormCount = 0;
    int guard = 0;
    for (DWORD s = weather_tools::Dword(0x00eea37c); s && guard < 64 && stormCount < 16; s = weather_tools::Dword(s + 0x3bc), ++guard) {
        DWORD dead = 1; Storm st = {}; unsigned char b[6] = {};
        if (!weather_tools::Readable(s + 0x94, &dead, 4) || dead || !weather_tools::Readable(s + 0xa0, st.p, 12) || !weather_tools::Readable(s + 0xb0, &st.r, 4) ||
            !weather_tools::Readable(s + 0xb4, &st.strength, 4) || !weather_tools::Readable(s + 0x50, b, 6)) continue;
        if (!std::isfinite(st.p[0]) || !std::isfinite(st.p[1]) || !std::isfinite(st.p[2]) || !std::isfinite(st.r) || !(st.r > 1.f) || st.r > 20000.f ||
            !std::isfinite(st.strength) || !(st.strength > 0.f)) continue;
        st.rain = (std::min)(1.f, float(b[1]) / 100.f) * (std::min)(1.f, st.strength);
        if (!(st.rain > .01f)) continue;
        if (!(st.p[1] > 40.f) || st.p[1] > 3000.f) st.p[1] = 300.f;
        st.wind[0] = float(static_cast<signed char>(b[4])); st.wind[1] = float(static_cast<signed char>(b[5]));
        storms[stormCount++] = st;
    }
}
static float Edge(float d, float r) {
    const float a = .75f * r;
    if (d <= a) return 1.f;
    if (d >= r) return 0.f;
    const float t = (d - a) / (r - a);
    return 1.f - t * t * (3.f - 2.f * t);
}
// Intensity 0..1 and the rain's top (cloud layer) at (x, z).
static float Intensity(float x, float z, float* top) {
    float sum = 0.f, t = 0.f;
    for (int k = 0; k < stormCount; ++k) {
        const Storm& s = storms[k];
        const float dx = x - s.p[0], dz = z - s.p[2];
        const float d2 = dx * dx + dz * dz;
        if (d2 >= s.r * s.r) continue;
        const float w = s.rain * Edge(std::sqrt(d2), s.r);
        sum += w; t = (std::max)(t, s.p[1]);
    }
    if (top) *top = t;
    return (std::min)(1.f, sum);
}
static unsigned long long Hash(long long a, long long b, long long c, int layer) {
    unsigned long long x = (unsigned long long)a * 0x9E3779B97F4A7C15ull ^ (unsigned long long)b * 0xC2B2AE3D27D4EB4Full ^ (unsigned long long)c * 0x165667B19E3779F9ull ^ (unsigned long long)(layer + 1) * 0x27D4EB2F165667C5ull;
    x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 27; x *= 0x94D049BB133111EBull; x ^= x >> 31;
    return x;
}
static float U(unsigned long long h, int k) { return float((h >> (k * 16)) & 0xffffu) / 65536.f; }
struct Near { float p[3], c[3], r2, gain; };
static std::vector<TLVertex> quads;
static void Submit(IDirect3DDevice7* d);
static void Draw(IDirect3DDevice7* d) {
    if (!mode) return;
    if (!Active()) return;
    const double t0 = rain_lines::Now();
    ReadStorms();
    float eye[3]; weather_tools::CameraPosition(eye);
    const CpuCamera cam = CpuCamera::Read();
    if (!stormCount || !cam.valid || !std::isfinite(eye[0])) { ++idle; lastT = -1.0; return; }
    // Any rain within reach of the camera?
    float topCam = 0.f;
    intensityCam = Intensity(eye[0], eye[2], &topCam);
    bool any = intensityCam > 0.f;
    const float reach = farD[Layers - 1] * (1.f + overlap);
    for (int k = 0; k < stormCount && !any; ++k) {
        const float dx = eye[0] - storms[k].p[0], dz = eye[2] - storms[k].p[2];
        any = std::sqrt(dx * dx + dz * dz) < storms[k].r + reach;
    }
    if (!any) { ++idle; lastT = -1.0; return; }
    // Time step; wind toward the intensity-weighted storm wind at the camera; the falling grids' offset.
    static LARGE_INTEGER freq = {}; if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER qpc; QueryPerformanceCounter(&qpc);
    const double now = double(qpc.QuadPart) / double(freq.QuadPart);
    const float dt = lastT < 0.0 ? 0.f : float((std::min)(.1, (std::max)(0.0, now - lastT)));
    lastT = now;
    {
        float w[2] = {}, ws = 0.f;
        for (int k = 0; k < stormCount; ++k) {
            const float dx = eye[0] - storms[k].p[0], dz = eye[2] - storms[k].p[2];
            const float e = storms[k].rain * Edge(std::sqrt(dx * dx + dz * dz), storms[k].r + reach) + 1.e-4f;
            w[0] += e * storms[k].wind[0]; w[1] += e * storms[k].wind[1]; ws += e;
        }
        const float k = (std::min)(1.f, dt * .5f);
        for (int j = 0; j < 2; ++j) windNow[j] += (w[j] / ws * windGain - windNow[j]) * (lastT < 0.0 || dt == 0.f ? 1.f : k);
    }
    const float vel[3] = {windNow[0], -fall, windNow[1]};
    for (int j = 0; j < 3; ++j) offset[j] += double(vel[j]) * double(dt);
    // The light: sky by hour (tinted half-way to the game's sky colour), fires and glows near the camera, the flash.
    const float b = sky_time::Blend();
    const float level = b <= 1.f ? lightDn[0] + (lightDn[1] - lightDn[0]) * b : lightDn[1] + (lightDn[2] - lightDn[1]) * (b - 1.f);
    float sky[4]; sky_time::SkyState(sky);
    const float sm = (std::max)({sky[0], sky[1], sky[2], 1.e-3f});
    float base[3];
    for (int j = 0; j < 3; ++j) base[j] = level * (.5f + .5f * sky[j] / sm);
    // the flash lights the rain only where the flash itself is shown (not in flash_alt / flash_light_alt windows)
    const float flash = weather_flash::AltNow() || weather_flash::LightAltNow() ? 0.f : weather_flash::raw * flashGain;
    const float flashTint[3] = {.85f, .92f, 1.f};
    for (int j = 0; j < 3; ++j) base[j] += flash * flashTint[j];
    static std::vector<Near> lights; lights.clear();
    const float night = (std::min)(1.f, (std::max)(0.f, b - .5f));
    if (fireGain > 0.f && night > 0.f) {
        const float fm = (std::max)({sky_time::fireColour[0], sky_time::fireColour[1], sky_time::fireColour[2], 1.e-3f});
        for (const fire_lights::Point& f : fire_lights::previous) {
            const float dx = f.p[0] - eye[0], dy = f.p[1] - eye[1], dz = f.p[2] - eye[2];
            if (dx * dx + dy * dy + dz * dz > (reach + 60.f) * (reach + 60.f) || lights.size() >= 24) continue;
            Near n = {{f.p[0], f.p[1] + sky_time::fireLift, f.p[2]}, {sky_time::fireColour[0] / fm, sky_time::fireColour[1] / fm, sky_time::fireColour[2] / fm}, fireRadius * fireRadius, fireGain * night};
            lights.push_back(n);
        }
    }
    if (glowGain > 0.f) for (const rain_glows::Glow& g : rain_glows::now) {
        if (lights.size() >= 32) break;
        Near n = {{g.p[0], g.p[1], g.p[2]}, {g.c[0], g.c[1], g.c[2]}, -(g.r * g.r), glowGain};   // r2 < 0: a glow's (1 - (d/r)^2)^2 falloff
        lights.push_back(n);
    }
    auto lightAt = [&](const float p[3], float out[3]) {
        for (int j = 0; j < 3; ++j) out[j] = base[j];
        for (const Near& n : lights) {
            const float dx = p[0] - n.p[0], dy = p[1] - n.p[1], dz = p[2] - n.p[2], d2 = dx * dx + dy * dy + dz * dz;
            float k;
            if (n.r2 > 0.f) k = n.gain / (1.f + d2 / n.r2);
            else { const float x = 1.f - d2 / -n.r2; if (x <= 0.f) continue; k = n.gain * x * x; }
            for (int j = 0; j < 3; ++j) out[j] += k * n.c[j];
        }
    };
    auto toView = [&](const float w[3], float v[3]) {
        for (int k = 0; k < 3; ++k) v[k] = w[0] * cam.r[0 * 3 + k] + w[1] * cam.r[1 * 3 + k] + w[2] * cam.r[2 * 3 + k] + cam.t[k];
    };
    auto toWorld = [&](const float v[3], float w[3]) {
        const float dd[3] = {v[0] - cam.t[0], v[1] - cam.t[1], v[2] - cam.t[2]};
        for (int j = 0; j < 3; ++j) w[j] = dd[0] * cam.inv[0 * 3 + j] + dd[1] * cam.inv[1 * 3 + j] + dd[2] * cam.inv[2 * 3 + j];
    };
    const float zNear = cam.nearPlane * 1.02f;
    const float W = 2.f * cam.halfW, H = 2.f * cam.halfH;
    float topMax = 0.f;
    for (int k = 0; k < stormCount; ++k) topMax = (std::max)(topMax, storms[k].p[1]);
    quads.clear();
    LONG cells = 0;
    const float keepNow = KeepNow();
    const float nightFrac = (std::min)(1.f, (std::max)(0.f, b - 1.f));
    const float tailNow = tailAlphaNight >= 0.f ? tailAlpha + (tailAlphaNight - tailAlpha) * nightFrac : tailAlpha;
    const float shutterNow = shutterNight >= 0.f ? shutter + (shutterNight - shutter) * nightFrac : shutter;
    for (int L = 0; L < Layers; ++L) {
        const float s = cellL[L];
        if (!(s > 0.f)) continue;
        const float a = (std::max)(zNear, nearD[L] * (1.f - overlap)), bz = farD[L] * (1.f + overlap);
        if (bz <= a) continue;
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (int c = 0; c < 8; ++c) {
            const float z = (c & 4) ? bz : a;
            const float v[3] = {((c & 1) ? 1.f : -1.f) * z / cam.cotX * 1.05f, ((c & 2) ? 1.f : -1.f) * z / cam.cotY * 1.05f, z};
            float w[3]; toWorld(v, w);
            for (int j = 0; j < 3; ++j) { lo[j] = (std::min)(lo[j], w[j]); hi[j] = (std::max)(hi[j], w[j]); }
        }
        lo[1] = (std::max)(lo[1], -10.f); hi[1] = (std::min)(hi[1], topMax);
        if (hi[1] <= lo[1]) continue;
        long long i0[3], i1[3];
        double n = 1.0;
        for (int j = 0; j < 3; ++j) {
            i0[j] = (long long)std::floor((double(lo[j]) - offset[j]) / s);
            i1[j] = (long long)std::floor((double(hi[j]) - offset[j]) / s);
            n *= double(i1[j] - i0[j] + 1);
        }
        if (n > 120000.0) { ++skipped; continue; }   // a view this layer cannot cover at its cell size (logged)
        const float ramp = overlap * 2.f;
        for (long long ix = i0[0]; ix <= i1[0]; ++ix) for (long long iz = i0[2]; iz <= i1[2]; ++iz) {
            // the column's intensity once (at the column's centre: the storm's field is smooth over a cell)
            const float cx = float((double(ix) + .5) * s + offset[0]), cz = float((double(iz) + .5) * s + offset[2]);
            float top = 0.f;
            const float I = Intensity(cx, cz, &top) * keepNow;
            if (!(I > 0.f)) continue;
            for (long long iy = i0[1]; iy <= i1[1]; ++iy) {
                ++cells;
                const unsigned long long h = Hash(ix, iy, iz, L);
                const float e = U(h, 0);
                if (e >= I) continue;
                const float P[3] = {float((double(ix) + U(h, 1)) * s + offset[0]), float((double(iy) + U(h, 2)) * s + offset[1]), float((double(iz) + U(h, 3)) * s + offset[2])};
                if (P[1] > top || P[1] < -10.f) continue;
                float vh[3]; toView(P, vh);
                const float z = vh[2];
                if (z < a || z > bz || z < zNear) continue;
                // depth cross-fade with the neighbouring layers (linear ramps over +-overlap of each boundary)
                float wd = 1.f;
                if (L > 0 || nearD[L] > zNear) wd *= (std::min)(1.f, (std::max)(0.f, (z / nearD[L] - (1.f - overlap)) / ramp));
                wd *= (std::min)(1.f, (std::max)(0.f, ((1.f + overlap) - z / farD[L]) / ramp));
                if (wd <= 0.f) continue;
                const float we = (std::min)(1.f, (I - e) / (.15f * (std::max)(I, .2f)));
                const float wt = (std::min)(1.f, (top - P[1]) / 20.f);
                const float alpha = alphaL[L] * wd * we * wt * (.5f + .5f * (std::min)(1.f, I / (std::max)(keepNow, 1.e-3f)));
                if (alpha < 1.f / 255.f) continue;
                const float len = shutterNow * (.8f + .4f * U(h >> 8, 3));
                const float T[3] = {P[0] - vel[0] * len, P[1] - vel[1] * len, P[2] - vel[2] * len};
                float vt[3]; toView(T, vt);
                if (vt[2] < zNear) {   // clip the tail to the near plane
                    const float f = (vh[2] - zNear) / (vh[2] - vt[2]);
                    for (int j = 0; j < 3; ++j) vt[j] = vh[j] + (vt[j] - vh[j]) * f;
                }
                const float hx = cam.halfW * (1.f + cam.cotX * vh[0] / vh[2]), hy = cam.halfH * (1.f - cam.cotY * vh[1] / vh[2]);
                const float tx = cam.halfW * (1.f + cam.cotX * vt[0] / vt[2]), ty = cam.halfH * (1.f - cam.cotY * vt[1] / vt[2]);
                if ((std::max)(hx, tx) < -8.f || (std::min)(hx, tx) > W + 8.f || (std::max)(hy, ty) < -8.f || (std::min)(hy, ty) > H + 8.f) continue;
                if (int(quads.size()) >= 4 * maxQuads) break;
                float dx = hx - tx, dy = hy - ty, l = std::sqrt(dx * dx + dy * dy);
                if (l < .5f) { dx = 0.f; dy = .5f; l = .5f; }
                const float hw = .5f * widthPx[L], nx = -dy / l * hw, ny = dx / l * hw;
                float light[3]; lightAt(P, light);
                DWORD rgb = 0;
                for (int j = 0; j < 3; ++j) rgb |= DWORD((std::min)(1.f, (std::max)(0.f, (passes == 1 ? albedo - bg : albedo) * light[j])) * 255.f + .5f) << (16 - 8 * j);
                const DWORD ah = DWORD(alpha * 255.f + .5f), at = DWORD(alpha * tailNow * 255.f + .5f);
                const float rhwH = cam.nearPlane / vh[2], rhwT = cam.nearPlane / vt[2];
                TLVertex q[4] = {};
                q[0].x = tx + nx; q[0].y = ty + ny; q[0].rhw = rhwT; q[0].diffuse = (at << 24) | rgb;
                q[1].x = tx - nx; q[1].y = ty - ny; q[1].rhw = rhwT; q[1].diffuse = (at << 24) | rgb;
                q[2].x = hx + nx; q[2].y = hy + ny; q[2].rhw = rhwH; q[2].diffuse = (ah << 24) | rgb;
                q[3].x = hx - nx; q[3].y = hy - ny; q[3].rhw = rhwH; q[3].diffuse = (ah << 24) | rgb;
                for (TLVertex& v : q) { v.z = 1.f - v.rhw; quads.push_back(v); }
            }
        }
    }
    const double t1 = rain_lines::Now();
    genMs += t1 - t0;
    ++frames; cellsSum += cells;
    const LONG nq = LONG(quads.size() / 4);
    quadsSum += nq; quadsMax = (std::max)(quadsMax, nq);
    if (!quads.empty()) Submit(d);
    submitMs += rain_lines::Now() - t1;
}
// Two passes through the display-space blend, as rain_lines::Flush (colour 0xFFFEFDF3, then coverage 0xFFFEFDF2: white x
// the same alpha, a hair nearer the camera), at most 16383 quads a call.
static void Submit(IDirect3DDevice7* d) {
    static std::vector<WORD> index;
    if (index.size() < 6 * 16383) { index.clear(); for (WORD q = 0; q < 16383; ++q) { const WORD bq = WORD(4 * q); const WORD six[6] = {bq, WORD(bq + 1), WORD(bq + 2), WORD(bq + 2), WORD(bq + 1), WORD(bq + 3)}; index.insert(index.end(), six, six + 6); } }
    const D3DRENDERSTATETYPE keys[9] = {D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_ZWRITEENABLE, D3DRENDERSTATE_ZFUNC, D3DRENDERSTATE_CULLMODE, D3DRENDERSTATE_ALPHABLENDENABLE,
        D3DRENDERSTATE_SRCBLEND, D3DRENDERSTATE_DESTBLEND, D3DRENDERSTATE_ALPHATESTENABLE, D3DRENDERSTATE_TEXTUREFACTOR};
    const DWORD want[9] = {TRUE, FALSE, D3DCMP_LESSEQUAL, D3DCULL_NONE, TRUE, D3DBLEND_SRCALPHA, D3DBLEND_ONE, FALSE, 0xFFFEFDF3u};
    DWORD was[9] = {}, st[6] = {};
    for (int k = 0; k < 9; ++k) { d->GetRenderState(keys[k], &was[k]); d->SetRenderState(keys[k], want[k]); }
    const D3DTEXTURESTAGESTATETYPE sk[6] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2};
    for (int k = 0; k < 6; ++k) d->GetTextureStageState(0, sk[k], &st[k]);
    IDirectDrawSurface7* texture = nullptr; d->GetTexture(0, &texture);
    d->SetTexture(0, nullptr);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    static std::vector<TLVertex> cover;
    const DWORD total = DWORD(quads.size());
    for (int pass = 0; pass < passes; ++pass) {
        TLVertex* base = quads.data();
        if (pass) {
            cover = quads;
            for (TLVertex& v : cover) { v.diffuse |= 0x00ffffffu; v.rhw *= 1.003f; v.z = 1.f - v.rhw; }
            base = cover.data();
            d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEFDF2u);
        }
        for (DWORD first = 0; first < total; first += 4 * 16383) {
            const DWORD n = (std::min)(total - first, DWORD(4 * 16383));
            objects_whole::route = 0;
            IndexedAtCaller(d, D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1, base + first, n, index.data(), n / 4 * 6, 0, nullptr);
        }
    }
    d->SetTexture(0, texture); if (texture) texture->Release();
    for (int k = 0; k < 6; ++k) d->SetTextureStageState(0, sk[k], st[k]);
    for (int k = 0; k < 9; ++k) d->SetRenderState(keys[k], was[k]);
}
static void LogLine(LONG frame) {
    if (!LogFile || !mode) return;
    const double f = frames > 0 ? double(frames) : 1.0;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"rain-rich\",\"frame\":%ld,\"camera_frame\":%ld,\"frames\":%ld,\"idle\":%ld,\"storms\":%d,\"intensity_camera\":%.2f,\"wind\":[%.2f,%.2f],\"quads_mean\":%.0f,\"quads_max\":%ld,\"cells_mean\":%.0f,\"skipped_layers\":%ld,\"gen_ms\":%.3f,\"submit_ms\":%.3f,\"flash_raw\":%.3f,\"lights\":%zu}\n",
        frame, bw_capture::CameraFrameNow(), frames, idle, stormCount, intensityCam, windNow[0], windNow[1], double(quadsSum) / f, quadsMax, double(cellsSum) / f, skipped, genMs / f, submitMs / f,
        weather_flash::raw, rain_glows::now.size());
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    frames = quadsSum = quadsMax = cellsSum = skipped = idle = 0; genMs = submitMs = 0;
}
static void Configure(const wchar_t* configuration) {
    wchar_t text[256] = {};
    mode = GetPrivateProfileIntW(L"weather", L"rain_rich", 0, configuration) != 0 ? 1 : 0;
    auto list = [&](const wchar_t* key, float* out, int n, float lo, float hi) {
        GetPrivateProfileStringW(L"weather", key, L"", text, 256, configuration);
        if (!text[0]) return;
        float v[8] = {};
        const int got = swscanf_s(text, L"%f,%f,%f,%f,%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
        if (got != n) return;
        for (int k = 0; k < n; ++k) if (std::isfinite(v[k]) && v[k] >= lo && v[k] <= hi) out[k] = v[k];
    };
    float layers[Layers + 1] = {nearD[0], nearD[1], nearD[2], nearD[3], farD[3]};
    list(L"rain_layers", layers, Layers + 1, .1f, 5000.f);
    for (int k = 0; k < Layers; ++k) { nearD[k] = layers[k]; farD[k] = (std::max)(layers[k] + .1f, layers[k + 1]); }
    list(L"rain_drops", dropsL, Layers, 0.f, 20000.f);
    list(L"rain_widths", widthPx, Layers, .5f, 16.f);
    list(L"rain_alphas", alphaL, Layers, 0.f, 1.f);
    list(L"rain_light", lightDn, 3, 0.f, 4.f);
    float fire[2] = {fireGain, fireRadius}; list(L"rain_fire", fire, 2, 0.f, 1000.f); fireGain = fire[0]; fireRadius = (std::max)(.5f, fire[1]);
    float one[1];
    one[0] = fall; list(L"rain_fall", one, 1, .1f, 200.f); fall = one[0];
    one[0] = shutter; list(L"rain_shutter", one, 1, .001f, 2.f); shutter = one[0];
    one[0] = shutterNight; list(L"rain_shutter_night", one, 1, .001f, 2.f); shutterNight = one[0];
    one[0] = windGain; list(L"rain_wind", one, 1, 0.f, 10.f); windGain = one[0];
    one[0] = overlap; list(L"rain_overlap", one, 1, .02f, .45f); overlap = one[0];
    one[0] = tailAlpha; list(L"rain_tail", one, 1, 0.f, 1.f); tailAlpha = one[0];
    one[0] = tailAlphaNight; list(L"rain_tail_night", one, 1, 0.f, 1.f); tailAlphaNight = one[0];
    one[0] = albedo; list(L"rain_albedo", one, 1, 0.f, 1.f); albedo = one[0];
    one[0] = glowGain; list(L"rain_glow", one, 1, 0.f, 16.f); glowGain = one[0];
    one[0] = flashGain; list(L"rain_flash", one, 1, 0.f, 64.f); flashGain = one[0];
    one[0] = bg; list(L"rain_bg", one, 1, 0.f, 1.f); bg = one[0];
    passes = (std::max)(1, (std::min)(2, int(GetPrivateProfileIntW(L"weather", L"rain_passes", 2, configuration))));
    maxQuads = (std::max)(100, (std::min)(60000, int(GetPrivateProfileIntW(L"weather", L"rain_max", 16000, configuration))));
    // Cell size per layer: about dropsL drops in the layer's slice of a reference view (4 / (cotX cotY) = 0.8 sr) at full rain.
    for (int k = 0; k < Layers; ++k) {
        const double v = .8 / 3.0 * (double(farD[k]) * farD[k] * farD[k] - double(nearD[k]) * nearD[k] * nearD[k]);
        cellL[k] = dropsL[k] > 0.f ? float(std::cbrt(v / dropsL[k])) : 0.f;
    }
    one[0] = keep; list(L"rain_keep", one, 1, 0.f, 1.f); keep = one[0];
    for (int v = 0; v < 2; ++v) {
        one[0] = -1.f; list(v ? L"rain_keep_var2" : L"rain_keep_var1", one, 1, 0.f, 1.f); keepVar[v] = one[0];
        wchar_t big[1024] = {};
        GetPrivateProfileStringW(L"weather", v ? L"rain_keep_alt2" : L"rain_keep_alt1", L"", big, 1024, configuration);
        keepCount[v] = 0;
        for (wchar_t* q = big; *q && keepCount[v] < 32;) {
            wchar_t* end = nullptr; const long a = wcstol(q, &end, 10);
            if (end == q || *end != L'-') break;
            const long bb = wcstol(end + 1, &end, 10);
            keepFrom[v][keepCount[v]] = a; keepTo[v][keepCount[v]++] = bb;
            q = end; while (*q == L',' || *q == L' ') ++q;
        }
    }
    altCount = 0;
    {
        wchar_t big[1024] = {};
        GetPrivateProfileStringW(L"weather", L"rain_rich_alt", L"", big, 1024, configuration);
        for (wchar_t* q = big; *q && altCount < 32;) {
            wchar_t* end = nullptr; const long a = wcstol(q, &end, 10);
            if (end == q || *end != L'-') break;
            const long bb = wcstol(end + 1, &end, 10);
            altFrom[altCount] = a; altTo[altCount++] = bb;
            q = end; while (*q == L',' || *q == L' ') ++q;
        }
    }
    if (LogFile && mode) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"rain-rich-config\",\"layers\":[%.1f,%.1f,%.1f,%.1f,%.1f],\"cells\":[%.2f,%.2f,%.2f,%.2f],\"widths\":[%.1f,%.1f,%.1f,%.1f],\"alphas\":[%.2f,%.2f,%.2f,%.2f],\"light\":[%.2f,%.2f,%.2f],\"fire\":[%.2f,%.1f],\"fall\":%.1f,\"shutter\":%.3f,\"wind\":%.2f,\"albedo\":%.2f,\"alt\":%d}\n",
            nearD[0], nearD[1], nearD[2], nearD[3], farD[3], cellL[0], cellL[1], cellL[2], cellL[3], widthPx[0], widthPx[1], widthPx[2], widthPx[3], alphaL[0], alphaL[1], alphaL[2], alphaL[3],
            lightDn[0], lightDn[1], lightDn[2], fireGain, fireRadius, fall, shutter, windGain, albedo, altCount);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
} // namespace rain_rich
