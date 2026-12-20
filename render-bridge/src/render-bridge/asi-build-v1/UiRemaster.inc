// 3-Tier 4K UI Remaster for Black & White (2001) RTX Remix (included from RenderBridge.cpp).
//
// INI keys under [ui] (all default to classic 2001 behaviour when omitted):
//   label_fix=0|1           (default 0) Route 5-draw hover-label bundles into ui_defer with ZFUNC=ALWAYS
//   label_alpha=0..255      (default 0) Override hover-label backing/stem/tip alpha + charcoal RGB (e.g. 185)
//   tooltip_scale=F         (default 1.0) Anchor-preserving scale for hover-label groups (e.g. 1.75)
//   label_match=0|1         (default 0) Also recognise labels whose text is tinted and whose arrow stem is long:
//                           the villager info labels (name / task / A: L: F:) draw their text in 0xFFFFD6D6 or
//                           0xFFFFA2A2, not white, and the game lifts stacked labels apart on stems up to several
//                           hundred pixels long. With 0 those bundles stopped at the stem or the text, so the pill
//                           was scaled and the text stayed small, faint and unscaled under it (10 Dec 2026).
//                           A text row may also come from the font's second 256x256 page.
//   label_log=N             (default 0) Diagnostic: log the first N candidate draws of the two label callers
// [diagnostics] show_all_labels=1 (default 0; captures only): set the game's own "info over every villager" flag
//   subtitle_scale=F        (default 1.0) Anchor-preserving scale for subtitle glyph blocks (e.g. 1.5)
//   hud_scale=F             (default 1.0) Corner-anchored scale for non-interactive corner HUD hints (e.g. 1.35)
//   world_text_no_history=0|1 (default 0) Extend no-history anti-ghosting mark (0xFFFEFDF0) to outdoor world text
//   hires_fonts=0|1         (default 0) 8x (2048x2048) SDF runtime upscaler for 256x256 16-bit font atlases
//   hires_cache_frames=N    (default 0, disabled) Retire idle font and chrome sheets after N frames.
//   text_snapshot=0|1       (default 0) held text draws keep the font page rows they were drawn with (see text_snap)
//   toolbar_autohide=0|1    (default 0) Smooth cursor-proximity auto-hide for bottom F2 toolbar
//   toolbar_hover_zone=F    (default 0.16) Bottom viewport fraction that wakes the F2 toolbar
//   toolbar_min_alpha=F     (default 0.0) Minimum toolbar opacity when cursor is outside hover zone
//   hud_preview_corner=0|1  (default 0, 19 Dec 2026, ring job) a 3D HUD preview ([ui] hud_3d_preview_fix) whose box is docked
//                           at a screen corner (the corner-HUD test below: at most a quarter of the picture each way, within
//                           6 % of a side and 8 % of the top or bottom) belongs to that corner's HUD symbol, not the F2
//                           toolbar: it is scaled with the corner HUD (hud_scale) and never auto-hidden. The spinning leash
//                           ring (leash picture, 34 v / 96 i) sits over the bottom-right corner spiral and its centre lies in
//                           the toolbar band, so toolbar_autohide hid it whenever the cursor was away. 0 = old.
//   hud_preview_corner_alt=V@A-B,...  (diagnostic) hud_preview_corner = V in camera frames A..B (A/B in one launch)
//   hud_preview_light=0|1   (default 0, 19 Dec 2026, hud job) how a projected 3D HUD preview ([ui] hud_3d_preview_fix) is lit
//                           when the hook bakes it to screen space. 0 = the scene's lights and ambient at draw time (old;
//                           suspected: on a land at night the leash ring went near black where 2001 keeps it bright). 1 = a
//                           fixed interface light: emissive + ambient material colour x white + diffuse x (0.45 + 0.55 n.l)
//                           (the game lights the leash ring with ambient only: material ambient 1, diffuse 0, light ambient
//                           1), the same at every hour.
//   hud_preview_light_alt=V@A-B,...   (diagnostic) hud_preview_light = V in camera frames A..B
//   hud_button_ui=0|1       (default 0, 19 Dec 2026, hud job) the 2D sprite a HUD button draws next to its 3D preview (the
//                           game's HUD button routine 0x0068B480 draws it through the billboard routine with ZFUNC ALWAYS,
//                           e.g. the bottom-right spiral under the leash ring) is a screen overlay, held and drawn with the
//                           interface (corner HUD / toolbar rules apply). 0 = old: it was turned into a tiny world quad 10
//                           units in front of the camera, path traced: lit by the scene (dark at night) and hidden whenever
//                           ground or a building stood within those 10 units (low cameras).
//   hud_button_ui_alt=V@A-B,...       (diagnostic) hud_button_ui = V in camera frames A..B
//   hud_preview_ortho=0|1   (default 0, 19 Dec 2026, hud job) a held 3D HUD preview is replayed like the hook's other interface
//                           draws: screen position as XYZ under an orthographic projection (identity world and view), not as
//                           pre-transformed XYZRHW. 0 = old.
//   hud_preview_ortho_alt=V@A-B,...   (diagnostic) hud_preview_ortho = V in camera frames A..B
//   hud_preview_log=0|1     (diagnostic, default 0) every projected HUD preview and HUD button sprite: lighting inputs,
//                           output colour range, box and its interface class (corner / toolbar / hidden) at replay
//   letterbox_scale=F       (default 1.0) Height scale for full-width black cutscene letterbox bars (e.g. 0.65)
//   subtitle_margin=F       (default 0.0) Horizontal safe-zone margin fraction for subtitles (e.g. 0.15)
//   subtitle_stack=1        (default 0, 12 Dec 2026) Subtitles that stand on the game's dark subtitle band are laid out as
//                           a stack: (a) every glyph batch whose vertical centre lies on the band belongs to the bottom
//                           subtitles (the line scrolling in starts ~20 px above the old 0.74 x height cut and was drawn
//                           unscaled, over the line below it); (b) lines are scaled about their own centre (a line on one
//                           side of the screen about its outer edge), so a "Continue" prompt in the band no longer drags
//                           the centre of the whole stack sideways; (c) the band's top is raised (about its bottom) just
//                           enough to hold the scaled stack, so a four-line stack stays inside it as in 2001 and a band
//                           whose lines fit keeps its 2001 size.

namespace ui_remaster {

enum class LabelPart : unsigned char {
    None = 0,
    Backing = 1,
    Stem = 2,
    Tip = 3,
    Glyph = 4,
};

struct LabelMatch {
    unsigned int groupId = 0;
    LabelPart part = LabelPart::None;
};

static bool labelFix = false;
static int labelAlpha = 0;
static float tooltipScale = 1.0f;
static bool labelMatch = false;
static LONG labelLog = 0;
static volatile LONG labelLogged = 0;
static bool showAllLabels = false;
static float subtitleScale = 1.0f;
static float hudScale = 1.0f;
static bool worldTextNoHistory = false;
static bool hiresFonts = false;
static bool textSnapshot = false;   // [ui] text_snapshot (see text_snap below)
static bool hiresChrome = false;
static DWORD hiresCacheFrames = 0;
static bool toolbarAutohide = false;
static bool hudPreviewCorner = false;   // [ui] hud_preview_corner
static volatile LONG hudPreviewCornerDraws = 0;
static LONG hpcAltFrom[16] = {}, hpcAltTo[16] = {}; static int hpcAltValue[16] = {}; static int hpcAltCount = 0;
static bool HudPreviewCornerNow() {
    if (hpcAltCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < hpcAltCount; ++k) if (camera >= hpcAltFrom[k] && camera <= hpcAltTo[k]) return hpcAltValue[k] != 0;
    }
    return hudPreviewCorner;
}
struct AltWindows { LONG from[16] = {}, to[16] = {}; int value[16] = {}; int count = 0; };
static void ParseAlt(AltWindows& w, const wchar_t* key, const wchar_t* configuration) {   // V@A-B,...
    wchar_t t[512] = {}; GetPrivateProfileStringW(L"ui", key, L"", t, 512, configuration);
    w.count = 0;
    for (wchar_t* q = t; *q && w.count < 16;) {
        wchar_t* e = nullptr; const long v = wcstol(q, &e, 10); if (e == q || *e != L'@') break;
        q = e + 1; const long a = wcstol(q, &e, 10); if (e == q || *e != L'-') break;
        const long b = wcstol(e + 1, &e, 10);
        w.value[w.count] = int(v); w.from[w.count] = a; w.to[w.count] = b; ++w.count;
        while (*e == L',' || *e == L' ') ++e;
        q = e;
    }
}
static int AltNow(const AltWindows& w, int fallback) {
    if (w.count) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < w.count; ++k) if (camera >= w.from[k] && camera <= w.to[k]) return w.value[k];
    }
    return fallback;
}
static int hudPreviewLight = 0;     // [ui] hud_preview_light
static AltWindows hudPreviewLightAlt;
static bool hudButtonUi = false;    // [ui] hud_button_ui
static AltWindows hudButtonUiAlt;
static bool hudPreviewLog = false;  // [ui] hud_preview_log (diagnostic)
static bool hudPreviewOrtho = false;   // [ui] hud_preview_ortho
static AltWindows hudPreviewOrthoAlt;
static bool HudPreviewOrthoNow() { return AltNow(hudPreviewOrthoAlt, hudPreviewOrtho ? 1 : 0) != 0; }
static volatile LONG hudButtonDraws = 0;
static int HudPreviewLightNow() { return AltNow(hudPreviewLightAlt, hudPreviewLight); }
static bool HudButtonUiNow() { return AltNow(hudButtonUiAlt, hudButtonUi ? 1 : 0) != 0; }
// The 2D sprite of a HUD button: drawn by the billboard routine called from the game's HUD button routine
// 0x0068B480 (return address 0x0068B601 on the stack), with ZFUNC ALWAYS and no depth write.
static bool IsHudButtonSprite(IDirect3DDevice7* device, DWORD fvf, const void* returnSlot, const void* caller) {
    if ((fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW || !returnSlot || !HudButtonUiNow()) return false;
    if (caller != reinterpret_cast<const void*>(0x0082F919u)) return false;   // the billboard routine's screen-space draw
    DWORD zfunc = 0, zwrite = 1;
    if (FAILED(device->GetRenderState(D3DRENDERSTATE_ZFUNC, &zfunc)) || zfunc != D3DCMP_ALWAYS) return false;
    if (FAILED(device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zwrite)) || zwrite) return false;
    const DWORD* slot = static_cast<const DWORD*>(returnSlot);
    for (int i = 1; i < 1024; ++i) {   // the draw may be a few hook frames below the game's (IndexedAtCaller)
        DWORD v = 0;
        __try { v = slot[i]; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        if (v == 0x0068B601u) return true;
    }
    return false;
}
static float toolbarHoverZone = 0.16f;
static float toolbarMinAlpha = 0.0f;
static float letterboxScale = 1.0f;
static float subtitleMargin = 0.0f;
static bool subtitleStack = false;   // [ui] subtitle_stack

static volatile LONG matchedBundles = 0;
static volatile LONG matchedDraws = 0;
static volatile LONG scaledLabels = 0;
static volatile LONG scaledSubtitles = 0;
static volatile LONG scaledHud = 0;
static volatile LONG upscaledFonts = 0;
static volatile LONG hiddenToolbarDraws = 0;
static volatile LONG scaledLetterbox = 0;

static float ReadIniFloat(const wchar_t* section, const wchar_t* key, float fallback, const wchar_t* path) {
    wchar_t buf[64] = {};
    GetPrivateProfileStringW(section, key, L"", buf, 64, path);
    if (!buf[0]) return fallback;
    wchar_t* end = nullptr;
    const float v = wcstof(buf, &end);
    return (end != buf && std::isfinite(v)) ? v : fallback;
}

static void Configure(const wchar_t* configuration) {
    labelFix = GetPrivateProfileIntW(L"ui", L"label_fix", 0, configuration) != 0;
    labelAlpha = static_cast<int>(GetPrivateProfileIntW(L"ui", L"label_alpha", 0, configuration));
    if (labelAlpha < 0) labelAlpha = 0;
    if (labelAlpha > 255) labelAlpha = 255;
    tooltipScale = ReadIniFloat(L"ui", L"tooltip_scale", 1.0f, configuration);
    if (tooltipScale < 0.5f) tooltipScale = 0.5f;
    if (tooltipScale > 4.0f) tooltipScale = 4.0f;
    labelMatch = GetPrivateProfileIntW(L"ui", L"label_match", 0, configuration) != 0;
    labelLog = static_cast<LONG>(GetPrivateProfileIntW(L"ui", L"label_log", 0, configuration));
    if (labelLog < 0) labelLog = 0;
    showAllLabels = GetPrivateProfileIntW(L"diagnostics", L"show_all_labels", 0, configuration) != 0;
    subtitleScale = ReadIniFloat(L"ui", L"subtitle_scale", 1.0f, configuration);
    if (subtitleScale < 0.5f) subtitleScale = 0.5f;
    if (subtitleScale > 4.0f) subtitleScale = 4.0f;
    hudScale = ReadIniFloat(L"ui", L"hud_scale", 1.0f, configuration);
    if (hudScale < 0.5f) hudScale = 0.5f;
    if (hudScale > 3.0f) hudScale = 3.0f;
    worldTextNoHistory = GetPrivateProfileIntW(L"ui", L"world_text_no_history", 0, configuration) != 0;
    hiresFonts = GetPrivateProfileIntW(L"ui", L"hires_fonts", 0, configuration) != 0;
    textSnapshot = GetPrivateProfileIntW(L"ui", L"text_snapshot", 0, configuration) != 0;
    hiresChrome = GetPrivateProfileIntW(L"ui", L"hires_chrome", 0, configuration) != 0;
    hiresCacheFrames = GetPrivateProfileIntW(L"ui", L"hires_cache_frames", 0, configuration);
    toolbarAutohide = GetPrivateProfileIntW(L"ui", L"toolbar_autohide", 0, configuration) != 0;
    hudPreviewCorner = GetPrivateProfileIntW(L"ui", L"hud_preview_corner", 0, configuration) != 0;
    {   // hud_preview_corner_alt=V@A-B,...
        wchar_t t[512] = {}; GetPrivateProfileStringW(L"ui", L"hud_preview_corner_alt", L"", t, 512, configuration);
        hpcAltCount = 0;
        for (wchar_t* q = t; *q && hpcAltCount < 16;) {
            wchar_t* e = nullptr; const long v = wcstol(q, &e, 10); if (e == q || *e != L'@') break;
            q = e + 1; const long a = wcstol(q, &e, 10); if (e == q || *e != L'-') break;
            const long b = wcstol(e + 1, &e, 10);
            hpcAltValue[hpcAltCount] = int(v); hpcAltFrom[hpcAltCount] = a; hpcAltTo[hpcAltCount] = b; ++hpcAltCount;
            while (*e == L',' || *e == L' ') ++e;
            q = e;
        }
    }
    hudPreviewLight = static_cast<int>(GetPrivateProfileIntW(L"ui", L"hud_preview_light", 0, configuration));
    ParseAlt(hudPreviewLightAlt, L"hud_preview_light_alt", configuration);
    hudButtonUi = GetPrivateProfileIntW(L"ui", L"hud_button_ui", 0, configuration) != 0;
    ParseAlt(hudButtonUiAlt, L"hud_button_ui_alt", configuration);
    hudPreviewLog = GetPrivateProfileIntW(L"ui", L"hud_preview_log", 0, configuration) != 0;
    hudPreviewOrtho = GetPrivateProfileIntW(L"ui", L"hud_preview_ortho", 0, configuration) != 0;
    ParseAlt(hudPreviewOrthoAlt, L"hud_preview_ortho_alt", configuration);
    toolbarHoverZone = ReadIniFloat(L"ui", L"toolbar_hover_zone", 0.16f, configuration);
    if (toolbarHoverZone < 0.02f) toolbarHoverZone = 0.02f;
    if (toolbarHoverZone > 0.50f) toolbarHoverZone = 0.50f;
    toolbarMinAlpha = ReadIniFloat(L"ui", L"toolbar_min_alpha", 0.0f, configuration);
    if (toolbarMinAlpha < 0.0f) toolbarMinAlpha = 0.0f;
    if (toolbarMinAlpha > 1.0f) toolbarMinAlpha = 1.0f;
    letterboxScale = ReadIniFloat(L"ui", L"letterbox_scale", 1.0f, configuration);
    if (letterboxScale < 0.0f) letterboxScale = 0.0f;
    if (letterboxScale > 1.5f) letterboxScale = 1.5f;
    subtitleMargin = ReadIniFloat(L"ui", L"subtitle_margin", 0.0f, configuration);
    if (subtitleMargin < 0.0f) subtitleMargin = 0.0f;
    if (subtitleMargin > 0.35f) subtitleMargin = 0.35f;
    subtitleStack = GetPrivateProfileIntW(L"ui", L"subtitle_stack", 0, configuration) != 0;
}

static bool LabelRecognizerEnabled() {
    return labelFix || labelAlpha > 0 || std::abs(tooltipScale - 1.0f) > 1e-3f;
}

static DWORD DiffuseOffset(DWORD fvf) {
    if (!(fvf & D3DFVF_DIFFUSE)) return 0;
    DWORD off = 0;
    switch (fvf & D3DFVF_POSITION_MASK) {
        case D3DFVF_XYZ: off = 12; break;
        case D3DFVF_XYZRHW: off = 16; break;
        case D3DFVF_XYZB1: off = 16; break;
        case D3DFVF_XYZB2: off = 20; break;
        case D3DFVF_XYZB3: off = 24; break;
        case D3DFVF_XYZB4: off = 28; break;
        case D3DFVF_XYZB5: off = 32; break;
        default: return 0;
    }
    if (fvf & D3DFVF_NORMAL) off += 12;
    if (fvf & D3DFVF_RESERVED1) off += 4;
    return off;
}

static int FindRenderStateIndex(D3DRENDERSTATETYPE rs) {
    for (int k = 0; k < ui_defer::kStateCount; ++k) {
        if (ui_defer::kStates[k] == rs) return k;
    }
    return -1;
}

static bool GetHeldRS(const ui_defer::State& st, D3DRENDERSTATETYPE rs, DWORD& out) {
    const int idx = FindRenderStateIndex(rs);
    if (idx < 0 || !st.rsOk[idx]) return false;
    out = st.rs[idx];
    return true;
}

static void SetHeldRS(ui_defer::State& st, D3DRENDERSTATETYPE rs, DWORD val) {
    const int idx = FindRenderStateIndex(rs);
    if (idx >= 0) {
        st.rs[idx] = val;
        st.rsOk[idx] = true;
    }
}

static void SetHeldTSS(ui_defer::State& st, DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD val) {
    const int idx = static_cast<int>(type) - 1;
    if (stage < 2 && idx >= 0 && idx < ui_defer::kStageStates) {
        st.ts[stage][idx] = val;
        st.tsOk[stage][idx] = true;
    }
}

static bool GetHeldTSS(const ui_defer::State& st, DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD& out) {
    const int idx = static_cast<int>(type) - 1;
    if (stage >= 2 || idx < 0 || idx >= ui_defer::kStageStates || !st.tsOk[stage][idx]) return false;
    out = st.ts[stage][idx];
    return true;
}

static bool ComputeBoundsXY(const ui_defer::Held& h, float& x0, float& y0, float& x1, float& y1) {
    const DWORD pos = h.fvf & D3DFVF_POSITION_MASK;
    if (pos != D3DFVF_XYZ && pos != D3DFVF_XYZRHW) return false;
    const DWORD stride = ui_defer::FvfSize(h.fvf);
    if (!stride || !h.count || h.v.size() < size_t(stride) * h.count) return false;
    x0 = y0 = 1e30f;
    x1 = y1 = -1e30f;
    bool any = false;
    if (!h.idx.empty()) {
        for (WORD ix : h.idx) {
            if (ix >= h.count) continue;
            const float* p = reinterpret_cast<const float*>(h.v.data() + size_t(ix) * stride);
            if (!std::isfinite(p[0]) || !std::isfinite(p[1])) continue;
            x0 = (std::min)(x0, p[0]); x1 = (std::max)(x1, p[0]);
            y0 = (std::min)(y0, p[1]); y1 = (std::max)(y1, p[1]);
            any = true;
        }
    } else {
        for (DWORD i = 0; i < h.count; ++i) {
            const float* p = reinterpret_cast<const float*>(h.v.data() + size_t(i) * stride);
            if (!std::isfinite(p[0]) || !std::isfinite(p[1])) continue;
            x0 = (std::min)(x0, p[0]); x1 = (std::max)(x1, p[0]);
            y0 = (std::min)(y0, p[1]); y1 = (std::max)(y1, p[1]);
            any = true;
        }
    }
    return any && x1 >= x0 && y1 >= y0;
}

static void TransformVerticesXY(ui_defer::Held& h, float ax, float ay, float sx, float sy, float dx, float dy) {
    const DWORD pos = h.fvf & D3DFVF_POSITION_MASK;
    if (pos != D3DFVF_XYZ && pos != D3DFVF_XYZRHW) return;
    const DWORD stride = ui_defer::FvfSize(h.fvf);
    if (!stride || !h.count || h.v.size() < size_t(stride) * h.count) return;
    for (DWORD i = 0; i < h.count; ++i) {
        float* p = reinterpret_cast<float*>(h.v.data() + size_t(i) * stride);
        if (!std::isfinite(p[0]) || !std::isfinite(p[1])) continue;
        p[0] = ax + (p[0] - ax) * sx + dx;
        p[1] = ay + (p[1] - ay) * sy + dy;
    }
}

// ---------------------------------------------------------------------------
// Tier 1A + 3B: Hover-Label 5-Draw Bundle Recognizer
// ---------------------------------------------------------------------------
namespace label_rec {

enum class Stage { Idle, Stem, Tip, Glyph };

static Stage stage = Stage::Idle;
static unsigned int nextGroupId = 1;
static unsigned int activeGroupId = 0;
static float panelX0 = 0.f, panelY0 = 0.f, panelX1 = 0.f, panelY1 = 0.f;
static float panelZ = 0.f, panelRhw = 0.f;
static float stemX0 = 0.f, stemX1 = 0.f, stemY1 = 0.f;
static IDirectDrawSurface7* atlasTex = nullptr;
static IDirectDrawSurface7* fontTex = nullptr;
static unsigned int glyphBatches = 0;

static void Reset() {
    stage = Stage::Idle;
    activeGroupId = 0;
    atlasTex = nullptr;
    fontTex = nullptr;
    glyphBatches = 0;
}

static bool Is256Tex(IDirectDrawSurface7* tex) {
    if (!tex) return false;
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    if (FAILED(tex->GetSurfaceDesc(&sd))) return false;
    return sd.dwWidth == 256 && sd.dwHeight == 256;
}

// Inspects a D3DFVF_XYZRHW indexed triangle-list draw and checks if it belongs to
// a hover-label 5-draw bundle (Backing -> Stem -> Tip -> 1..8 Glyph batches).
// Ignores SPECULARENABLE and TEXTUREPERSPECTIVE state bits, and checks (specular & 0x00FFFFFF) == 0.
static LabelMatch ClassifyImpl(IDirect3DDevice7* device, void* caller, D3DPRIMITIVETYPE type,
                               DWORD fvf, const void* vertices, DWORD count,
                               const WORD* indices, DWORD indexCount) {
    LabelMatch out = {};
    if (!LabelRecognizerEnabled()) return out;
    if (!device || !vertices || !indices || !count || !indexCount) { Reset(); return out; }
    if (type != D3DPT_TRIANGLELIST || fvf != 0x1C4u) { Reset(); return out; }

    const uintptr_t callerAddr = reinterpret_cast<uintptr_t>(caller);
    const bool isBackingCaller = (callerAddr == 0x0082F919u);
    const bool isChildCaller = (callerAddr == 0x0082A81Bu);
    if (!isBackingCaller && !isChildCaller) { Reset(); return out; }
    if (isBackingCaller) {
        if (count != 16 || indexCount != 54) { Reset(); return out; }
    } else if (stage == Stage::Idle || count < 4 || count > 512 || (count & 3u) != 0 || indexCount != (count / 4) * 6) {
        Reset();
        return out;
    }

    DWORD zEnable = 0, zWrite = 1, zFunc = 0, blend = 0, src = 0, dst = 0, alphaTest = 0, alphaRef = 0;
    if (FAILED(device->GetRenderState(D3DRENDERSTATE_ZENABLE, &zEnable)) ||
        FAILED(device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zWrite)) ||
        FAILED(device->GetRenderState(D3DRENDERSTATE_ZFUNC, &zFunc)) ||
        FAILED(device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) ||
        FAILED(device->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src)) ||
        FAILED(device->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst)) ||
        FAILED(device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &alphaTest)) ||
        FAILED(device->GetRenderState(D3DRENDERSTATE_ALPHAREF, &alphaRef))) {
        Reset();
        return out;
    }
    if (!zEnable || zWrite != 0 || zFunc != D3DCMP_LESSEQUAL || !blend ||
        src != D3DBLEND_SRCALPHA || dst != D3DBLEND_INVSRCALPHA) {
        Reset();
        return out;
    }

    IDirectDrawSurface7* tex0 = nullptr;
    if (FAILED(device->GetTexture(0, &tex0)) || !tex0) { Reset(); return out; }
    const bool texOk = Is256Tex(tex0);
    tex0->Release();
    if (!texOk) { Reset(); return out; }

    // Validate constant (z, rhw), finite bounds, uniform diffuse, and (specular & 0x00FFFFFF) == 0.
    const TLVertex* verts = static_cast<const TLVertex*>(vertices);
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    float u0 = 1e30f, v0 = 1e30f, u1 = -1e30f, v1 = -1e30f;
    const float refZ = verts[0].z;
    const float refRhw = verts[0].rhw;
    if (!std::isfinite(refZ) || !std::isfinite(refRhw) || refZ < 0.f || refZ >= 1.f ||
        refRhw <= 0.f || std::abs(refZ + refRhw - 1.f) > 0.005f) {
        Reset();
        return out;
    }
    const DWORD refDiffuse = verts[0].diffuse;
    for (DWORD i = 0; i < count; ++i) {
        const TLVertex& v = verts[i];
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) || !std::isfinite(v.rhw) ||
            !std::isfinite(v.u) || !std::isfinite(v.v)) {
            Reset();
            return out;
        }
        if (std::abs(v.z - refZ) > 1e-4f || std::abs(v.rhw - refRhw) > 1e-4f) { Reset(); return out; }
        if (v.diffuse != refDiffuse) { Reset(); return out; }
        if ((v.specular & 0x00FFFFFFu) != 0u) { Reset(); return out; }
        x0 = (std::min)(x0, v.x); x1 = (std::max)(x1, v.x);
        y0 = (std::min)(y0, v.y); y1 = (std::max)(y1, v.y);
        u0 = (std::min)(u0, v.u); u1 = (std::max)(u1, v.u);
        v0 = (std::min)(v0, v.v); v1 = (std::max)(v1, v.v);
    }
    if (x1 <= x0 || y1 <= y0) { Reset(); return out; }

    D3DVIEWPORT7 vp = {};
    if (FAILED(device->GetViewport(&vp)) || !vp.dwWidth || !vp.dwHeight) { Reset(); return out; }
    const float vpW = static_cast<float>(vp.dwWidth);
    const float vpH = static_cast<float>(vp.dwHeight);

    // Check Backing (can start a new group from Idle OR immediately after a previous label's Glyphs).
    if (isBackingCaller && count == 16 && indexCount == 54 && alphaTest == 0 && refDiffuse == 0x78000000u) {
        const float w = x1 - x0;
        const float h = y1 - y0;
        if (w >= 4.f && h >= 4.f && w <= vpW * 0.40f && h <= vpH * 0.20f &&
            u0 >= -1e-4f && u1 <= 0.251f && v0 >= -1e-4f && v1 <= 0.251f) {
            activeGroupId = nextGroupId++;
            if (activeGroupId == 0) activeGroupId = nextGroupId++;
            panelX0 = x0; panelY0 = y0; panelX1 = x1; panelY1 = y1;
            panelZ = refZ; panelRhw = refRhw;
            atlasTex = tex0;
            fontTex = nullptr;
            glyphBatches = 0;
            stage = Stage::Stem;
            InterlockedIncrement(&matchedBundles);
            InterlockedIncrement(&matchedDraws);
            out.groupId = activeGroupId;
            out.part = LabelPart::Backing;
            return out;
        }
        Reset();
        return out;
    }

    if (stage == Stage::Idle || !isChildCaller) {
        Reset();
        return out;
    }
    if (std::abs(refZ - panelZ) > 1e-4f || std::abs(refRhw - panelRhw) > 1e-4f) {
        Reset();
        return out;
    }

    const float pw = panelX1 - panelX0;
    const float ph = panelY1 - panelY0;

    // Stem: 4v/6i, 0x78000000, same atlas, below Backing.
    if (stage == Stage::Stem && count == 4 && indexCount == 6 && alphaTest == 0 &&
        refDiffuse == 0x78000000u && tex0 == atlasTex) {
        const float w = x1 - x0;
        const float h = y1 - y0;
        const float cx = 0.5f * (x0 + x1);
        const float maxStem = labelMatch ? vpH : ph * 2.5f;   // label_match: stacked labels sit on long stems
        // Edge-clamped sign bubbles shift Backing inward while Stem stays over the world sign.
        if (cx >= panelX0 - pw * 0.10f && cx <= panelX1 + pw * 0.10f && w <= pw * 0.25f &&
            h >= ph * 0.05f && h <= maxStem && std::abs(y0 - panelY1) <= ph * 0.15f) {
            stemX0 = x0; stemX1 = x1; stemY1 = y1;
            stage = Stage::Tip;
            InterlockedIncrement(&matchedDraws);
            out.groupId = activeGroupId;
            out.part = LabelPart::Stem;
            return out;
        }
    }

    // Tip: 4v/6i, 0x78000000, same atlas, below Stem.
    if (stage == Stage::Tip && count == 4 && indexCount == 6 && alphaTest == 0 &&
        refDiffuse == 0x78000000u && tex0 == atlasTex) {
        const float w = x1 - x0;
        const float h = y1 - y0;
        const float cx = 0.5f * (x0 + x1);
        const float stemCx = 0.5f * (stemX0 + stemX1);
        const float tipTol = (std::max)(pw * 0.15f, (stemX1 - stemX0) * 0.75f);
        if (std::abs(cx - stemCx) <= tipTol && w <= pw * 0.35f &&
            w >= (stemX1 - stemX0) * 0.95f && h >= ph * 0.05f && h <= ph * 2.5f &&
            std::abs(y0 - stemY1) <= ph * 0.15f) {
            stage = Stage::Glyph;
            InterlockedIncrement(&matchedDraws);
            out.groupId = activeGroupId;
            out.part = LabelPart::Tip;
            return out;
        }
    }

    // Glyphs: 1..8 batches, 4*K verts / 6*K indices, 0xFFFFFFFF, ALPHATEST=1, ALPHAREF~5, inside Backing.
    if ((stage == Stage::Glyph || stage == Stage::Stem || stage == Stage::Tip) &&
        glyphBatches < 8 && count >= 4 && count <= 512 && (count % 4) == 0 &&
        indexCount == (count / 4) * 6 && alphaTest == 1 && alphaRef >= 1 && alphaRef <= 16 &&
        (refDiffuse == 0xFFFFFFFFu || (labelMatch && (refDiffuse >> 24) == 0xFFu)) &&
        (!fontTex || fontTex == tex0 || labelMatch)) {   // label_match: a row may use the font's second page
        const float tol = (std::min)(pw, ph) * 0.05f + 2.0f;
        if (x0 >= panelX0 - tol && x1 <= panelX1 + tol && y0 >= panelY0 - tol && y1 <= panelY1 + tol) {
            fontTex = tex0;
            ++glyphBatches;
            stage = Stage::Glyph;
            InterlockedIncrement(&matchedDraws);
            out.groupId = activeGroupId;
            out.part = LabelPart::Glyph;
            return out;
        }
    }

    Reset();
    return out;
}

// ClassifyImpl plus the [ui] label_log=N diagnostic record of the two label callers' candidate draws.
static LabelMatch Classify(IDirect3DDevice7* device, void* caller, D3DPRIMITIVETYPE type,
                           DWORD fvf, const void* vertices, DWORD count,
                           const WORD* indices, DWORD indexCount) {
    const LabelMatch m = ClassifyImpl(device, caller, type, fvf, vertices, count, indices, indexCount);
    const uintptr_t c = reinterpret_cast<uintptr_t>(caller);
    if (labelLog > 0 && LogFile && (c == 0x0082F919u || c == 0x0082A81Bu) && labelLogged < labelLog &&
        vertices && count && fvf == 0x1C4u && InterlockedIncrement(&labelLogged) <= labelLog) {
        const TLVertex* v = static_cast<const TLVertex*>(vertices);
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        bool uniform = true;
        for (DWORD i = 0; i < count; ++i) {
            x0 = (std::min)(x0, v[i].x); x1 = (std::max)(x1, v[i].x);
            y0 = (std::min)(y0, v[i].y); y1 = (std::max)(y1, v[i].y);
            if (v[i].diffuse != v[0].diffuse) uniform = false;
        }
        DWORD alphaTest = 0;
        if (device) device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &alphaTest);
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"ui-label-candidate\",\"frame\":%ld,\"caller\":\"%08lx\",\"v\":%lu,\"i\":%lu,"
            "\"diffuse\":\"%08lx\",\"uniform\":%d,\"atest\":%lu,\"z\":%.6f,\"box\":[%.1f,%.1f,%.1f,%.1f],"
            "\"group\":%u,\"part\":%d}\n",
            Frames, static_cast<unsigned long>(c), count, indexCount, static_cast<unsigned long>(v[0].diffuse),
            uniform ? 1 : 0, alphaTest, v[0].z, x0, y0, x1, y1, m.groupId, static_cast<int>(m.part));
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
    return m;
}

} // namespace label_rec

// Called right after a matched hover-label draw is added to ui_defer::held.
static void FinalizeHeldLabel(ui_defer::Held& h, const LabelMatch& m) {
    h.labelGroupId = m.groupId;
    h.labelPart = static_cast<unsigned char>(m.part);
    // Replay unlit on top at native 4K in EndScene without 3D depth-culling against terrain/villagers.
    SetHeldRS(h.state, D3DRENDERSTATE_ZFUNC, D3DCMP_ALWAYS);
    SetHeldRS(h.state, D3DRENDERSTATE_ZWRITEENABLE, FALSE);

    // Tier 3B: Translucent charcoal pill backing override.
    if (labelAlpha > 0 && (m.part == LabelPart::Backing || m.part == LabelPart::Stem || m.part == LabelPart::Tip)) {
        const DWORD charcoal = (static_cast<DWORD>(labelAlpha) << 24) | 0x000E1014u;
        const DWORD off = DiffuseOffset(h.fvf);
        const DWORD stride = ui_defer::FvfSize(h.fvf);
        if (off && stride && h.v.size() >= size_t(stride) * h.count) {
            for (DWORD i = 0; i < h.count; ++i) {
                memcpy(h.v.data() + size_t(i) * stride + off, &charcoal, 4);
            }
        }
        // black_factor::Scope may have routed COLORARG to D3DTA_TFACTOR (or with COMPLEMENT)
        // for 0x78000000; restore D3DTA_DIFFUSE and update TEXTUREFACTOR so charcoal RGB + alpha apply cleanly.
        DWORD a1 = 0, a2 = 0;
        if (GetHeldTSS(h.state, 0, D3DTSS_COLORARG1, a1) && (a1 & D3DTA_SELECTMASK) == D3DTA_TFACTOR)
            SetHeldTSS(h.state, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        if (GetHeldTSS(h.state, 0, D3DTSS_COLORARG2, a2) && (a2 & D3DTA_SELECTMASK) == D3DTA_TFACTOR)
            SetHeldTSS(h.state, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        SetHeldRS(h.state, D3DRENDERSTATE_TEXTUREFACTOR, charcoal);
    }
}

// ---------------------------------------------------------------------------
// Tier 2A-dynamic: High-DPI 8x Runtime Font Atlas Upscaler (256x256 -> 2048x2048 SDF)
// ---------------------------------------------------------------------------
namespace chrome_upscale {
static void OnSurfaceModified(IDirectDrawSurface7* s);
static void OnSurfaceDestroyed(IDirectDrawSurface7* s);
static void ResetAll();
} // namespace chrome_upscale

namespace font_upscale {

static constexpr int SrcSize = 256;
static constexpr int Scale = 8;
static constexpr int DstSize = SrcSize * Scale; // 2048
static constexpr size_t MaxCachedPages = 64;

struct Entry {
    IDirectDrawSurface7* source = nullptr;
    IDirectDrawSurface7* hires = nullptr;
    std::uint64_t hash = 0;
    volatile LONG dirty = 0;
    LONG checkedFrame = -1;   // frame whose content hash was last compared (10 Dec 2026)
    bool failed = false;
};

static Entry entries[MaxCachedPages];
static volatile LONG resynthLogged = 0;
static volatile LONG entryCount = 0;
static LONG evictCursor = 0;
static thread_local bool selfLocking = false;

using ReleaseFn = ULONG (STDMETHODCALLTYPE*)(IDirectDrawSurface7*);
using BltFn = HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*, LPRECT, IDirectDrawSurface7*, LPRECT, DWORD, LPDDBLTFX);
using BltFastFn = HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*, DWORD, DWORD, IDirectDrawSurface7*, LPRECT, DWORD);
using ReleaseDCFn = HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*, HDC);
using UnlockFn = HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*, LPRECT);

struct SurfaceVtableHook {
    void** vtable = nullptr;
    ReleaseFn realRelease = nullptr;
    BltFn realBlt = nullptr;
    BltFastFn realBltFast = nullptr;
    ReleaseDCFn realReleaseDC = nullptr;
    UnlockFn realUnlock = nullptr;
};
static SurfaceVtableHook vtableHooks[8] = {};
static volatile LONG vtableHookCount = 0;

static void ReleaseHiResQuietly(IDirectDrawSurface7*& hr) {
    if (!hr) return;
    IDirectDrawSurface7* toRelease = hr;
    hr = nullptr;
    const bool prev = selfLocking;
    selfLocking = true;
    toRelease->Release();
    selfLocking = prev;
}

static void OnSurfaceDestroyed(IDirectDrawSurface7* s) {
    if (!s) return;
    const LONG count = entryCount;
    for (LONG i = 0; i < count; ++i) {
        if (entries[i].source == s) {
            entries[i].source = nullptr;
            entries[i].hash = 0;
            InterlockedExchange(&entries[i].dirty, 0);
            entries[i].failed = false;
            ReleaseHiResQuietly(entries[i].hires);
        }
    }
}

static void ResetAll() {
    const LONG count = entryCount;
    for (LONG i = 0; i < count; ++i) {
        entries[i].source = nullptr;
        entries[i].hash = 0;
        InterlockedExchange(&entries[i].dirty, 0);
        entries[i].failed = false;
        ReleaseHiResQuietly(entries[i].hires);
    }
    InterlockedExchange(&entryCount, 0);
    evictCursor = 0;
}

static void MarkDirty(IDirectDrawSurface7* s) {
    if (selfLocking || !s) return;
    const LONG count = entryCount;
    for (LONG i = 0; i < count; ++i) {
        if (entries[i].source == s) {
            InterlockedExchange(&entries[i].dirty, 1);
            break;
        }
    }
    chrome_upscale::OnSurfaceModified(s);
}

static SurfaceVtableHook* FindVtableHook(IDirectDrawSurface7* s) {
    void** vt = *reinterpret_cast<void***>(s);
    const LONG count = vtableHookCount;
    for (LONG i = 0; i < count; ++i) {
        if (vtableHooks[i].vtable == vt) return &vtableHooks[i];
    }
    return count > 0 ? &vtableHooks[0] : nullptr;
}

static ULONG STDMETHODCALLTYPE FontReleaseHook(IDirectDrawSurface7* s) {
    SurfaceVtableHook* hk = FindVtableHook(s);
    const ULONG refs = hk && hk->realRelease ? hk->realRelease(s) : 0;
    if (refs == 0 && !selfLocking) {
        OnSurfaceDestroyed(s);
        chrome_upscale::OnSurfaceDestroyed(s);
    }
    return refs;
}

static HRESULT STDMETHODCALLTYPE FontBltHook(IDirectDrawSurface7* s, LPRECT a, IDirectDrawSurface7* o, LPRECT b, DWORD f, LPDDBLTFX x) {
    SurfaceVtableHook* hk = FindVtableHook(s);
    const HRESULT hr = hk && hk->realBlt ? hk->realBlt(s, a, o, b, f, x) : E_FAIL;
    MarkDirty(s);
    return hr;
}

static HRESULT STDMETHODCALLTYPE FontBltFastHook(IDirectDrawSurface7* s, DWORD x, DWORD y, IDirectDrawSurface7* o, LPRECT r, DWORD f) {
    SurfaceVtableHook* hk = FindVtableHook(s);
    const HRESULT hr = hk && hk->realBltFast ? hk->realBltFast(s, x, y, o, r, f) : E_FAIL;
    MarkDirty(s);
    return hr;
}

static HRESULT STDMETHODCALLTYPE FontReleaseDCHook(IDirectDrawSurface7* s, HDC dc) {
    SurfaceVtableHook* hk = FindVtableHook(s);
    const HRESULT hr = hk && hk->realReleaseDC ? hk->realReleaseDC(s, dc) : E_FAIL;
    MarkDirty(s);
    return hr;
}

static HRESULT STDMETHODCALLTYPE FontUnlockHook(IDirectDrawSurface7* s, LPRECT r) {
    SurfaceVtableHook* hk = FindVtableHook(s);
    const HRESULT hr = hk && hk->realUnlock ? hk->realUnlock(s, r) : E_FAIL;
    MarkDirty(s);
    return hr;
}

static void EnsureSurfaceHooked(IDirectDrawSurface7* s) {
    if (!s) return;
    void** vt = *reinterpret_cast<void***>(s);
    if (!vt) return;
    const LONG count = vtableHookCount;
    for (LONG i = 0; i < count; ++i) {
        if (vtableHooks[i].vtable == vt) return;
    }
    if (count >= 8) return;
    DWORD old = 0;
    if (!VirtualProtect(vt + 2, 31 * sizeof(void*), PAGE_READWRITE, &old)) return;
    SurfaceVtableHook& hk = vtableHooks[count];
    hk.vtable = vt;
    hk.realRelease = reinterpret_cast<ReleaseFn>(vt[2]);
    hk.realBlt = reinterpret_cast<BltFn>(vt[5]);
    hk.realBltFast = reinterpret_cast<BltFastFn>(vt[7]);
    hk.realReleaseDC = reinterpret_cast<ReleaseDCFn>(vt[26]);
    hk.realUnlock = reinterpret_cast<UnlockFn>(vt[32]);
    InterlockedIncrement(&vtableHookCount);
    if (vt[2] != reinterpret_cast<void*>(&FontReleaseHook)) vt[2] = reinterpret_cast<void*>(&FontReleaseHook);
    if (vt[5] != reinterpret_cast<void*>(&FontBltHook)) vt[5] = reinterpret_cast<void*>(&FontBltHook);
    if (vt[7] != reinterpret_cast<void*>(&FontBltFastHook)) vt[7] = reinterpret_cast<void*>(&FontBltFastHook);
    if (vt[26] != reinterpret_cast<void*>(&FontReleaseDCHook)) vt[26] = reinterpret_cast<void*>(&FontReleaseDCHook);
    if (vt[32] != reinterpret_cast<void*>(&FontUnlockHook)) vt[32] = reinterpret_cast<void*>(&FontUnlockHook);
    DWORD ignored = 0;
    VirtualProtect(vt + 2, 31 * sizeof(void*), old, &ignored);
}

static void MaskShift(DWORD mask, int& shift, int& bits) {
    shift = 0; bits = 0;
    if (!mask) return;
    while ((mask & 1u) == 0u) { mask >>= 1; ++shift; }
    while ((mask & 1u) != 0u) { mask >>= 1; ++bits; }
}

// Felzenszwalb-Huttenlocher O(n) exact 1D squared Euclidean Distance Transform.
static void Edt1D(const float* f, float* d, int n, int* v, float* z) {
    int k = 0;
    v[0] = 0;
    z[0] = -1e20f;
    z[1] = 1e20f;
    for (int q = 1; q < n; ++q) {
        float s = ((f[q] + float(q * q)) - (f[v[k]] + float(v[k] * v[k]))) / float(2 * q - 2 * v[k]);
        while (k > 0 && s <= z[k]) {
            --k;
            s = ((f[q] + float(q * q)) - (f[v[k]] + float(v[k] * v[k]))) / float(2 * q - 2 * v[k]);
        }
        ++k;
        v[k] = q;
        z[k] = s;
        z[k + 1] = 1e20f;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[k + 1] < float(q)) ++k;
        const float dq = float(q - v[k]);
        d[q] = dq * dq + f[v[k]];
    }
}

static void Edt2D(const float* src, float* dst, int w, int h) {
    static std::vector<float> tmp;
    static std::vector<float> fcol, dcol, zbuf;
    static std::vector<int> vbuf;
    tmp.resize(size_t(w) * h);
    fcol.resize(size_t(h));
    dcol.resize(size_t(h));
    const int m = (std::max)(w, h);
    vbuf.resize(size_t(m));
    zbuf.resize(size_t(m) + 1);

    // Columns
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) fcol[size_t(y)] = src[size_t(y) * w + x];
        Edt1D(fcol.data(), dcol.data(), h, vbuf.data(), zbuf.data());
        for (int y = 0; y < h; ++y) tmp[size_t(y) * w + x] = dcol[size_t(y)];
    }
    // Rows
    for (int y = 0; y < h; ++y) {
        Edt1D(&tmp[size_t(y) * w], &dst[size_t(y) * w], w, vbuf.data(), zbuf.data());
    }
}

static IDirectDrawSurface7* CreateHiResSurface(IDirect3DDevice7* device) {
    IDirect3D7* d3d = nullptr;
    IDirectDraw7* dd = nullptr;
    if (FAILED(device->GetDirect3D(&d3d)) || !d3d) return nullptr;
    const HRESULT q = d3d->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&dd));
    d3d->Release();
    if (FAILED(q) || !dd) return nullptr;

    DDSURFACEDESC2 cd = {};
    cd.dwSize = sizeof(cd);
    cd.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
    cd.dwWidth = DstSize;
    cd.dwHeight = DstSize;
    cd.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
    cd.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
    cd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    cd.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
    cd.ddpfPixelFormat.dwRGBBitCount = 32;
    cd.ddpfPixelFormat.dwRBitMask = 0x00FF0000u;
    cd.ddpfPixelFormat.dwGBitMask = 0x0000FF00u;
    cd.ddpfPixelFormat.dwBBitMask = 0x000000FFu;
    cd.ddpfPixelFormat.dwRGBAlphaBitMask = 0xFF000000u;

    IDirectDrawSurface7* out = nullptr;
    const HRESULT c = dd->CreateSurface(&cd, &out, nullptr);
    dd->Release();
    return SUCCEEDED(c) ? out : nullptr;
}

// Content hash of a locked 256x256 page: 64-bit words (rows are 512 or 1024 bytes), FNV-style mixing.
static std::uint64_t HashLockedPage(const unsigned char* base, LONG pitch, size_t rowBytes) {
    std::uint64_t h = 14695981039346656037ull;
    for (int y = 0; y < SrcSize; ++y) {
        const unsigned char* row = base + size_t(y) * pitch;
        size_t i = 0;
        for (; i + 8 <= rowBytes; i += 8) {
            std::uint64_t w;
            memcpy(&w, row + i, 8);
            h = (h ^ w) * 1099511628211ull;
            h ^= h >> 29;
        }
        for (; i < rowBytes; ++i) h = (h ^ row[i]) * 1099511628211ull;
    }
    return h;
}

// 10 Dec 2026: the user's playtest showed subtitles with most letters gone and UI digits wrong. The game adds glyphs to
// its font pages as text needs them, and not every write reaches the Unlock/Blt/BltFast/ReleaseDC hooks, so the 2048
// copy kept the page as it was at first use: glyphs added later drew as empty cells. The page's content is now
// compared once per frame (cheap read-only lock + hash) before its cached copy is used.
static bool HashSource(IDirectDrawSurface7* source, std::uint64_t& outHash) {
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    if (FAILED(source->GetSurfaceDesc(&sd))) return false;
    if (sd.dwWidth != SrcSize || sd.dwHeight != SrcSize) return false;
    const DWORD bpp = sd.ddpfPixelFormat.dwRGBBitCount;
    if (bpp != 8 && bpp != 16 && bpp != 32) return false;
    DDSURFACEDESC2 ld = {};
    ld.dwSize = sizeof(ld);
    struct SelfLockGuard { bool prev; SelfLockGuard() : prev(selfLocking) { selfLocking = true; } ~SelfLockGuard() { selfLocking = prev; } } lockGuard;
    if (FAILED(source->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr)) || !ld.lpSurface) return false;
    outHash = HashLockedPage(static_cast<const unsigned char*>(ld.lpSurface), ld.lPitch, size_t(SrcSize) * (bpp / 8));
    source->Unlock(nullptr);
    return true;
}

static bool PageFormatSupported(const DDPIXELFORMAT& pf) {
    const DWORD bpp = pf.dwRGBBitCount;
    const DWORD pfFlags = pf.dwFlags;
    return ((pfFlags & DDPF_RGB) && (bpp == 16 || bpp == 32)) ||
           (((pfFlags & DDPF_ALPHA) || (pfFlags & DDPF_LUMINANCE)) && bpp == 8);
}

// Page pixels (any pitch) -> straight RGBA floats for the SDF synthesis.
static void DecodePage(const DDPIXELFORMAT& pf, const unsigned char* base, LONG pitch,
                       std::vector<float>& srcR, std::vector<float>& srcG,
                       std::vector<float>& srcB, std::vector<float>& srcA) {
    const DWORD bpp = pf.dwRGBBitCount;
    const DWORD pfFlags = pf.dwFlags;
    const bool isRgb16 = (pfFlags & DDPF_RGB) && bpp == 16;
    const bool isAlpha8 = ((pfFlags & DDPF_ALPHA) || (pfFlags & DDPF_LUMINANCE)) && bpp == 8;
    DDSURFACEDESC2 sd = {};
    sd.ddpfPixelFormat = pf;
    struct { LONG lPitch; } ld = { pitch };

    srcR.resize(size_t(SrcSize) * SrcSize);
    srcG.resize(size_t(SrcSize) * SrcSize);
    srcB.resize(size_t(SrcSize) * SrcSize);
    srcA.resize(size_t(SrcSize) * SrcSize);

    if (isAlpha8) {
        for (int y = 0; y < SrcSize; ++y) {
            const unsigned char* row = base + size_t(y) * ld.lPitch;
            for (int x = 0; x < SrcSize; ++x) {
                const size_t idx = size_t(y) * SrcSize + x;
                srcR[idx] = 1.f; srcG[idx] = 1.f; srcB[idx] = 1.f;
                srcA[idx] = float(row[x]) * (1.f / 255.f);
            }
        }
    } else {
        int rs = 0, rb = 0, gs = 0, gb = 0, bs = 0, bb = 0, as = 0, ab = 0;
        MaskShift(sd.ddpfPixelFormat.dwRBitMask, rs, rb);
        MaskShift(sd.ddpfPixelFormat.dwGBitMask, gs, gb);
        MaskShift(sd.ddpfPixelFormat.dwBBitMask, bs, bb);
        const bool hasAlpha = (pfFlags & DDPF_ALPHAPIXELS) != 0 && sd.ddpfPixelFormat.dwRGBAlphaBitMask != 0;
        if (hasAlpha) MaskShift(sd.ddpfPixelFormat.dwRGBAlphaBitMask, as, ab);
        const float rInv = rb ? 1.f / float((1u << rb) - 1u) : 0.f;
        const float gInv = gb ? 1.f / float((1u << gb) - 1u) : 0.f;
        const float bInv = bb ? 1.f / float((1u << bb) - 1u) : 0.f;
        const float aInv = ab ? 1.f / float((1u << ab) - 1u) : 0.f;

        for (int y = 0; y < SrcSize; ++y) {
            const unsigned char* row = base + size_t(y) * ld.lPitch;
            for (int x = 0; x < SrcSize; ++x) {
                const DWORD px = isRgb16
                    ? DWORD(reinterpret_cast<const WORD*>(row)[x])
                    : reinterpret_cast<const DWORD*>(row)[x];
                const float r = rb ? float((px & sd.ddpfPixelFormat.dwRBitMask) >> rs) * rInv : 1.f;
                const float g = gb ? float((px & sd.ddpfPixelFormat.dwGBitMask) >> gs) * gInv : 1.f;
                const float b = bb ? float((px & sd.ddpfPixelFormat.dwBBitMask) >> bs) * bInv : 1.f;
                const float a = hasAlpha
                    ? float((px & sd.ddpfPixelFormat.dwRGBAlphaBitMask) >> as) * aInv
                    : (std::max)(r, (std::max)(g, b));
                const size_t idx = size_t(y) * SrcSize + x;
                srcR[idx] = r; srcG[idx] = g; srcB[idx] = b; srcA[idx] = a;
            }
        }
    }
}

static bool ReadSourceAndHash(IDirectDrawSurface7* source,
                              std::vector<float>& srcR, std::vector<float>& srcG,
                              std::vector<float>& srcB, std::vector<float>& srcA,
                              std::uint64_t& outHash) {
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    if (FAILED(source->GetSurfaceDesc(&sd))) return false;
    if (sd.dwWidth != SrcSize || sd.dwHeight != SrcSize) return false;
    if (!PageFormatSupported(sd.ddpfPixelFormat)) return false;
    const DWORD bpp = sd.ddpfPixelFormat.dwRGBBitCount;

    DDSURFACEDESC2 ld = {};
    ld.dwSize = sizeof(ld);
    struct SelfLockGuard { bool prev; SelfLockGuard() : prev(selfLocking) { selfLocking = true; } ~SelfLockGuard() { selfLocking = prev; } } lockGuard;
    if (FAILED(source->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr)) || !ld.lpSurface) return false;
    const unsigned char* base = static_cast<const unsigned char*>(ld.lpSurface);
    outHash = HashLockedPage(base, ld.lPitch, size_t(SrcSize) * (bpp / 8));
    DecodePage(sd.ddpfPixelFormat, base, ld.lPitch, srcR, srcG, srcB, srcA);
    source->Unlock(nullptr);
    return true;
}

static bool SynthesizeHiRes(IDirectDrawSurface7* dst,
                            const std::vector<float>& srcR, const std::vector<float>& srcG,
                            const std::vector<float>& srcB, const std::vector<float>& srcA) {
    static std::vector<float> fieldIn, fieldOut, distIn, distOut, sdf;
    static int x0Tab[DstSize], x1Tab[DstSize];
    static float fxTab[DstSize];
    static bool tablesReady = false;
    if (!tablesReady) {
        for (int o = 0; o < DstSize; ++o) {
            float s = (float(o) + 0.5f) * (1.f / float(Scale)) - 0.5f;
            if (s < 0.f) s = 0.f;
            if (s > float(SrcSize - 1)) s = float(SrcSize - 1);
            const int i0 = int(s);
            const int i1 = (std::min)(i0 + 1, SrcSize - 1);
            x0Tab[o] = i0;
            x1Tab[o] = i1;
            fxTab[o] = s - float(i0);
        }
        tablesReady = true;
    }

    const size_t n = size_t(SrcSize) * SrcSize;
    fieldIn.resize(n);
    fieldOut.resize(n);
    distIn.resize(n);
    distOut.resize(n);
    sdf.resize(n);

    constexpr float Threshold = 0.38f;
    bool hasFg = false, hasBg = false;
    for (size_t i = 0; i < n; ++i) {
        if (srcA[i] >= Threshold) {
            fieldOut[i] = 0.f;
            fieldIn[i] = 1e8f;
            hasFg = true;
        } else {
            fieldOut[i] = 1e8f;
            fieldIn[i] = 0.f;
            hasBg = true;
        }
    }

    if (hasFg && hasBg) {
        Edt2D(fieldOut.data(), distOut.data(), SrcSize, SrcSize);
        Edt2D(fieldIn.data(), distIn.data(), SrcSize, SrcSize);
        for (size_t i = 0; i < n; ++i) {
            const float a = srcA[i];
            float sd;
            if (a > 0.02f && a < 0.98f && (distIn[i] <= 2.01f || distOut[i] <= 2.01f)) {
                sd = a - Threshold;
            } else if (a >= Threshold) {
                sd = std::sqrt(distIn[i]) - 0.5f;
            } else {
                sd = -(std::sqrt(distOut[i]) - 0.5f);
            }
            // Never drop faint/thin isolated anti-aliased strokes.
            if (a > 0.08f && sd < (a - Threshold)) sd = a - Threshold;
            sdf[i] = sd;
        }
    } else {
        const float fill = hasFg ? 8.f : -8.f;
        for (size_t i = 0; i < n; ++i) sdf[i] = fill;
    }

    DDSURFACEDESC2 ld = {};
    ld.dwSize = sizeof(ld);
    struct SelfLockGuard { SelfLockGuard() { selfLocking = true; } ~SelfLockGuard() { selfLocking = false; } } lockGuard;
    if (FAILED(dst->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr)) || !ld.lpSurface) return false;

    constexpr float Edge = 0.16f;
    constexpr float InvEdge2 = 1.0f / (2.0f * Edge);
    unsigned char* dstBase = static_cast<unsigned char*>(ld.lpSurface);

    for (int oy = 0; oy < DstSize; ++oy) {
        const int y0 = x0Tab[oy];
        const int y1 = x1Tab[oy];
        const float fy = fxTab[oy];
        const float fy0 = 1.f - fy;
        const size_t row0 = size_t(y0) * SrcSize;
        const size_t row1 = size_t(y1) * SrcSize;
        DWORD* outRow = reinterpret_cast<DWORD*>(dstBase + size_t(oy) * ld.lPitch);

        for (int ox = 0; ox < DstSize; ++ox) {
            const int x0 = x0Tab[ox];
            const int x1 = x1Tab[ox];
            const float fx = fxTab[ox];
            const float fx0 = 1.f - fx;

            const size_t i00 = row0 + x0;
            const size_t i10 = row0 + x1;
            const size_t i01 = row1 + x0;
            const size_t i11 = row1 + x1;

            const float w00 = fx0 * fy0;
            const float w10 = fx * fy0;
            const float w01 = fx0 * fy;
            const float w11 = fx * fy;

            const float sd = w00 * sdf[i00] + w10 * sdf[i10] + w01 * sdf[i01] + w11 * sdf[i11];
            const float t = (sd + Edge) * InvEdge2;
            if (t <= 0.f) {
                outRow[ox] = 0u;
                continue;
            }
            const unsigned int alpha = (t >= 1.f)
                ? 255u
                : static_cast<unsigned int>((t * t * (3.f - 2.f * t)) * 255.f + 0.5f);
            if (!alpha) {
                outRow[ox] = 0u;
                continue;
            }

            // Alpha-weighted RGB interpolation avoids dark background bleed along glyph edges.
            const float aw00 = w00 * srcA[i00];
            const float aw10 = w10 * srcA[i10];
            const float aw01 = w01 * srcA[i01];
            const float aw11 = w11 * srcA[i11];
            const float awSum = aw00 + aw10 + aw01 + aw11;
            float r = 1.f, g = 1.f, b = 1.f;
            if (awSum > 1e-4f) {
                const float invAw = 1.f / awSum;
                r = (aw00 * srcR[i00] + aw10 * srcR[i10] + aw01 * srcR[i01] + aw11 * srcR[i11]) * invAw;
                g = (aw00 * srcG[i00] + aw10 * srcG[i10] + aw01 * srcG[i01] + aw11 * srcG[i11]) * invAw;
                b = (aw00 * srcB[i00] + aw10 * srcB[i10] + aw01 * srcB[i01] + aw11 * srcB[i11]) * invAw;
            } else {
                r = w00 * srcR[i00] + w10 * srcR[i10] + w01 * srcR[i01] + w11 * srcR[i11];
                g = w00 * srcG[i00] + w10 * srcG[i10] + w01 * srcG[i01] + w11 * srcG[i11];
                b = w00 * srcB[i00] + w10 * srcB[i10] + w01 * srcB[i01] + w11 * srcB[i11];
            }
            const unsigned int ri = static_cast<unsigned int>((std::min)(255.f, (std::max)(0.f, r * 255.f + 0.5f)));
            const unsigned int gi = static_cast<unsigned int>((std::min)(255.f, (std::max)(0.f, g * 255.f + 0.5f)));
            const unsigned int bi = static_cast<unsigned int>((std::min)(255.f, (std::max)(0.f, b * 255.f + 0.5f)));
            outRow[ox] = (alpha << 24) | (ri << 16) | (gi << 8) | bi;
        }
    }

    dst->Unlock(nullptr);
    return true;
}

static IDirectDrawSurface7* Resolve(IDirect3DDevice7* device, IDirectDrawSurface7* source) {
    if (!hiresFonts || !device || !source) return nullptr;

    Entry* found = nullptr;
    Entry* freeSlot = nullptr;
    const LONG count = entryCount;
    for (LONG i = 0; i < count; ++i) {
        if (entries[i].source == source) { found = &entries[i]; break; }
        if (!freeSlot && entries[i].source == nullptr) freeSlot = &entries[i];
    }

    const LONG frame = InterlockedCompareExchange(&Frames, 0, 0);
    bool hookDirty = false;
    if (found) {
        if (found->failed) return nullptr;
        hookDirty = InterlockedCompareExchange(&found->dirty, 0, 0) != 0;
        if (found->hires && !hookDirty) {
            // Already compared this frame: no lock.
            if (found->checkedFrame == frame) return found->hires;
            std::uint64_t now = 0;
            if (HashSource(source, now) && now == found->hash) {
                found->checkedFrame = frame;
                return found->hires;
            }
        }
    } else {
        EnsureSurfaceHooked(source);
    }

    if (found) InterlockedExchange(&found->dirty, 0);

    static std::vector<float> srcR, srcG, srcB, srcA;
    std::uint64_t hash = 0;
    if (!ReadSourceAndHash(source, srcR, srcG, srcB, srcA, hash)) {
        if (found) found->failed = true;
        return nullptr;
    }

    if (!found) {
        if (freeSlot) {
            found = freeSlot;
        } else if (count < static_cast<LONG>(MaxCachedPages)) {
            found = &entries[count];
            InterlockedIncrement(&entryCount);
        } else {
            LONG victimIdx = -1;
            for (LONG i = 0; i < static_cast<LONG>(MaxCachedPages); ++i) {
                if (entries[i].failed || !entries[i].hires) { victimIdx = i; break; }
            }
            if (victimIdx < 0) {
                victimIdx = evictCursor % static_cast<LONG>(MaxCachedPages);
                evictCursor = (victimIdx + 1) % static_cast<LONG>(MaxCachedPages);
            }
            found = &entries[victimIdx];
            ReleaseHiResQuietly(found->hires);
        }
        found->source = source;
        found->hires = nullptr;
        found->hash = 0;
        found->dirty = 0;
        found->failed = false;
    }

    found->checkedFrame = frame;
    if (found->hires && found->hash == hash) return found->hires;

    // Changed content goes into a new surface: rewriting the old one in place relied on every layer below
    // (dxwrapper managed copy, bridge, Remix) noticing a second upload of the same texture.
    IDirectDrawSurface7* fresh = CreateHiResSurface(device);
    if (!fresh) { ReleaseHiResQuietly(found->hires); found->failed = true; return nullptr; }
    if (!SynthesizeHiRes(fresh, srcR, srcG, srcB, srcA)) {
        ReleaseHiResQuietly(fresh);
        ReleaseHiResQuietly(found->hires);
        found->failed = true;
        return nullptr;
    }
    const bool replaced = found->hires != nullptr;
    ReleaseHiResQuietly(found->hires);
    found->hires = fresh;
    found->hash = hash;
    const LONG made = InterlockedIncrement(&upscaledFonts);
    if (LogFile && InterlockedIncrement(&resynthLogged) <= 400) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"ui-font-page\",\"frame\":%ld,\"page\":\"%p\",\"hash\":\"%016llx\","
            "\"replaced\":%d,\"hook_dirty\":%d,\"made\":%ld}\n",
            frame, static_cast<void*>(source), static_cast<unsigned long long>(hash), replaced ? 1 : 0,
            hookDirty ? 1 : 0, made);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
    return found->hires;
}

} // namespace font_upscale

// ---------------------------------------------------------------------------
// [ui] text_snapshot=1 (11 Dec 2026): a held text draw keeps the font page as it was when the game drew it.
// The game fills its 256x256 font pages with glyphs as text needs them and, when a page is full, clears it and
// fills it again, several times within one frame for a long subtitle in the large font (and for capitals and digits
// in the small one). In 2001 every text draw was rasterised at once, so each saw its own glyphs. [ui] defer=1 holds
// the UI draws to the end of the frame, so every text draw sampled the page as the frame's last fill left it: the
// user's playtest subtitles lost most letters (large font) or the capitals (small font), counters showed wrong
// digits. At Hold the page rows under the draw's texture coordinates are copied; at the flush a draw whose rows
// changed since gets a page made of the final page with its own rows put back (a 256 copy, or the 2048 SDF page
// with hires_fonts), cached by content so a repeating subtitle builds each page once. Default 0 (old behaviour).
// ---------------------------------------------------------------------------
namespace text_snap {

constexpr int Size = font_upscale::SrcSize;
constexpr int RowPad = 3;          // bilinear and SDF neighbourhood around the glyph rows
constexpr size_t MaxVariants = 16;  // a 2048 page is 16 MB

struct Snap {
    IDirectDrawSurface7* tex;
    DDPIXELFORMAT pf;
    int y0, y1;                    // rows [y0, y1)
    size_t offset;                 // into pool
    size_t rowBytes;
};
static std::vector<Snap> snaps;
static std::vector<unsigned char> pool;

struct Variant {
    std::uint64_t hash = 0;
    bool hires = false;
    IDirectDrawSurface7* surface = nullptr;
    LONG used = 0;
};
static Variant variants[MaxVariants];
static LONG flushNo = 0;

// Per-flush copy of each page's final content.
struct Final { IDirectDrawSurface7* tex; DDPIXELFORMAT pf; size_t rowBytes; std::vector<unsigned char> bytes; bool ok; };
static std::vector<Final> finals;

static volatile LONG taken = 0, changedDraws = 0, variantsMade = 0, variantHits = 0;
static LARGE_INTEGER qpf = {};
static LONGLONG takeTicks = 0, flushTicks = 0, resolveTicks = 0;

static LONGLONG Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

static DWORD TexcoordOffset(DWORD fvf) {
    if (((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT) < 1) return 0;
    DWORD off = 0;
    switch (fvf & D3DFVF_POSITION_MASK) {
        case D3DFVF_XYZ: off = 12; break;
        case D3DFVF_XYZRHW: off = 16; break;
        case D3DFVF_XYZB1: off = 16; break;
        case D3DFVF_XYZB2: off = 20; break;
        case D3DFVF_XYZB3: off = 24; break;
        case D3DFVF_XYZB4: off = 28; break;
        case D3DFVF_XYZB5: off = 32; break;
        default: return 0;
    }
    if (fvf & D3DFVF_NORMAL) off += 12;
    if (fvf & D3DFVF_RESERVED1) off += 4;
    if (fvf & D3DFVF_DIFFUSE) off += 4;
    if (fvf & D3DFVF_SPECULAR) off += 4;
    return off;
}

static void ReleaseVariant(Variant& v) {
    font_upscale::ReleaseHiResQuietly(v.surface);
    v.hash = 0;
    v.used = 0;
}

static void ResetAll() {
    for (auto& v : variants) ReleaseVariant(v);
    snaps.clear();
    pool.clear();
    finals.clear();
}

static int Take(IDirectDrawSurface7* tex, DWORD fvf, const unsigned char* v, DWORD count, uintptr_t caller) {
    if (!textSnapshot || !tex || !v || !count || caller != 0x0082A81Bu) return 0;
    const LONGLONG t0 = Now();
    int result = 0;
    const DWORD stride = ui_defer::FvfSize(fvf);
    const DWORD tc = TexcoordOffset(fvf);
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    if (stride && tc && SUCCEEDED(tex->GetSurfaceDesc(&sd)) && sd.dwWidth == Size && sd.dwHeight == Size &&
        font_upscale::PageFormatSupported(sd.ddpfPixelFormat)) {
        float v0 = 1e30f, v1 = -1e30f;
        for (DWORD i = 0; i < count; ++i) {
            const float* uv = reinterpret_cast<const float*>(v + size_t(i) * stride + tc);
            if (!std::isfinite(uv[1])) continue;
            v0 = (std::min)(v0, uv[1]); v1 = (std::max)(v1, uv[1]);
        }
        if (v1 >= v0) {
            const int y0 = (std::max)(0, int(std::floor(v0 * Size)) - RowPad);
            const int y1 = (std::min)(Size, int(std::ceil(v1 * Size)) + RowPad);
            if (y1 > y0) {
                const size_t rowBytes = size_t(Size) * (sd.ddpfPixelFormat.dwRGBBitCount / 8);
                DDSURFACEDESC2 ld = {};
                ld.dwSize = sizeof(ld);
                const bool prev = font_upscale::selfLocking;
                font_upscale::selfLocking = true;
                if (SUCCEEDED(tex->Lock(nullptr, &ld, DDLOCK_DONOTWAIT | DDLOCK_READONLY, nullptr)) && ld.lpSurface) {   // never wait inside the game's draw
                    const size_t offset = pool.size();
                    pool.resize(offset + rowBytes * size_t(y1 - y0));
                    const unsigned char* base = static_cast<const unsigned char*>(ld.lpSurface);
                    for (int y = y0; y < y1; ++y)
                        memcpy(pool.data() + offset + rowBytes * size_t(y - y0), base + size_t(y) * ld.lPitch, rowBytes);
                    tex->Unlock(nullptr);
                    snaps.push_back(Snap{ tex, sd.ddpfPixelFormat, y0, y1, offset, rowBytes });
                    result = int(snaps.size());
                    InterlockedIncrement(&taken);
                }
                font_upscale::selfLocking = prev;
            }
        }
    }
    takeTicks += Now() - t0;
    return result;
}

static Final* FinalOf(IDirectDrawSurface7* tex, const DDPIXELFORMAT& pf, size_t rowBytes) {
    for (auto& f : finals) if (f.tex == tex) return f.ok ? &f : nullptr;
    finals.push_back(Final{ tex, pf, rowBytes, {}, false });
    Final& f = finals.back();
    DDSURFACEDESC2 ld = {};
    ld.dwSize = sizeof(ld);
    const bool prev = font_upscale::selfLocking;
    font_upscale::selfLocking = true;
    if (SUCCEEDED(tex->Lock(nullptr, &ld, DDLOCK_DONOTWAIT | DDLOCK_READONLY, nullptr)) && ld.lpSurface) {   // never wait inside the game's draw
        f.bytes.resize(rowBytes * Size);
        const unsigned char* base = static_cast<const unsigned char*>(ld.lpSurface);
        for (int y = 0; y < Size; ++y) memcpy(f.bytes.data() + rowBytes * size_t(y), base + size_t(y) * ld.lPitch, rowBytes);
        tex->Unlock(nullptr);
        f.ok = true;
    }
    font_upscale::selfLocking = prev;
    return f.ok ? &f : nullptr;
}

static IDirectDrawSurface7* CreatePageSurface(IDirect3DDevice7* device, const DDPIXELFORMAT& pf) {
    IDirect3D7* d3d = nullptr;
    IDirectDraw7* dd = nullptr;
    if (FAILED(device->GetDirect3D(&d3d)) || !d3d) return nullptr;
    const HRESULT q = d3d->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&dd));
    d3d->Release();
    if (FAILED(q) || !dd) return nullptr;
    DDSURFACEDESC2 cd = {};
    cd.dwSize = sizeof(cd);
    cd.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
    cd.dwWidth = Size;
    cd.dwHeight = Size;
    cd.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
    cd.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
    cd.ddpfPixelFormat = pf;
    cd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    IDirectDrawSurface7* out = nullptr;
    const HRESULT c = dd->CreateSurface(&cd, &out, nullptr);
    dd->Release();
    return SUCCEEDED(c) ? out : nullptr;
}

// A page with these bytes (tight rows), as the draw needs it: the 2048 SDF page or a 256 copy.
static IDirectDrawSurface7* VariantFor(IDirect3DDevice7* device, const DDPIXELFORMAT& pf, size_t rowBytes,
                                       const std::vector<unsigned char>& bytes, bool hires) {
    std::uint64_t hash = font_upscale::HashLockedPage(bytes.data(), LONG(rowBytes), rowBytes) ^ (hires ? 0x9E3779B97F4A7C15ull : 0ull);
    for (auto& v : variants) {
        if (v.surface && v.hash == hash && v.hires == hires) { v.used = flushNo; InterlockedIncrement(&variantHits); return v.surface; }
    }
    Variant* slot = &variants[0];
    for (auto& v : variants) {
        if (!v.surface) { slot = &v; break; }
        if (v.used < slot->used) slot = &v;
    }
    if (slot->surface && slot->used == flushNo) return nullptr;   // all in use this frame: draw as before
    ReleaseVariant(*slot);
    IDirectDrawSurface7* s = nullptr;
    if (hires) {
        static std::vector<float> r, g, b, a;
        font_upscale::DecodePage(pf, bytes.data(), LONG(rowBytes), r, g, b, a);
        s = font_upscale::CreateHiResSurface(device);
        if (s && !font_upscale::SynthesizeHiRes(s, r, g, b, a)) font_upscale::ReleaseHiResQuietly(s);
    } else {
        s = CreatePageSurface(device, pf);
        if (s) {
            DDSURFACEDESC2 ld = {};
            ld.dwSize = sizeof(ld);
            const bool prev = font_upscale::selfLocking;
            font_upscale::selfLocking = true;
            if (SUCCEEDED(s->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr)) && ld.lpSurface) {
                unsigned char* base = static_cast<unsigned char*>(ld.lpSurface);
                for (int y = 0; y < Size; ++y) memcpy(base + size_t(y) * ld.lPitch, bytes.data() + rowBytes * size_t(y), rowBytes);
                s->Unlock(nullptr);
            } else {
                font_upscale::selfLocking = prev;
                font_upscale::ReleaseHiResQuietly(s);
            }
            font_upscale::selfLocking = prev;
        }
    }
    if (!s) return nullptr;
    slot->surface = s;
    slot->hash = hash;
    slot->hires = hires;
    slot->used = flushNo;
    InterlockedIncrement(&variantsMade);
    return s;
}

// At the flush, before the font pages are resolved: draws whose rows changed since Hold get their own page.
static void Apply(IDirect3DDevice7* device, std::vector<ui_defer::Held>& held, bool hiresFor(const ui_defer::Held&)) {
    if (!textSnapshot || snaps.empty()) return;
    const LONGLONG t0 = Now();
    ++flushNo;
    static std::vector<unsigned char> page;
    for (auto& h : held) {
        if (!h.textSnap || h.textSnap > int(snaps.size()) || h.skip) continue;
        const Snap& s = snaps[size_t(h.textSnap - 1)];
        if (s.tex != h.tex[0]) continue;
        Final* f = FinalOf(s.tex, s.pf, s.rowBytes);
        if (!f) continue;
        const size_t len = s.rowBytes * size_t(s.y1 - s.y0);
        if (memcmp(f->bytes.data() + s.rowBytes * size_t(s.y0), pool.data() + s.offset, len) == 0) continue;
        if (InterlockedIncrement(&changedDraws) <= 40 && LogFile) {
            float x0 = 0.f, y0 = 0.f, x1 = 0.f, y1 = 0.f;
            ComputeBoundsXY(h, x0, y0, x1, y1);
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"ui-text-snapshot-changed\",\"frame\":%ld,\"camera\":%ld,\"page\":\"%p\",\"rows\":[%d,%d],"
                "\"quads\":%lu,\"x\":[%.0f,%.0f],\"y\":[%.0f,%.0f]}\n", InterlockedCompareExchange(&Frames, 0, 0),
                bw_capture::CameraFrameNow(), static_cast<void*>(s.tex), s.y0, s.y1, h.count / 4, x0, x1, y0, y1);
            fflush(LogFile);
            ReleaseSRWLockExclusive(&LogLock);
        }
        page = f->bytes;
        memcpy(page.data() + s.rowBytes * size_t(s.y0), pool.data() + s.offset, len);
        if (IDirectDrawSurface7* v = VariantFor(device, s.pf, s.rowBytes, page, hiresFor(h))) h.overrideTex0 = v;
    }
    flushTicks += Now() - t0;
}

static void EndFrame() {
    snaps.clear();
    pool.clear();
    finals.clear();
    static LONG frames = 0;
    if (!textSnapshot) return;
    if (++frames % 600 == 0 && LogFile) {
        if (!qpf.QuadPart) QueryPerformanceFrequency(&qpf);
        const double us = 1e6 / double(qpf.QuadPart) / 600.0;
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"ui-text-snapshot\",\"frames\":%ld,\"taken\":%ld,\"changed_draws\":%ld,\"variants_made\":%ld,"
            "\"variant_hits\":%ld,\"take_us_per_frame\":%.1f,\"apply_us_per_frame\":%.1f,\"font_resolve_us_per_frame\":%.1f}\n",
            frames, taken, changedDraws, variantsMade, variantHits, double(takeTicks) * us, double(flushTicks) * us, double(resolveTicks) * us);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
        takeTicks = flushTicks = resolveTicks = 0;
    }
}

} // namespace text_snap

static int TextSnapshotTake(IDirectDrawSurface7* tex, DWORD fvf, const unsigned char* v, DWORD count, uintptr_t caller) {
    return text_snap::Take(tex, fvf, v, count, caller);
}
static void TextSnapshotEndFrame() { text_snap::EndFrame(); }

// ---------------------------------------------------------------------------
// Tier 2B + 2C: 2048x2048 4K 2D Chrome Sheet Loader (post-injectRTX ui_defer)
// ---------------------------------------------------------------------------
namespace chrome_upscale {

constexpr int SrcSize = 256;
constexpr int DstSize = 2048;
constexpr size_t MaxCached = 128;

struct SheetMap {
    std::uint64_t hash;
    const wchar_t* ddsName;
};

static const SheetMap kSheets[] = {
    { 0x84CB9A4CE1E540E1ull, L"Front_end_buttons.a.rtex.dds" },
    { 0x8B825A5F9A5BF582ull, L"mousehelp.a.rtex.dds" },
    { 0x001BA41A08E7A9C1ull, L"S_Gesture0.a.rtex.dds" },
    { 0x3D0067581B83121Bull, L"S_Gesture1.a.rtex.dds" },
    { 0x4AC89B36044511AEull, L"gatheringtext.a.rtex.dds" },
    { 0xF5F2AC1A83B98CBCull, L"misc0.a.rtex.dds" },
    { 0xA586E6BE81AC9525ull, L"p4.a.rtex.dds" },
    { 0xB57B7EE981866345ull, L"p4t.a.rtex.dds" },
    { 0x8537BCCDF5E5D345ull, L"pin.a.rtex.dds" },
    { 0x04B3ACF146E8D02Bull, L"ChooseSymbol.a.rtex.dds" },
    { 0x59D6BD973D4E3BFDull, L"PlayersSymbols.a.rtex.dds" },
    { 0xE77729667BD6642Bull, L"I_PLAYER_SYMBOLS_.a.rtex.dds" },
    { 0x6408D2652CEC2310ull, L"ChallengeScroll.a.rtex.dds" },
};

struct Entry {
    IDirectDrawSurface7* source = nullptr;
    IDirectDrawSurface7* hires = nullptr;
    bool checked = false;
    DWORD lastUsed = 0;
};

static Entry entries[MaxCached] = {};
static volatile LONG entryCount = 0;
static LONG evictCursor = 0;

static void InvalidateSurface(IDirectDrawSurface7* s) {
    if (!s) return;
    const LONG count = entryCount;
    for (LONG i = 0; i < count; ++i) {
        if (entries[i].source == s) {
            entries[i].source = nullptr;
            entries[i].checked = false;
            font_upscale::ReleaseHiResQuietly(entries[i].hires);
        }
    }
}

static void OnSurfaceModified(IDirectDrawSurface7* s) {
    InvalidateSurface(s);
}

static void OnSurfaceDestroyed(IDirectDrawSurface7* s) {
    InvalidateSurface(s);
}

static void ResetAll() {
    const LONG count = entryCount;
    for (LONG i = 0; i < count; ++i) {
        entries[i].source = nullptr;
        entries[i].checked = false;
        font_upscale::ReleaseHiResQuietly(entries[i].hires);
    }
    InterlockedExchange(&entryCount, 0);
    evictCursor = 0;
}

static const wchar_t* FindSheet(std::uint64_t h) {
    for (const auto& s : kSheets) {
        if (s.hash == h) return s.ddsName;
    }
    return nullptr;
}

static bool ComputeSurfaceHash(IDirectDrawSurface7* source, std::uint64_t& outHash) {
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    if (FAILED(source->GetSurfaceDesc(&sd))) return false;
    if (sd.dwWidth != SrcSize || sd.dwHeight != SrcSize) return false;
    const DWORD pfFlags = sd.ddpfPixelFormat.dwFlags;
    const DWORD bpp = sd.ddpfPixelFormat.dwRGBBitCount;
    if (!(pfFlags & DDPF_RGB) || bpp != 16) return false;

    DDSURFACEDESC2 ld = {};
    ld.dwSize = sizeof(ld);
    struct SelfLockGuard { bool prev; SelfLockGuard() : prev(font_upscale::selfLocking) { font_upscale::selfLocking = true; } ~SelfLockGuard() { font_upscale::selfLocking = prev; } } lockGuard;
    if (FAILED(source->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr)) || !ld.lpSurface) return false;

    const unsigned char* base = static_cast<const unsigned char*>(ld.lpSurface);
    constexpr size_t rowBytes = size_t(SrcSize) * 2;
    std::uint64_t h = 14695981039346656037ull;
    for (int y = 0; y < SrcSize; ++y) {
        const unsigned char* row = base + size_t(y) * ld.lPitch;
        for (size_t i = 0; i < rowBytes; ++i) {
            h ^= row[i];
            h *= 1099511628211ull;
        }
    }
    source->Unlock(nullptr);
    outHash = h;
    return true;
}

static bool LoadBc3DdsToSurface(IDirectDrawSurface7* dst, const wchar_t* ddsName) {
    wchar_t exePath[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    wchar_t* slash = wcsrchr(exePath, L'\\');
    if (!slash) return false;
    slash[1] = L'\0';

    std::wstring fullPath = std::wstring(exePath) + L"rtx-remix\\mods\\buildings-v1\\assets\\ui_2d\\" + ddsName;
    HANDLE hf = CreateFileW(fullPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;

    unsigned char hdr[148] = {};
    DWORD bytesRead = 0;
    const bool hdrOk = ReadFile(hf, hdr, 128, &bytesRead, nullptr) != 0 && bytesRead == 128;
    if (!hdrOk || hdr[0] != 'D' || hdr[1] != 'D' || hdr[2] != 'S' || hdr[3] != ' ') {
        CloseHandle(hf);
        return false;
    }
    DWORD ddsH = 0, ddsW = 0;
    std::memcpy(&ddsH, hdr + 12, 4);
    std::memcpy(&ddsW, hdr + 16, 4);
    if (ddsW != DstSize || ddsH != DstSize) {
        CloseHandle(hf);
        return false;
    }
    if (hdr[84] == 'D' && hdr[85] == 'X' && hdr[86] == '1' && hdr[87] == '0') {
        DWORD dx10Read = 0;
        if (!ReadFile(hf, hdr + 128, 20, &dx10Read, nullptr) || dx10Read != 20) {
            CloseHandle(hf);
            return false;
        }
    }

    constexpr size_t blocksX = DstSize / 4;
    constexpr size_t blocksY = DstSize / 4;
    constexpr size_t payloadBytes = blocksX * blocksY * 16;
    static std::vector<unsigned char> bc3;
    bc3.resize(payloadBytes);
    DWORD totalRead = 0;
    while (totalRead < payloadBytes) {
        DWORD chunk = 0;
        if (!ReadFile(hf, bc3.data() + totalRead, static_cast<DWORD>(payloadBytes - totalRead), &chunk, nullptr) || chunk == 0) {
            CloseHandle(hf);
            return false;
        }
        totalRead += chunk;
    }
    CloseHandle(hf);

    DDSURFACEDESC2 ld = {};
    ld.dwSize = sizeof(ld);
    struct SelfLockGuard { bool prev; SelfLockGuard() : prev(font_upscale::selfLocking) { font_upscale::selfLocking = true; } ~SelfLockGuard() { font_upscale::selfLocking = prev; } } lockGuard;
    if (FAILED(dst->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr)) || !ld.lpSurface) return false;

    unsigned char* dstBase = static_cast<unsigned char*>(ld.lpSurface);
    for (size_t by = 0; by < blocksY; ++by) {
        for (size_t bx = 0; bx < blocksX; ++bx) {
            const unsigned char* blk = bc3.data() + (by * blocksX + bx) * 16;

            // BC3 alpha block (8 bytes).
            unsigned int a[8];
            a[0] = blk[0];
            a[1] = blk[1];
            if (a[0] > a[1]) {
                a[2] = (6 * a[0] + 1 * a[1] + 3) / 7;
                a[3] = (5 * a[0] + 2 * a[1] + 3) / 7;
                a[4] = (4 * a[0] + 3 * a[1] + 3) / 7;
                a[5] = (3 * a[0] + 4 * a[1] + 3) / 7;
                a[6] = (2 * a[0] + 5 * a[1] + 3) / 7;
                a[7] = (1 * a[0] + 6 * a[1] + 3) / 7;
            } else {
                a[2] = (4 * a[0] + 1 * a[1] + 2) / 5;
                a[3] = (3 * a[0] + 2 * a[1] + 2) / 5;
                a[4] = (2 * a[0] + 3 * a[1] + 2) / 5;
                a[5] = (1 * a[0] + 4 * a[1] + 2) / 5;
                a[6] = 0;
                a[7] = 255;
            }
            std::uint64_t aBits =
                (std::uint64_t(blk[2])) |
                (std::uint64_t(blk[3]) << 8) |
                (std::uint64_t(blk[4]) << 16) |
                (std::uint64_t(blk[5]) << 24) |
                (std::uint64_t(blk[6]) << 32) |
                (std::uint64_t(blk[7]) << 40);

            // BC3 color block (8 bytes, RGB565 endpoints).
            const unsigned int c0 = unsigned(blk[8]) | (unsigned(blk[9]) << 8);
            const unsigned int c1 = unsigned(blk[10]) | (unsigned(blk[11]) << 8);
            unsigned int r[4], g[4], b[4];
            r[0] = ((c0 >> 11) & 31u) * 255u / 31u;
            g[0] = ((c0 >> 5) & 63u) * 255u / 63u;
            b[0] = (c0 & 31u) * 255u / 31u;
            r[1] = ((c1 >> 11) & 31u) * 255u / 31u;
            g[1] = ((c1 >> 5) & 63u) * 255u / 63u;
            b[1] = (c1 & 31u) * 255u / 31u;
            r[2] = (2 * r[0] + r[1] + 1) / 3;
            g[2] = (2 * g[0] + g[1] + 1) / 3;
            b[2] = (2 * b[0] + b[1] + 1) / 3;
            r[3] = (r[0] + 2 * r[1] + 1) / 3;
            g[3] = (g[0] + 2 * g[1] + 1) / 3;
            b[3] = (b[0] + 2 * b[1] + 1) / 3;

            unsigned int cBits =
                unsigned(blk[12]) |
                (unsigned(blk[13]) << 8) |
                (unsigned(blk[14]) << 16) |
                (unsigned(blk[15]) << 24);

            for (size_t py = 0; py < 4; ++py) {
                DWORD* outRow = reinterpret_cast<DWORD*>(dstBase + (by * 4 + py) * ld.lPitch) + bx * 4;
                for (size_t px = 0; px < 4; ++px) {
                    const unsigned int ai = static_cast<unsigned int>(aBits & 7u);
                    aBits >>= 3;
                    const unsigned int ci = cBits & 3u;
                    cBits >>= 2;
                    outRow[px] = (a[ai] << 24) | (r[ci] << 16) | (g[ci] << 8) | b[ci];
                }
            }
        }
    }

    dst->Unlock(nullptr);
    return true;
}

static IDirectDrawSurface7* Resolve(IDirect3DDevice7* device, IDirectDrawSurface7* source) {
    if (!hiresChrome || !device || !source) return nullptr;
    Entry* freeSlot = nullptr;
    const LONG count = entryCount;
    for (LONG i = 0; i < count; ++i) {
        if (entries[i].source == source) {
            if (hiresCacheFrames && entries[i].hires) entries[i].lastUsed = static_cast<DWORD>(Frames);
            return entries[i].hires;
        }
        if (!freeSlot && entries[i].source == nullptr) freeSlot = &entries[i];
    }

    font_upscale::EnsureSurfaceHooked(source);

    Entry* slot = nullptr;
    if (freeSlot) {
        slot = freeSlot;
    } else if (count < static_cast<LONG>(MaxCached)) {
        slot = &entries[count];
        InterlockedIncrement(&entryCount);
    } else {
        LONG victimIdx = -1;
        for (LONG i = 0; i < static_cast<LONG>(MaxCached); ++i) {
            if (!entries[i].hires) { victimIdx = i; break; }
        }
        if (victimIdx < 0) {
            victimIdx = evictCursor % static_cast<LONG>(MaxCached);
            evictCursor = (victimIdx + 1) % static_cast<LONG>(MaxCached);
        }
        slot = &entries[victimIdx];
        font_upscale::ReleaseHiResQuietly(slot->hires);
    }

    slot->source = source;
    slot->hires = nullptr;
    slot->checked = true;

    std::uint64_t hash = 0;
    if (!ComputeSurfaceHash(source, hash)) return nullptr;
    const wchar_t* ddsName = FindSheet(hash);
    if (!ddsName) return nullptr;

    IDirectDrawSurface7* hr = font_upscale::CreateHiResSurface(device);
    if (!hr) return nullptr;
    if (!LoadBc3DdsToSurface(hr, ddsName)) {
        font_upscale::ReleaseHiResQuietly(hr);
        return nullptr;
    }
    slot->hires = hr;
    if (hiresCacheFrames) slot->lastUsed = static_cast<DWORD>(Frames);
    return hr;
}

} // namespace chrome_upscale

// Borrowed overrideTex0 pointers live through the entire deferred replay. Only
// trim between queues, before any overrides for the next frame are resolved.
// Release our own managed 2048x2048 surfaces, never the game's source pointers.
static void AgeHiresPages() {
    static DWORD lastSweep = 0, lastReport = 0;
    static DWORD expiredFonts = 0, expiredChrome = 0;
    const DWORD frame = static_cast<DWORD>(Frames);
    if (frame - lastSweep < 60 || ui_defer::replaying || !ui_defer::held.empty()) return;
    lastSweep = frame;
    const bool report = LogFile && frame - lastReport >= 600;
    DWORD fonts = 0, chrome = 0;
    for (LONG i = 0; i < font_upscale::entryCount; ++i) {
        auto& e = font_upscale::entries[i];
        if (!e.hires) continue;
        // Resolve checks the page hash once per frame, including on cache hits.
        if (frame - static_cast<DWORD>(e.checkedFrame) >= hiresCacheFrames) {
            if (!e.failed) e.source = nullptr;  // keep the original failure policy
            font_upscale::ReleaseHiResQuietly(e.hires);
            ++expiredFonts;
        } else if (report) ++fonts;
    }
    for (LONG i = 0; i < chrome_upscale::entryCount; ++i) {
        auto& e = chrome_upscale::entries[i];
        if (!e.hires) continue;
        if (frame - e.lastUsed >= hiresCacheFrames) {
            e.source = nullptr;
            e.checked = false;
            font_upscale::ReleaseHiResQuietly(e.hires);
            ++expiredChrome;
        } else if (report) ++chrome;
    }
    if (!report) return;
    lastReport = frame;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"ui-hires-cache\",\"frame\":%lu,\"idle_frames\":%lu,\"fonts\":%lu,\"chrome\":%lu,"
        "\"expired_fonts\":%lu,\"expired_chrome\":%lu}\n", frame, hiresCacheFrames, fonts, chrome, expiredFonts, expiredChrome);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}

// ---------------------------------------------------------------------------
// Tier 3C: Smooth Cursor-Proximity Auto-Hide for Bottom F2 Toolbar
// ---------------------------------------------------------------------------
namespace toolbar_hide {

static float currentAlpha = 1.0f;
static DWORD lastTick = 0;

static HWND FindGameWindow() {
    HWND w = reinterpret_cast<HWND>(uintptr_t(*reinterpret_cast<const DWORD*>(0x00E8C0F4)));
    if (w && IsWindow(w)) return w;
    return GetActiveWindow();
}

static float UpdateAlpha(float vpW, float vpH) {
    if (!toolbarAutohide) {
        currentAlpha = 1.0f;
        return 1.0f;
    }
    const DWORD now = GetTickCount();
    const float dt = lastTick ? (std::min)(float(now - lastTick) * 0.001f, 0.1f) : 0.016f;
    lastTick = now;

    bool hovered = false;
    HWND hwnd = FindGameWindow();
    POINT pt = {};
    if (hwnd && GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
        RECT cr = {};
        if (GetClientRect(hwnd, &cr) && cr.right > 0 && cr.bottom > 0) {
            const float nx = float(pt.x) / float(cr.right);
            const float ny = float(pt.y) / float(cr.bottom);
            hovered = (nx >= 0.f && nx <= 1.f && ny >= (1.f - toolbarHoverZone) && ny <= 1.02f);
        } else if (vpW > 0.f && vpH > 0.f) {
            const float nx = float(pt.x) / vpW;
            const float ny = float(pt.y) / vpH;
            hovered = (nx >= 0.f && nx <= 1.f && ny >= (1.f - toolbarHoverZone) && ny <= 1.02f);
        }
    }

    const float target = hovered ? 1.0f : toolbarMinAlpha;
    if (currentAlpha < target) {
        currentAlpha = (std::min)(target, currentAlpha + dt / 0.15f);
    } else if (currentAlpha > target) {
        currentAlpha = (std::max)(target, currentAlpha - dt / 0.35f);
    }
    return currentAlpha;
}

static void ApplyAlpha(ui_defer::Held& h, float alpha) {
    const DWORD off = DiffuseOffset(h.fvf);
    const DWORD stride = ui_defer::FvfSize(h.fvf);
    if (!off || !stride || h.v.size() < size_t(stride) * h.count) return;
    for (DWORD i = 0; i < h.count; ++i) {
        unsigned char* c = h.v.data() + size_t(i) * stride + off; // B, G, R, A
        c[3] = static_cast<unsigned char>((std::min)(255.f, (std::max)(0.f, float(c[3]) * alpha + 0.5f)));
    }
    SetHeldRS(h.state, D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
    SetHeldRS(h.state, D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
    SetHeldRS(h.state, D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
    if (h.tex[0]) {
        SetHeldTSS(h.state, 0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        SetHeldTSS(h.state, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        SetHeldTSS(h.state, 0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    } else {
        SetHeldTSS(h.state, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
        SetHeldTSS(h.state, 0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    }
}

} // namespace toolbar_hide

// ---------------------------------------------------------------------------
// Frame-End UI Pass (called from ui_defer::Flush before replaying held draws)
// ---------------------------------------------------------------------------
static bool IsDarkQuadDraw(const ui_defer::Held& h, unsigned char minAlpha) {
    const DWORD off = DiffuseOffset(h.fvf);
    const DWORD stride = ui_defer::FvfSize(h.fvf);
    if (!off || !stride || !h.count || h.v.size() < size_t(stride) * h.count) return false;
    for (DWORD i = 0; i < h.count; ++i) {
        const unsigned char* c = h.v.data() + size_t(i) * stride + off; // B, G, R, A
        if (c[0] > 16 || c[1] > 16 || c[2] > 16 || c[3] < minAlpha) return false;
    }
    return true;
}

static bool IsSolidBlackDraw(const ui_defer::Held& h) {
    return IsDarkQuadDraw(h, 200);
}

static bool IsGlyphQuadBatch(const ui_defer::Held& h) {
    if (h.caller != 0x0082A81Bu || !h.tex[0]) return false;
    if (h.count < 4 || (h.count % 4) != 0) return false;
    if (h.idx.size() != size_t(h.count / 4) * 6) return false;
    DWORD alphaTest = 0;
    if (!GetHeldRS(h.state, D3DRENDERSTATE_ALPHATESTENABLE, alphaTest) || !alphaTest) return false;
    return true;
}

static void BeginFrame() {
    if (hiresCacheFrames) AgeHiresPages();
    label_rec::Reset();
    if (showAllLabels) {
        // [diagnostics] show_all_labels=1: the game's own "info over every villager" flag (game object pointer at
        // 0x00D0195C, flags +0x14 bit 0x200000). In 2001 the player toggles it with keyboard action 0x1C while the
        // Hand is over nothing (PCInput handler 0x0063F940); the villager label routine 0x0051B510 tests it.
        __try {
            const uintptr_t game = *reinterpret_cast<const volatile uintptr_t*>(0x00D0195Cu);
            if (game) *reinterpret_cast<volatile DWORD*>(game + 0x14) |= 0x00200000u;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
}

static void PrepareFlush(IDirect3DDevice7* device, std::vector<ui_defer::Held>& held) {
    static IDirect3DDevice7* lastDevice = nullptr;
    if (device != lastDevice) {
        font_upscale::ResetAll();
        text_snap::ResetAll();
        chrome_upscale::ResetAll();
        label_rec::Reset();
        lastDevice = device;
    }
    if (held.empty()) return;

    text_snap::Apply(device, held, [](const ui_defer::Held& h) {
        return hiresFonts && (IsGlyphQuadBatch(h) || h.labelPart == static_cast<unsigned char>(LabelPart::Glyph));
    });

    const bool anyFeature = (std::abs(tooltipScale - 1.0f) > 1e-3f) ||
                            (std::abs(subtitleScale - 1.0f) > 1e-3f) ||
                            (std::abs(hudScale - 1.0f) > 1e-3f) ||
                            hiresFonts || hiresChrome || toolbarAutohide ||
                            (std::abs(letterboxScale - 1.0f) > 1e-3f) ||
                            (subtitleMargin > 1e-3f);
    if (!anyFeature) return;

    float vpW = 0.f, vpH = 0.f;
    for (const auto& h : held) {
        if (h.state.vpOk && h.state.vp.dwWidth > 0 && h.state.vp.dwHeight > 0) {
            vpW = static_cast<float>(h.state.vp.dwWidth);
            vpH = static_cast<float>(h.state.vp.dwHeight);
            break;
        }
    }
    if (vpW <= 0.f || vpH <= 0.f) {
        D3DVIEWPORT7 vp = {};
        if (SUCCEEDED(device->GetViewport(&vp)) && vp.dwWidth > 0 && vp.dwHeight > 0) {
            vpW = static_cast<float>(vp.dwWidth);
            vpH = static_cast<float>(vp.dwHeight);
        }
    }
    if (vpW <= 0.f || vpH <= 0.f) return;

    const size_t n = held.size();
    struct DrawMeta {
        float x0 = 0.f, y0 = 0.f, x1 = 0.f, y1 = 0.f;
        bool hasBounds = false;
        bool isTopLetterbox = false;
        bool isBottomLetterbox = false;
        bool isSubtitleBar = false;
        bool isSubtitleBottom = false;
        bool isSubtitleTop = false;
        bool isToolbar = false;
        bool isCornerHud = false;
    };
    static std::vector<DrawMeta> meta;
    meta.assign(n, DrawMeta{});

    // Pass 1: Bounds, letterbox bars, and centered dialog detection (so interactive ESC dialogs stay 1:1).
    bool hasCenterDialog = false;
    float dlgX0 = 1e30f, dlgY0 = 1e30f, dlgX1 = -1e30f, dlgY1 = -1e30f;
    float origTopBarBottom = 0.f;
    bool hasTopBar = false;
    float origBottomBarTop = vpH;
    bool hasBottomBar = false;
    float subBarY0 = 1e30f, subBarY1 = -1e30f;   // [ui] subtitle_stack: the bottom dark subtitle band
    bool hasSubBar = false;

    for (size_t i = 0; i < n; ++i) {
        const auto& h = held[i];
        DrawMeta& m = meta[i];
        m.hasBounds = ComputeBoundsXY(h, m.x0, m.y0, m.x1, m.y1);
        if (!m.hasBounds || h.hud3dPreview) continue;
        const float w = m.x1 - m.x0;
        const float bh = m.y1 - m.y0;

        // Letterbox / subtitle backing bar detection: full-width dark quad at top or bottom edge.
        if (h.labelGroupId == 0 && !h.tex[0] && m.x0 <= 4.f && m.x1 >= vpW - 4.f &&
            bh >= 4.f && bh <= vpH * 0.35f) {
            if (IsSolidBlackDraw(h)) {
                if (m.y0 <= 2.f) {
                    m.isTopLetterbox = true;
                    hasTopBar = true;
                    origTopBarBottom = (std::max)(origTopBarBottom, m.y1);
                    continue;
                }
                if (m.y1 >= vpH - 2.f) {
                    m.isBottomLetterbox = true;
                    hasBottomBar = true;
                    origBottomBarTop = (std::min)(origBottomBarTop, m.y0);
                    continue;
                }
            } else if (IsDarkQuadDraw(h, 32) && (m.y0 >= vpH * 0.72f || m.y1 <= vpH * 0.25f)) {
                m.isSubtitleBar = true;
                if (m.y0 >= vpH * 0.5f) { hasSubBar = true; subBarY0 = (std::min)(subBarY0, m.y0); subBarY1 = (std::max)(subBarY1, m.y1); }
                continue;
            }
        }

        // Detect centered interactive ESC/Options dialog chrome (large mid-screen panel).
        if (h.labelGroupId == 0 && w >= vpW * 0.14f && w <= vpW * 0.85f &&
            bh >= vpH * 0.14f && bh <= vpH * 0.85f &&
            m.x0 < vpW * 0.55f && m.x1 > vpW * 0.45f &&
            m.y0 < vpH * 0.65f && m.y1 > vpH * 0.35f) {
            hasCenterDialog = true;
            dlgX0 = (std::min)(dlgX0, m.x0); dlgY0 = (std::min)(dlgY0, m.y0);
            dlgX1 = (std::max)(dlgX1, m.x1); dlgY1 = (std::max)(dlgY1, m.y1);
        }
    }

    auto insideDialog = [&](const DrawMeta& m) {
        return hasCenterDialog &&
            m.x0 >= dlgX0 - 8.f && m.x1 <= dlgX1 + 8.f &&
            m.y0 >= dlgY0 - 8.f && m.y1 <= dlgY1 + 8.f;
    };

    // Pass 2: Classify subtitles, F2 toolbar draws, corner HUD hints, and resolve 8x hi-res fonts.
    for (size_t i = 0; i < n; ++i) {
        auto& h = held[i];
        DrawMeta& m = meta[i];
        if (!m.hasBounds || m.isTopLetterbox || m.isBottomLetterbox || m.isSubtitleBar) continue;

        // [ui] hud_3d_preview_fix: 3D HUD preview meshes/particles (FUN_0068b7e0) only participate in
        // toolbar auto-hide when their projected vertical centre sits in the bottom toolbar zone.
        if (h.hud3dPreview) {
            if (HudPreviewCornerNow() && !insideDialog(m)) {   // [ui] hud_preview_corner: docked at a corner = corner HUD
                const float pw = m.x1 - m.x0, ph = m.y1 - m.y0;
                const bool nearLeft = m.x0 <= vpW * 0.06f, nearRight = m.x1 >= vpW * 0.94f;
                const bool nearTop = m.y0 <= vpH * 0.08f, nearBottom = m.y1 >= vpH * 0.92f;
                if (pw <= vpW * 0.25f && ph <= vpH * 0.25f && (nearLeft || nearRight) && (nearTop || nearBottom)) {
                    if (std::abs(hudScale - 1.0f) > 1e-3f) m.isCornerHud = true;
                    const LONG nCorner = InterlockedIncrement(&hudPreviewCornerDraws);
                    if (LogFile && (nCorner == 1 || nCorner % 5000 == 0)) {
                        AcquireSRWLockExclusive(&LogLock);
                        fprintf(LogFile, "{\"event\":\"hud-preview-corner\",\"frame\":%ld,\"draws\":%ld,\"box\":[%.1f,%.1f,%.1f,%.1f],\"count\":%lu}\n",
                            Frames, nCorner, m.x0, m.y0, m.x1, m.y1, h.count);
                        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
                    }
                    continue;
                }
            }
            if (toolbarAutohide) {
                const float cy = 0.5f * (m.y0 + m.y1);
                if (cy >= vpH * 0.84f && !insideDialog(m)) m.isToolbar = true;
            }
            continue;
        }

        const bool glyphBatch = IsGlyphQuadBatch(h);

        // Tier 2A-dynamic: 8x runtime SDF font atlas upscaler for all text glyph batches.
        if (h.overrideTex0) {
            // text_snapshot gave this draw its own page
        } else if (hiresFonts && (glyphBatch || h.labelPart == static_cast<unsigned char>(LabelPart::Glyph))) {
            const LONGLONG r0 = text_snap::Now();
            if (IDirectDrawSurface7* hr = font_upscale::Resolve(device, h.tex[0])) {
                h.overrideTex0 = hr;
            }
            text_snap::resolveTicks += text_snap::Now() - r0;
        } else if (hiresChrome && h.tex[0]) {
            // Tier 2B + 2C: 2048x2048 4K 2D HUD / dialog chrome sheets for post-injectRTX overlays.
            if (IDirectDrawSurface7* hr = chrome_upscale::Resolve(device, h.tex[0])) {
                h.overrideTex0 = hr;
                SetHeldTSS(h.state, 0, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
                SetHeldTSS(h.state, 0, D3DTSS_MINFILTER, D3DTFN_LINEAR);
            }
        }

        if (h.labelGroupId != 0) continue;

        const float w = m.x1 - m.x0;
        const float bh = m.y1 - m.y0;

        // Subtitles: any 0x0082A81B glyph batch (including single-glyph font-page splits) in bottom/top bands.
        if (glyphBatch && h.count >= 4 && !insideDialog(m) && bh <= vpH * 0.18f) {
            const float cy = 0.5f * (m.y0 + m.y1);
            if (subtitleStack && hasSubBar && cy >= subBarY0 && cy <= subBarY1) {   // [ui] subtitle_stack (a)
                m.isSubtitleBottom = true;
                continue;
            }
            if (m.y0 >= vpH * 0.74f && m.y1 <= vpH + 2.f) {
                m.isSubtitleBottom = true;
                continue;
            }
            if (m.y0 >= -2.f && m.y1 <= vpH * 0.18f) {
                m.isSubtitleTop = true;
                continue;
            }
        }

        // Non-interactive corner HUD hints (e.g. mousehelp / corner prompt): small icon strictly docked at a corner.
        if (!insideDialog(m) && w <= vpW * 0.25f && bh <= vpH * 0.25f) {
            const bool nearLeft = m.x0 <= vpW * 0.06f;
            const bool nearRight = m.x1 >= vpW * 0.94f;
            const bool nearTop = m.y0 <= vpH * 0.08f;
            const bool nearBottom = m.y1 >= vpH * 0.92f;
            if ((nearLeft || nearRight) && (nearTop || nearBottom)) {
                if (std::abs(hudScale - 1.0f) > 1e-3f) m.isCornerHud = true;
                continue;
            }
        }

        // Bottom toolbar: strictly bottom band (y >= 0.84 * vpH), not label/subtitle/bar/corner-HUD/dialog.
        if (m.y0 >= vpH * 0.84f && m.y1 <= vpH + 2.f && w < vpW * 0.70f && !glyphBatch && !insideDialog(m)) {
            m.isToolbar = true;
            continue;
        }
    }

    // Pass 3: Tier 3D — Scale cutscene letterbox bars and stretch full-width cutscene fade quads to meet them.
    float newTopBarBottom = origTopBarBottom;
    float newBottomBarTop = origBottomBarTop;
    if (std::abs(letterboxScale - 1.0f) > 1e-3f) {
        for (size_t i = 0; i < n; ++i) {
            if (meta[i].isTopLetterbox) {
                TransformVerticesXY(held[i], 0.f, 0.f, 1.f, letterboxScale, 0.f, 0.f);
                InterlockedIncrement(&scaledLetterbox);
            } else if (meta[i].isBottomLetterbox) {
                TransformVerticesXY(held[i], 0.f, vpH, 1.f, letterboxScale, 0.f, 0.f);
                InterlockedIncrement(&scaledLetterbox);
            }
        }
        if (hasTopBar) {
            newTopBarBottom = origTopBarBottom * letterboxScale;
        }
        if (hasBottomBar) {
            newBottomBarTop = vpH - (vpH - origBottomBarTop) * letterboxScale;
        }
        if (hasTopBar || hasBottomBar) {
            for (size_t i = 0; i < n; ++i) {
                const auto& h = held[i];
                const auto& m = meta[i];
                if (h.labelGroupId != 0 || h.tex[0] || !m.hasBounds ||
                    m.isTopLetterbox || m.isBottomLetterbox || m.isSubtitleBar) {
                    continue;
                }
                if (m.x0 > 4.f || m.x1 < vpW - 4.f || (m.y1 - m.y0) <= 16.f) continue;
                const bool matchTop = hasTopBar && std::abs(m.y0 - origTopBarBottom) <= 8.f;
                const bool matchBot = hasBottomBar && std::abs(m.y1 - origBottomBarTop) <= 8.f;
                if (!matchTop && !matchBot) continue;
                const float targetY0 = matchTop ? newTopBarBottom : m.y0;
                const float targetY1 = matchBot ? newBottomBarTop : m.y1;
                if (targetY1 <= targetY0) continue;
                const float sy = (targetY1 - targetY0) / (m.y1 - m.y0);
                TransformVerticesXY(held[i], 0.f, m.y0, 1.f, sy, 0.f, targetY0 - m.y0);
                InterlockedIncrement(&scaledLetterbox);
            }
        }
    }

    // Pass 4: Tier 1C + 3A — Scale hover-label groups around their arrow tip anchor.
    if (std::abs(tooltipScale - 1.0f) > 1e-3f) {
        struct GroupInfo {
            unsigned int id = 0;
            float gx0 = 1e30f, gy0 = 1e30f, gx1 = -1e30f, gy1 = -1e30f;
            float ax = 0.f, ay = 0.f;
            bool hasTip = false, hasBacking = false;
        };
        static std::vector<GroupInfo> groups;
        groups.clear();

        auto findOrAdd = [&](unsigned int id) -> GroupInfo& {
            for (auto& g : groups) if (g.id == id) return g;
            groups.push_back(GroupInfo{id});
            return groups.back();
        };

        for (size_t i = 0; i < n; ++i) {
            const auto& h = held[i];
            const auto& m = meta[i];
            if (!h.labelGroupId || !m.hasBounds) continue;
            GroupInfo& g = findOrAdd(h.labelGroupId);
            g.gx0 = (std::min)(g.gx0, m.x0); g.gy0 = (std::min)(g.gy0, m.y0);
            g.gx1 = (std::max)(g.gx1, m.x1); g.gy1 = (std::max)(g.gy1, m.y1);
            if (h.labelPart == static_cast<unsigned char>(LabelPart::Tip)) {
                g.ax = 0.5f * (m.x0 + m.x1);
                g.ay = m.y1;
                g.hasTip = true;
            } else if (!g.hasTip && h.labelPart == static_cast<unsigned char>(LabelPart::Backing)) {
                g.ax = 0.5f * (m.x0 + m.x1);
                g.ay = m.y1;
                g.hasBacking = true;
            }
        }

        for (auto& g : groups) {
            if (!g.hasTip && !g.hasBacking) {
                g.ax = 0.5f * (g.gx0 + g.gx1);
                g.ay = g.gy1;
            }
            const float sx0 = g.ax + (g.gx0 - g.ax) * tooltipScale;
            const float sx1 = g.ax + (g.gx1 - g.ax) * tooltipScale;
            const float sy0 = g.ay + (g.gy0 - g.ay) * tooltipScale;
            const float sy1 = g.ay + (g.gy1 - g.ay) * tooltipScale;
            float dx = 0.f, dy = 0.f;
            if (sx0 < 8.f) dx = 8.f - sx0;
            else if (sx1 > vpW - 8.f) dx = (vpW - 8.f) - sx1;
            if (sy0 < 8.f) dy = 8.f - sy0;
            else if (sy1 > vpH - 8.f) dy = (vpH - 8.f) - sy1;

            for (size_t i = 0; i < n; ++i) {
                if (held[i].labelGroupId == g.id) {
                    TransformVerticesXY(held[i], g.ax, g.ay, tooltipScale, tooltipScale, dx, dy);
                }
            }
            InterlockedIncrement(&scaledLabels);
        }
    }

    // Pass 5: Tier 1C + 3A + 3D — Scale subtitles around center & baseline with safe-zone margin.
    if (std::abs(subtitleScale - 1.0f) > 1e-3f || subtitleMargin > 1e-3f ||
        (hasBottomBar && std::abs(letterboxScale - 1.0f) > 1e-3f)) {
        auto scaleSubtitleBand = [&](bool bottom) {
            float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
            bool any = false;
            for (size_t i = 0; i < n; ++i) {
                const bool match = bottom ? meta[i].isSubtitleBottom : meta[i].isSubtitleTop;
                if (!match) continue;
                bx0 = (std::min)(bx0, meta[i].x0); by0 = (std::min)(by0, meta[i].y0);
                bx1 = (std::max)(bx1, meta[i].x1); by1 = (std::max)(by1, meta[i].y1);
                any = true;
            }
            if (!any || bx1 <= bx0 || by1 <= by0) return;

            const float bw = bx1 - bx0;
            float effScale = subtitleScale;
            if (subtitleMargin > 1e-3f) {
                const float maxW = vpW * (1.f - 2.f * subtitleMargin);
                if (maxW > 32.f && bw * effScale > maxW) {
                    effScale = (std::max)(0.5f, maxW / bw);
                }
            }

            const float ax = 0.5f * (bx0 + bx1);
            const float ay = bottom ? by1 : by0;
            const float sx0 = ax + (bx0 - ax) * effScale;
            const float sx1 = ax + (bx1 - ax) * effScale;
            const float sy0 = ay + (by0 - ay) * effScale;
            const float sy1 = ay + (by1 - ay) * effScale;

            const float leftLimit = (std::max)(8.f, vpW * subtitleMargin);
            const float rightLimit = (std::min)(vpW - 8.f, vpW * (1.f - subtitleMargin));
            float dx = 0.f, dy = 0.f;
            if (sx0 < leftLimit) dx = leftLimit - sx0;
            else if (sx1 > rightLimit) dx = rightLimit - sx1;

            if (bottom && hasBottomBar && std::abs(letterboxScale - 1.0f) > 1e-3f) {
                // Keep bottom subtitles neatly above/within the slimmer letterbox bar.
                const float targetBottom = (std::min)(vpH - 12.f, newBottomBarTop - 10.f);
                if (sy1 > targetBottom && (targetBottom - (sy1 - sy0)) >= vpH * 0.65f) {
                    dy = targetBottom - sy1;
                }
            }
            if (sy0 + dy < 8.f) dy = 8.f - sy0;
            else if (sy1 + dy > vpH - 8.f) dy = (vpH - 8.f) - sy1;

            if (subtitleStack && bottom) {
                // [ui] subtitle_stack (b): lines = glyph batches overlapping vertically and close horizontally; each line
                // scaled about its own centre x (or its outer edge when it lies wholly on one side), all about the stack
                // bottom ay; (c) the band about its bottom by the same factor.
                static std::vector<int> lineOf;
                struct Line { float x0, y0, x1, y1; };
                static std::vector<Line> lines;
                lineOf.assign(n, -1); lines.clear();
                for (size_t i = 0; i < n; ++i) {
                    if (!meta[i].isSubtitleBottom) continue;
                    const DrawMeta& m = meta[i];
                    int found = -1;
                    for (size_t k = 0; k < lines.size() && found < 0; ++k) {
                        const Line& L = lines[k];
                        const float ov = (std::min)(L.y1, m.y1) - (std::max)(L.y0, m.y0);
                        const float hgt = (std::min)(L.y1 - L.y0, m.y1 - m.y0);
                        const float gap = (std::max)(L.x0, m.x0) - (std::min)(L.x1, m.x1);
                        if (hgt > 0.f && ov >= 0.5f * hgt && gap <= 2.f * hgt) found = static_cast<int>(k);
                    }
                    if (found < 0) { lines.push_back(Line{m.x0, m.y0, m.x1, m.y1}); found = static_cast<int>(lines.size()) - 1; }
                    else { Line& L = lines[found]; L.x0 = (std::min)(L.x0, m.x0); L.y0 = (std::min)(L.y0, m.y0); L.x1 = (std::max)(L.x1, m.x1); L.y1 = (std::max)(L.y1, m.y1); }
                    lineOf[i] = found;
                }
                const float sdy = (bottom && hasBottomBar && std::abs(letterboxScale - 1.0f) > 1e-3f) ? dy : 0.f;
                effScale = subtitleScale;   // the margin limits the widest line, not the band's union (prompt included)
                if (subtitleMargin > 1e-3f) {
                    float widest = 0.f;
                    for (const Line& L : lines) widest = (std::max)(widest, L.x1 - L.x0);
                    const float maxW = vpW * (1.f - 2.f * subtitleMargin);
                    if (maxW > 32.f && widest * effScale > maxW) effScale = (std::max)(0.5f, maxW / widest);
                }
                for (size_t i = 0; i < n; ++i) {
                    if (lineOf[i] < 0) continue;
                    const Line& L = lines[lineOf[i]];
                    const float mid = 0.5f * vpW;
                    float lx = 0.5f * (L.x0 + L.x1);
                    if (L.x1 < mid) lx = L.x0; else if (L.x0 > mid) lx = L.x1;
                    float ldx = 0.f;
                    const float nx0 = lx + (L.x0 - lx) * effScale, nx1 = lx + (L.x1 - lx) * effScale;
                    if (nx0 < 8.f) ldx = 8.f - nx0; else if (nx1 > vpW - 8.f) ldx = (vpW - 8.f) - nx1;
                    TransformVerticesXY(held[i], lx, ay, effScale, effScale, ldx, sdy);
                }
                if (hasSubBar) {   // (c) the band's top raised (about its bottom) only as far as the scaled stack needs
                    float stackTop = 1e30f;
                    for (const Line& L : lines) stackTop = (std::min)(stackTop, ay + (L.y0 - ay) * effScale + sdy);
                    const float want = stackTop - 0.1f * (subBarY1 - subBarY0);
                    if (want < subBarY0)
                        for (size_t i = 0; i < n; ++i)
                            if (meta[i].isSubtitleBar && meta[i].y0 >= vpH * 0.5f && meta[i].y1 > want && meta[i].y1 > meta[i].y0)
                                TransformVerticesXY(held[i], 0.f, meta[i].y1, 1.f, (meta[i].y1 - want) / (meta[i].y1 - meta[i].y0), 0.f, 0.f);
                }
                InterlockedIncrement(&scaledSubtitles);
                return;
            }
            for (size_t i = 0; i < n; ++i) {
                const bool match = bottom ? meta[i].isSubtitleBottom : meta[i].isSubtitleTop;
                if (!match) continue;
                TransformVerticesXY(held[i], ax, ay, effScale, effScale, dx, dy);
            }
            InterlockedIncrement(&scaledSubtitles);
        };
        scaleSubtitleBand(true);
        scaleSubtitleBand(false);
    }

    // Pass 6: Tier 1C + 3A — Scale non-interactive corner HUD hints around their nearest corner.
    if (std::abs(hudScale - 1.0f) > 1e-3f) {
        for (size_t i = 0; i < n; ++i) {
            if (!meta[i].isCornerHud) continue;
            const auto& m = meta[i];
            const float cx = 0.5f * (m.x0 + m.x1);
            const float cy = 0.5f * (m.y0 + m.y1);
            const float ax = (cx < vpW * 0.5f) ? 0.f : vpW;
            const float ay = (cy < vpH * 0.5f) ? 0.f : vpH;
            const float sx0 = ax + (m.x0 - ax) * hudScale;
            const float sx1 = ax + (m.x1 - ax) * hudScale;
            const float sy0 = ay + (m.y0 - ay) * hudScale;
            const float sy1 = ay + (m.y1 - ay) * hudScale;
            float dx = 0.f, dy = 0.f;
            if (sx0 < 4.f) dx = 4.f - sx0;
            else if (sx1 > vpW - 4.f) dx = (vpW - 4.f) - sx1;
            if (sy0 < 4.f) dy = 4.f - sy0;
            else if (sy1 > vpH - 4.f) dy = (vpH - 4.f) - sy1;
            TransformVerticesXY(held[i], ax, ay, hudScale, hudScale, dx, dy);
            InterlockedIncrement(&scaledHud);
        }
    }

    // Pass 7: Tier 3C — Smooth cursor-proximity auto-hide for bottom F2 toolbar.
    if (toolbarAutohide) {
        const float alpha = toolbar_hide::UpdateAlpha(vpW, vpH);
        for (size_t i = 0; i < n; ++i) {
            if (!meta[i].isToolbar) continue;
            if (alpha <= 0.01f) {
                held[i].skip = true;
                InterlockedIncrement(&hiddenToolbarDraws);
            } else if (alpha < 0.995f) {
                toolbar_hide::ApplyAlpha(held[i], alpha);
            }
        }
    }
    if (hudPreviewLog && LogFile) {   // [ui] hud_preview_log (diagnostic)
        const float alphaNow = toolbar_hide::currentAlpha;
        for (size_t i = 0; i < n; ++i) {
            if (!held[i].hud3dPreview && !held[i].hudButton) continue;
            const auto& m = meta[i];
            float x0 = 0.f, y0 = 0.f, x1 = 0.f, y1 = 0.f;
            ComputeBoundsXY(held[i], x0, y0, x1, y1);
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"hud-preview-class\",\"camera\":%ld,\"kind\":\"%s\",\"count\":%lu,\"box\":[%.1f,%.1f,%.1f,%.1f],\"drawn_box\":[%.1f,%.1f,%.1f,%.1f],\"corner\":%d,\"toolbar\":%d,\"skip\":%d,\"toolbar_alpha\":%.2f}\n",
                bw_capture::CameraFrameNow(), held[i].hud3dPreview ? "preview" : "button", held[i].count, m.x0, m.y0, m.x1, m.y1, x0, y0, x1, y1,
                m.isCornerHud ? 1 : 0, m.isToolbar ? 1 : 0, held[i].skip ? 1 : 0, alphaNow);
            ReleaseSRWLockExclusive(&LogLock);
        }
    }
}

} // namespace ui_remaster
