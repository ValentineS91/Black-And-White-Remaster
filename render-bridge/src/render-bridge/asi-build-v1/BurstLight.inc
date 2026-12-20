// Burst light (27 Nov 2026, engine "miracles r4"). The game lights things near a fireball burst or a lightning strike on
// the CPU and passes that light in the SPECULAR vertex colour (0 otherwise), which the D3D raster added after texturing,
// untextured, and which Remix ignores. Measured (launch l1 dumps, captures/2026-11-27-miracles-r4): the one-shot bubbles by
// the burst carry 50-173 per channel, the landscape draws by the burst carry it too (their diffuse is unchanged).
//
// [effects] burst_specular=1: a draw (not landscape, not sent whole) whose specular rises above its running baseline gets a
// second, additive pass of that excess: the same triangles a hair nearer the camera, vertex colour = the excess, stage 0
// colour = the vertex colour only (D3DTOP_SELECTARG2), alpha as the game's draw, SRCALPHA/ONE, no depth writes; the
// renderer adds it in display space (rtx.bwAdditiveDisplay), as the raster added the specular. The baseline (per texture and
// vertex count) follows the least specular among that frame's draws, falling at once and rising slowly, so a constant
// specular some glows carry (the worship rings) never passes; and only draws within [effects] burst_near of a burst pool
// (below) count, so a glow with a pulsing specular of its own (the worship site's heart-stand) is left alone. Needs burst_pool.
// [effects] burst_pool=1: each landscape vertex's specular against a running baseline (per 10-unit ground cell, same rule);
// the excess vertices are reduced to a few pools (centre, radius, colour at the centre) sent to the renderer as data lights
// (point lights, specular alpha 0.6875; rtx.bwBurstPool adds them in display space).
// Neither applies in 2001 raster frames (tour key 'colour game'), indoors, or in [effects] burst_alt camera frames.
namespace burst_light {
static LONG altFrom[16] = {}, altTo[16] = {};
static int altCount = 0;
static bool log = false;
static bool AltNow() {
    if (!altCount) return false;
    const LONG c = bw_capture::CameraFrameNow();
    for (int k = 0; k < altCount; ++k) if (c >= altFrom[k] && c <= altTo[k]) return true;
    return false;
}
static bool Off() { return BWTourGameColour != 0 || interior::Inside(); }
// The burst pools of this frame (centre, radius; burst_pool::Lights). A draw's specular excess is a burst's light only near
// one of them: the statue's and the worship site's glows carry a pulsing specular of their own with no light on the ground.
struct Live { float p[3]; float r; };
static std::vector<Live> live;
static float nearDistance = 60.f;   // [effects] burst_near: how far beyond a pool's radius a draw still counts as lit by it
// [effects] burst_lightning_tint=1 (9 Dec 2026): re-tint pale-green lightning excess (g > r and g > b) in burst_pool,
// burst_specular, and LightningSprite billboards toward electric blue-white (0.88, 0.94, 1.0). 0 = off (old).
static bool lightningTint = false;
static inline void TintLightning(float rgb[3]) {
    if (!lightningTint) return;
    if (rgb[1] > rgb[0] * 1.05f && rgb[1] > rgb[2] * 1.05f) {
        const float m = (std::max)(rgb[0], (std::max)(rgb[1], rgb[2]));
        rgb[0] = m * .88f; rgb[1] = m * .94f; rgb[2] = m * 1.f;
    }
}
// The baseline rule shared by both: on the first touch of a frame, the previous frame's value either lowers the baseline
// at once or raises it by `rise` of the difference.
static void Roll(float base[3], const float last[3], float rise) {
    for (int c = 0; c < 3; ++c) base[c] = last[c] < base[c] ? last[c] : base[c] + (last[c] - base[c]) * rise;
}
}

namespace burst_specular {
static bool enabled = false;
static float threshold = 12.f;   // [effects] burst_threshold: least excess (0..255, largest channel) that is drawn
static float rise = 0.01f;       // [effects] burst_rise: share of the gap the baseline rises per frame
static float nearer = 0.003f;    // [effects] burst_nearer: the pass's 1/W raised by this share (nearer the camera)
static volatile LONG passes = 0, logged = 0;
struct Key { float base[3] = {}; float frameMin[3] = {}; LONG frame = 0; LONG born = 0; };
static std::unordered_map<unsigned long long, Key> keys;

static thread_local std::vector<unsigned char> passBuffer;
struct Pass {
    IDirect3DDevice7* device = nullptr;
    D3DPRIMITIVETYPE type = D3DPT_TRIANGLELIST; DWORD fvf = 0, count = 0, indexCount = 0, flags = 0;
    WORD* indices = nullptr; void* caller = nullptr;
    Pass(IDirect3DDevice7* d, D3DPRIMITIVETYPE t, DWORD f, void* vertices, DWORD n, WORD* idx, DWORD ni, DWORD fl, void* c, bool eligible, bool whole) {
        if (!enabled || !d || !eligible || !vertices || !n || burst_light::Off()) return;
        if ((f & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW || !(f & D3DFVF_DIFFUSE) || !(f & D3DFVF_SPECULAR)) return;
        const DWORD stride = TlStride(f);
        if (!stride || n > 65536) return;
        if (whole) {   // a rigid object sent whole: only additive ones (the bubbles); the pass itself goes as screen geometry
            DWORD blend = 0, dst = 0;
            if (FAILED(d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) || !blend ||
                FAILED(d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst)) || dst != D3DBLEND_ONE) return;
        }
        static thread_local std::vector<unsigned char> copy;
        copy.resize(size_t(n) * stride);
        if (!SafeCopy(copy.data(), vertices, copy.size())) return;
        float drawMin[3] = {255.f, 255.f, 255.f};
        bool any = false;
        for (DWORD i = 0; i < n; ++i) {
            DWORD s = 0; memcpy(&s, copy.data() + size_t(i) * stride + 20, 4);
            if (s & 0x00ffffffu) any = true;
            for (int ch = 0; ch < 3; ++ch) drawMin[ch] = (std::min)(drawMin[ch], float((s >> (16 - 8 * ch)) & 0xffu));
        }
        if (!any && keys.empty()) return;
        IDirectDrawSurface7* texture = nullptr;
        d->GetTexture(0, &texture);
        const unsigned long long key = (unsigned long long)(uintptr_t)texture << 20 ^ (unsigned long long)n;
        if (texture) texture->Release();
        auto it = keys.find(key);
        if (it == keys.end()) {
            if (!any) return;   // never lit: nothing to follow
            if (keys.size() > 4096) keys.clear();
            Key k; for (int ch = 0; ch < 3; ++ch) { k.base[ch] = drawMin[ch]; k.frameMin[ch] = drawMin[ch]; }
            k.frame = Frames; k.born = Frames;
            keys.emplace(key, k);
            return;   // first seen: its own baseline
        }
        Key& k = it->second;
        if (k.frame != Frames) {
            if (Frames - k.frame > 120) { for (int ch = 0; ch < 3; ++ch) k.base[ch] = drawMin[ch]; k.born = Frames; }
            else burst_light::Roll(k.base, k.frameMin, rise);
            for (int ch = 0; ch < 3; ++ch) k.frameMin[ch] = drawMin[ch];
            k.frame = Frames;
        } else for (int ch = 0; ch < 3; ++ch) k.frameMin[ch] = (std::min)(k.frameMin[ch], drawMin[ch]);
        if (!any || k.born == Frames || burst_light::live.empty() || burst_light::AltNow()) return;
        float most = 0.f;
        for (DWORD i = 0; i < n; ++i) {
            unsigned char* v = copy.data() + size_t(i) * stride;
            DWORD s = 0, diffuse = 0; memcpy(&s, v + 20, 4); memcpy(&diffuse, v + 16, 4);
            DWORD out = diffuse & 0xff000000u;
            float ex[3];
            for (int ch = 0; ch < 3; ++ch) {
                ex[ch] = (std::max)(0.f, float((s >> (16 - 8 * ch)) & 0xffu) - k.base[ch]);
                most = (std::max)(most, ex[ch]);
            }
            burst_light::TintLightning(ex);
            for (int ch = 0; ch < 3; ++ch) out |= DWORD((std::min)(255.f, ex[ch] + .5f)) << (16 - 8 * ch);
            memcpy(v + 16, &out, 4);
            const DWORD fogOnly = s & 0xff000000u; memcpy(v + 20, &fogOnly, 4);
            float xyzw[4]; memcpy(xyzw, v, 16);
            const bool paired = std::abs(xyzw[2] + xyzw[3] - 1.f) < .002f;   // z = 1 - rhw (the game's CPU projection)
            xyzw[3] *= 1.f + nearer;
            if (paired) xyzw[2] = 1.f - xyzw[3];
            memcpy(v, xyzw, 16);
        }
        if (most < threshold) return;
        {   // near a burst pool? (the draw's vertices back in world space, their mean)
            const CpuCamera camera = CpuCamera::Read();
            if (!camera.valid) return;
            float sum[3] = {}; int m = 0;
            for (DWORD i = 0; i < n; ++i) {
                float xyzw[4]; memcpy(xyzw, copy.data() + size_t(i) * stride, 16);
                float w[3];
                if (!(xyzw[3] > 0.f) || camera.nearPlane / xyzw[3] < 2.f || !camera.Unproject(xyzw[0], xyzw[1], xyzw[3], 0.f, w)) continue;
                for (int j = 0; j < 3; ++j) sum[j] += w[j];
                ++m;
            }
            if (!m) return;
            bool nearPool = false;
            for (const burst_light::Live& l : burst_light::live) {
                const float dx = sum[0] / m - l.p[0], dy = sum[1] / m - l.p[1], dz = sum[2] / m - l.p[2], reach = l.r + burst_light::nearDistance;
                if (dx * dx + dy * dy + dz * dz <= reach * reach) { nearPool = true; break; }
            }
            if (!nearPool) return;
        }
        passBuffer.swap(copy);
        device = d; type = t; fvf = f; count = n; indices = idx; indexCount = ni; flags = fl; caller = c;
        if (burst_light::log && LogFile && Frames % 3 == 0 && InterlockedIncrement(&logged) <= 1500) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"burst-specular\",\"frame\":%ld,\"camera\":%ld,\"count\":%lu,\"key\":\"%llx\",\"base\":[%.1f,%.1f,%.1f],\"most\":%.1f}\n",
                Frames, bw_capture::CameraFrameNow(), n, key, k.base[0], k.base[1], k.base[2], most);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
    }
    ~Pass() {
        if (!device) return;
        IDirect3DDevice7* d = device;
        DWORD blend = 0, src = 0, dst = 0, zwrite = 0, op = 0, arg2 = 0;
        d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend); d->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src);
        d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst); d->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zwrite);
        d->GetTextureStageState(0, D3DTSS_COLOROP, &op); d->GetTextureStageState(0, D3DTSS_COLORARG2, &arg2);
        d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE); d->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE); d->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, FALSE);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2); d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        objects_whole::route = 0;
        IndexedAtCaller(d, type, fvf, passBuffer.data(), count, indices, indexCount, flags, caller);
        InterlockedIncrement(&passes);
        d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, blend); d->SetRenderState(D3DRENDERSTATE_SRCBLEND, src);
        d->SetRenderState(D3DRENDERSTATE_DESTBLEND, dst); d->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, zwrite);
        d->SetTextureStageState(0, D3DTSS_COLOROP, op); d->SetTextureStageState(0, D3DTSS_COLORARG2, arg2);
    }
};
} // namespace burst_specular

namespace burst_pool {
static bool enabled = false;
static float threshold = 8.f;    // [effects] burst_pool_threshold: least excess (0..255, largest channel) of a vertex that counts
static float rise = 0.01f;       // [effects] burst_rise (shared)
static float merge = 60.f;       // [effects] burst_pool_merge: excess vertices within this of a pool's peak join it
static float gain = 1.f;         // [effects] burst_pool_gain: factor on the colour sent
static float reach = 10.f;       // [effects] burst_pool_reach: added to the radius (the raster's interpolation to the next vertex)
// [effects] burst_pool_max_hits (27 Nov 2026, engine "verify"): a frame with more excess vertices than this sends no pools
// (0 = no limit, old). Fireball and lightning bursts light 6-17 landscape vertices; Land 2's view-dependent grey ground
// specular (sun glint, 30-65) rose over ~2000 vertices after a camera jump and gave eight false grey pools (r 73-208) for ~6 s.
static int maxHits = 0;
static int slot = 232, maxPools = 8;
static constexpr int Grid = 512;   // 10-unit cells over the 5120-unit land
struct Cell { float base[3]; float last[3]; LONG frame; LONG born; };
static std::vector<Cell> cells;
struct Hit { float p[3]; float e[3]; float m; };
static std::vector<Hit> hits;
static LONG hitsFrame = 0;
static int active = 0;
static volatile LONG sent = 0, logged = 0;
struct Pool { float p[3] = {}; float r = 0.f; float c[3] = {}; float peak = 0.f; float seed[3] = {}; double sw = 0, sp[3] = {}; int n = 0; };

// A landscape draw (terrain-marked): its vertices' specular against the cells' baselines.
static void Observe(DWORD fvf, const void* vertices, DWORD count) {
    if (!enabled || !vertices || !count || burst_light::Off()) return;
    if ((fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW || !(fvf & D3DFVF_SPECULAR) || !(fvf & D3DFVF_DIFFUSE)) return;
    const DWORD stride = TlStride(fvf);
    if (!stride || count > 65536) return;
    const CpuCamera camera = CpuCamera::Read();
    if (!camera.valid) return;
    static thread_local std::vector<unsigned char> copy;
    copy.resize(size_t(count) * stride);
    if (!SafeCopy(copy.data(), vertices, copy.size())) return;
    if (cells.empty()) cells.assign(size_t(Grid) * Grid, Cell{{0, 0, 0}, {0, 0, 0}, 0, 0});
    if (hitsFrame != Frames) { hits.clear(); hitsFrame = Frames; }
    const float invHalfW = 1.f / camera.halfW, invHalfH = 1.f / camera.halfH;
    const float invCotX = 1.f / camera.cotX, invCotY = 1.f / camera.cotY;
    const unsigned char* const base = copy.data();
    for (DWORD i = 0; i < count; ++i) {
        TLVertex v;
        memcpy(&v, base + size_t(i) * stride, sizeof(v));
        if (!(v.rhw > 0.f)) continue;
        const float depth = camera.nearPlane / v.rhw;
        // Vertices the game left untransformed (rhw far above the near plane's: they land on the eye) are skipped.
        if (!(depth >= 2.f) || !std::isfinite(depth)) continue;
        const float vx = (v.x * invHalfW - 1.f) * depth * invCotX - camera.t[0];
        const float vy = (1.f - v.y * invHalfH) * depth * invCotY - camera.t[1];
        const float vz = depth - camera.t[2];
        const float wx = vx * camera.inv[0] + vy * camera.inv[3] + vz * camera.inv[6];
        const float wy = vx * camera.inv[1] + vy * camera.inv[4] + vz * camera.inv[7];
        const float wz = vx * camera.inv[2] + vy * camera.inv[5] + vz * camera.inv[8];
        if (!std::isfinite(wx) || !std::isfinite(wy) || !std::isfinite(wz)) continue;
        const int gx = int(std::floor(wx * 0.1f + .5f)), gz = int(std::floor(wz * 0.1f + .5f));
        if (gx < 0 || gz < 0 || gx >= Grid || gz >= Grid) continue;
        Cell& c = cells[size_t(gz) * Grid + gx];
        const DWORD sp = v.specular & 0x00ffffffu;
        if (sp == 0 && threshold > 0.f && c.frame == Frames) continue;
        const float s[3] = {float((sp >> 16) & 0xffu), float((sp >> 8) & 0xffu), float(sp & 0xffu)};
        if (c.frame != Frames) {
            if (c.frame == 0 || Frames - c.frame > 120) { for (int k = 0; k < 3; ++k) c.base[k] = s[k]; c.born = Frames; }
            else burst_light::Roll(c.base, c.last, rise);
            for (int k = 0; k < 3; ++k) c.last[k] = s[k];
            c.frame = Frames;
        } else for (int k = 0; k < 3; ++k) c.last[k] = (std::max)(c.last[k], s[k]);
        if ((sp == 0 && threshold > 0.f) || c.born == Frames) continue;
        Hit h; float m = 0.f;
        const float w[3] = {wx, wy, wz};
        for (int k = 0; k < 3; ++k) { h.e[k] = (std::max)(0.f, s[k] - c.base[k]); m = (std::max)(m, h.e[k]); h.p[k] = w[k]; }
        if (m < threshold || hits.size() >= 20000) continue;
        h.m = m; hits.push_back(h);
    }
}

// At BeginScene: the previous frame's excess vertices as pools, sent as data lights.
static void Lights(IDirect3DDevice7* device) {
    std::vector<Pool> pools;
    if (enabled && !burst_light::Off() && !burst_light::AltNow() && hitsFrame == Frames - 1 && !hits.empty() &&
        (maxHits <= 0 || hits.size() <= size_t(maxHits))) {
        std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.m > b.m; });
        for (const Hit& h : hits) {
            Pool* into = nullptr;
            for (Pool& p : pools) {
                const float dx = h.p[0] - p.seed[0], dz = h.p[2] - p.seed[2];
                if (dx * dx + dz * dz <= merge * merge) { into = &p; break; }
            }
            if (!into) {
                if (int(pools.size()) >= maxPools) continue;
                pools.emplace_back();
                into = &pools.back();
                for (int k = 0; k < 3; ++k) { into->seed[k] = h.p[k]; into->c[k] = h.e[k]; }
                into->peak = h.m;
            }
            into->sw += h.m; for (int k = 0; k < 3; ++k) into->sp[k] += double(h.m) * h.p[k];
            ++into->n;
        }
        for (Pool& p : pools) {
            for (int k = 0; k < 3; ++k) p.p[k] = float(p.sp[k] / p.sw);
            // Radius: each member's excess against the peak under the renderer's (1 - x^2)^2 falloff gives one estimate
            // d / sqrt(1 - sqrt(m / peak)); their mean (members between 5 % and 90 % of the peak), else the farthest + 10.
            double rs = 0; int rn = 0; float farthest = 0.f;
            for (const Hit& h : hits) {
                const float dx = h.p[0] - p.seed[0], dz = h.p[2] - p.seed[2];
                if (dx * dx + dz * dz > merge * merge) continue;
                const float ex = h.p[0] - p.p[0], ey = h.p[1] - p.p[1], ez = h.p[2] - p.p[2];
                const float d = std::sqrt(ex * ex + ey * ey + ez * ez);
                farthest = (std::max)(farthest, d);
                const float x = h.m / p.peak;
                if (x > .05f && x < .9f) { rs += d / std::sqrt(1.f - std::sqrt(x)); ++rn; }
            }
            p.r = rn >= 3 ? float(rs / rn) : farthest;
            // The raster spread each lit vertex's light over its triangles to the unlit neighbours one grid step away.
            p.r = (std::min)(250.f, (std::max)(10.f, p.r + reach));
        }
    }
    int used = 0;
    for (int k = 0; k < (std::max)(int(pools.size()), active); ++k) {
        const DWORD s = DWORD(slot + k);
        if (k < int(pools.size())) {
            const Pool& p = pools[k];
            float pc[3] = {p.c[0] / 255.f * gain, p.c[1] / 255.f * gain, p.c[2] / 255.f * gain};
            burst_light::TintLightning(pc);
            D3DLIGHT7 light = {};
            light.dltType = D3DLIGHT_POINT;
            light.dcvDiffuse = {pc[0], pc[1], pc[2], 1.f};
            light.dcvSpecular = {0.f, 0.f, 0.f, .6875f};   // the renderer's mark: a burst pool (rtx.bwBurstPool), never lit
            light.dvPosition = {p.p[0], p.p[1], p.p[2]};
            light.dvRange = p.r;
            light.dvAttenuation0 = 1.f;
            reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device, s, &light);
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, s, TRUE);
            ++used;
        } else {
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, s, FALSE);
        }
    }
    active = used;
    rain_glows::now.clear();   // [weather] rain_rich: the miracle glows light the rain
    for (int k = 0; k < used; ++k) {
        float pc[3] = {pools[k].c[0] / 255.f * gain, pools[k].c[1] / 255.f * gain, pools[k].c[2] / 255.f * gain};
        burst_light::TintLightning(pc);
        rain_glows::now.push_back({{pools[k].p[0], pools[k].p[1], pools[k].p[2]}, pools[k].r, {pc[0], pc[1], pc[2]}});
    }
    burst_light::live.clear();
    for (int k = 0; k < used; ++k) burst_light::live.push_back({{pools[k].p[0], pools[k].p[1], pools[k].p[2]}, pools[k].r});
    InterlockedExchange(&sent, used);
    if (burst_light::log && LogFile && (used || !hits.empty()) && hitsFrame == Frames - 1 && InterlockedIncrement(&logged) <= 1500) {
        float most[3] = {}; for (const Hit& h : hits) for (int k = 0; k < 3; ++k) most[k] = (std::max)(most[k], h.e[k]);
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"burst-pools\",\"frame\":%ld,\"camera\":%ld,\"hits\":%zu,\"most\":[%.0f,%.0f,%.0f],\"pools\":[", Frames, bw_capture::CameraFrameNow(), hits.size(), most[0], most[1], most[2]);
        for (size_t k = 0; k < pools.size(); ++k)
            fprintf(LogFile, "%s[%.1f,%.1f,%.1f,%.1f,%.0f,%.0f,%.0f,%d]", k ? "," : "", pools[k].p[0], pools[k].p[1], pools[k].p[2], pools[k].r, pools[k].c[0], pools[k].c[1], pools[k].c[2], pools[k].n);
        fprintf(LogFile, "]}\n"); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
} // namespace burst_pool
