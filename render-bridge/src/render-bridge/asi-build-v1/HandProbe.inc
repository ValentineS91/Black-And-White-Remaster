#include <string>
// Hand texture probe (24 Nov 2026, diagnostic, written with the Hand log of route 3):
// the stage-0 texture's contents (alpha range and a checksum of 64 sampled texels,
// colour and alpha apart) and the texture-stage states, to tell whether the Hand is
// drawn with other contents or states while the tutorial's hint shows at the cursor
// (the Hand then reached Remix as thin orange fragments).
namespace hand_probe {
static bool on = false;   // [diagnostics] hand_probe=1
static void Write(IDirect3DDevice7* device, FILE* file) {
    if (!on) return;
    IDirectDrawSurface7* texture = nullptr;
    unsigned aLo = 255, aHi = 0, aSum = 0, n = 0, rgbSum = 0, aMix = 0;
    DWORD bits = 0, width = 0, height = 0;
    if (SUCCEEDED(device->GetTexture(0, &texture)) && texture) {
        DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
        if (SUCCEEDED(texture->Lock(nullptr, &desc, DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, nullptr))) {
            bits = desc.ddpfPixelFormat.dwRGBBitCount; width = desc.dwWidth; height = desc.dwHeight;
            const DWORD am = desc.ddpfPixelFormat.dwRGBAlphaBitMask;
            DWORD shift = 0; while (am && !((am >> shift) & 1)) ++shift;
            const DWORD amax = am ? (am >> shift) : 0;
            for (DWORD y = 0; y < 8 && width && height; ++y) for (DWORD x = 0; x < 8; ++x) {
                const unsigned char* row = static_cast<const unsigned char*>(desc.lpSurface) + size_t((y * 2 + 1) * height / 16) * desc.lPitch;
                const DWORD px = (x * 2 + 1) * width / 16;
                DWORD v = 0;
                if (bits == 32) memcpy(&v, row + px * 4, 4); else if (bits == 16) memcpy(&v, row + px * 2, 2); else continue;
                const unsigned a = amax ? unsigned(((v & am) >> shift) * 255 / amax) : 255;
                aLo = (std::min)(aLo, a); aHi = (std::max)(aHi, a); aSum += a; ++n;
                rgbSum = rgbSum * 31 + (v & ~am); aMix = aMix * 31 + a;
            }
            texture->Unlock(nullptr);
        }
        texture->Release();
    }
    DWORD s[8] = {};
    device->GetTextureStageState(0, D3DTSS_ALPHAOP, &s[0]); device->GetTextureStageState(0, D3DTSS_ALPHAARG1, &s[1]);
    device->GetTextureStageState(0, D3DTSS_ALPHAARG2, &s[2]); device->GetTextureStageState(1, D3DTSS_COLOROP, &s[3]);
    device->GetTextureStageState(0, D3DTSS_COLORARG1, &s[4]); device->GetTextureStageState(0, D3DTSS_COLORARG2, &s[5]);
    device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &s[6]); device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &s[7]);
    fprintf(file, "{\"event\":\"hand-texture\",\"frame\":%ld,\"bits\":%lu,\"size\":[%lu,%lu],\"alpha\":[%u,%u,%u],\"rgb_sum\":\"%08x\",\"alpha_sum\":\"%08x\",\"alphaop\":[%lu,%lu,%lu],\"stage1_colorop\":%lu,\"colorarg\":[%lu,%lu],\"tfactor\":\"%08lx\",\"alpha_test\":%lu}\n",
        Frames, bits, width, height, aLo, aHi, n ? aSum / n : 0u, rgbSum, aMix, s[0], s[1], s[2], s[3], s[4], s[5], s[6], s[7]);
}
// Which of 64 consecutive bridge frames drew the low-detail Hand (141 vertices): a Hand the
// game blinks (drawn every other frame) is smeared by the denoiser into a stippled ghost.
static LONG windowStart = 0;
static unsigned long long seen = 0;
static void Seen(DWORD vertices) {
    if (!on || vertices != 141) return;
    const LONG f = Frames;
    if (f - windowStart >= 64) {
        if (windowStart && LogFile) {
            char bits[65];
            for (int i = 0; i < 64; ++i) bits[i] = (seen >> i) & 1 ? '1' : '0';
            bits[64] = 0;
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"hand-frames\",\"from\":%ld,\"drawn\":\"%s\"}\n", windowStart, bits);
            ReleaseSRWLockExclusive(&LogLock);
        }
        windowStart = f; seen = 0;
    }
    seen |= 1ull << (f - windowStart);
}
// [diagnostics] hand_states=1 (25 Nov 2026): at every Hand draw (route 3, before the bridge changes anything) the
// device state as the game set it: every D3D7 render state, stages 0-1, the bound textures, the viewport and the
// three transforms; written only where it differs from the previous Hand draw (event hand-state), so a state
// that comes and goes with the tutorial's hint or the moving cursor shows as a pair of lines.
static bool states = false;
static DWORD lastRS[256], lastTSS[2][32], lastTex[2];
static float lastM[3][16];
static D3DVIEWPORT7 lastVP;
static bool haveLast = false;
static volatile LONG stateLines = 0;
static void States(IDirect3DDevice7* device, DWORD vertices, LONG camera) {
    if (!states || !LogFile || stateLines > 6000) return;
    DWORD rs[256] = {}, tss[2][32] = {}, tex[2] = {};
    for (DWORD r = 1; r < 256; ++r) if (FAILED(device->GetRenderState(D3DRENDERSTATETYPE(r), &rs[r]))) rs[r] = 0xDEADDEAD;
    for (DWORD st = 0; st < 2; ++st) for (DWORD t = 1; t < 32; ++t) if (FAILED(device->GetTextureStageState(st, D3DTEXTURESTAGESTATETYPE(t), &tss[st][t]))) tss[st][t] = 0xDEADDEAD;
    for (DWORD st = 0; st < 2; ++st) { IDirectDrawSurface7* s = nullptr; if (SUCCEEDED(device->GetTexture(st, &s)) && s) { tex[st] = DWORD(uintptr_t(s)); s->Release(); } }
    float m[3][16] = {};
    device->GetTransform(D3DTRANSFORMSTATE_WORLD, reinterpret_cast<D3DMATRIX*>(m[0]));
    device->GetTransform(D3DTRANSFORMSTATE_VIEW, reinterpret_cast<D3DMATRIX*>(m[1]));
    device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, reinterpret_cast<D3DMATRIX*>(m[2]));
    D3DVIEWPORT7 vp = {}; device->GetViewport(&vp);
    std::string diff;
    char one[160];
    for (DWORD r = 1; r < 256; ++r) if (!haveLast || rs[r] != lastRS[r]) { snprintf(one, sizeof(one), "%s\"rs%lu\":\"%lx\"", diff.empty() ? "" : ",", r, rs[r]); diff += one; }
    for (DWORD st = 0; st < 2; ++st) for (DWORD t = 1; t < 32; ++t) if (!haveLast || tss[st][t] != lastTSS[st][t]) { snprintf(one, sizeof(one), "%s\"ts%lu_%lu\":\"%lx\"", diff.empty() ? "" : ",", st, t, tss[st][t]); diff += one; }
    for (DWORD st = 0; st < 2; ++st) if (!haveLast || tex[st] != lastTex[st]) { snprintf(one, sizeof(one), "%s\"tex%lu\":\"%08lx\"", diff.empty() ? "" : ",", st, tex[st]); diff += one; }
    static const char* names[3] = {"world", "view", "proj"};
    for (int k = 0; k < 3; ++k) {
        bool changed = !haveLast;
        for (int i = 0; i < 16 && !changed; ++i) changed = std::abs(m[k][i] - lastM[k][i]) > 1e-4f * (1.f + std::abs(m[k][i]));
        if (changed) { snprintf(one, sizeof(one), "%s\"%s\":[%.4g,%.4g,%.4g,%.4g,%.4g,%.4g,%.4g,%.4g,%.4g,%.4g,%.4g,%.4g]", diff.empty() ? "" : ",", names[k],
            m[k][0], m[k][1], m[k][2], m[k][5], m[k][6], m[k][10], m[k][11], m[k][12], m[k][13], m[k][14], m[k][15], m[k][3]); diff += one; }
    }
    if (!haveLast || memcmp(&vp, &lastVP, sizeof(vp)) != 0) { snprintf(one, sizeof(one), "%s\"viewport\":[%lu,%lu,%lu,%lu,%.3f,%.3f]", diff.empty() ? "" : ",", vp.dwX, vp.dwY, vp.dwWidth, vp.dwHeight, vp.dvMinZ, vp.dvMaxZ); diff += one; }
    memcpy(lastRS, rs, sizeof(rs)); memcpy(lastTSS, tss, sizeof(tss)); memcpy(lastTex, tex, sizeof(tex)); memcpy(lastM, m, sizeof(m)); lastVP = vp;
    const bool first = !haveLast;
    haveLast = true;
    if (diff.empty()) return;
    InterlockedIncrement(&stateLines);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"hand-state\",\"frame\":%ld,\"camera\":%ld,\"vertices\":%lu,\"full\":%d,%s}\n", Frames, camera, vertices, first ? 1 : 0, diff.c_str());
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
} // namespace hand_probe
