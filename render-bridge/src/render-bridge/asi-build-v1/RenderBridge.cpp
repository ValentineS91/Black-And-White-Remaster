// Direct3D 7 presentation, rendering and asset replacement bridge.
#define DIRECT3D_VERSION 0x0700
#include <windows.h>
#include "SignatureCheck.h"
#include <commctrl.h>
#pragma comment(lib, "comctl32.lib")
#include <bcrypt.h>
#include <d3d.h>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cmath>
#include <share.h>
#include <intrin.h>
#include "CreatureBlend.h"
#include "SkinnedCheck.h"
#include "RenderBridgeDevice7ComposeV1.h"
#include "CombinedNativePinsV1.h"
#include "AddressSpaceV1.h"
#include "SafeReadV1.h"
extern "C" const char* BWSaveRootSummary();
#include "CanonicalInlandTerrainDataV1.h"
#include "CanonicalInlandBlock16DryDataV1.h"
#include "CanonicalInlandBlock15PairPayloadV2.h"
#include "CanonicalInlandPayloadV2.h"
#include "CanonicalInlandBlock63PacketV1.h"
#include "SharedSlopeFieldV1.h"
#include "CanonicalInlandBlock64AtlasV1.h"
#include "CanonicalInlandBlock64FallbackV1.h"
#include "CanonicalInlandBlock64FogV2.h"

using InlandTerrainTile = bw_canonical_inland_terrain_data_v1::Tile;
struct InlandTerrainDraw {
    const InlandTerrainTile* tile;
    DWORD nativeBlock;
    bool reverseWinding;
    DWORD drawBlock = 0, pageMode = 0, pairPass = 0;
};
namespace native_terrain_primary_v1 {
struct Context;
static bool ReadCanonicalNative(std::uintptr_t address, void* output, unsigned bytes) noexcept;
}
#ifdef BW_WORLD_ADAPTER
#include <algorithm>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <array>
#include "../../../tools/diagnostics/WorldVertexMath.h"
#endif

static const char* Expected = bw_live_metadata::CombinedNativeImageSHA256;
static FILE* LogFile;
static SRWLOCK LogLock = SRWLOCK_INIT;
using bw_generation_device7_v1::Device7Table;
static Device7Table OriginalTable = {};
// Set to the actual sealed combined table before the host's sole publication.
static void* const* TraceTable;
static Device7Table BridgeComposedTable = {};
static IDirect3DDevice7* BridgeComposedDevice;
enum class BridgeComposePhase { Initial, Configuring, Configured, Composed, Armed, Published };
static BridgeComposePhase BridgePhase = BridgeComposePhase::Initial;
static volatile LONG Frames, IndexedCalls, PrimitiveCalls, Samples;
static volatile LONG AdaptedCalls, AdaptedUiCalls, StridedCalls, VertexBufferCalls;
static volatile LONG Formats[4096];
static volatile LONG WorldSamples[4096];
static volatile LONG AdaptedFormats[4096];
static volatile LONG PanelSignatures[64];
static bool EnableOrthographicUi=false;
static bool EnableInlandBlock64Fallback=false;
static bool EnableCpuProjection=false;
static bool EnableDrawSamples=false;
static volatile LONG NonstandardSamples;
using BeginFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*);
using TransformFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,D3DTRANSFORMSTATETYPE,D3DMATRIX*);
using SetRenderStateFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,D3DRENDERSTATETYPE,DWORD);
using BeginStateBlockFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*);
using EndStateBlockFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,LPDWORD);
using ApplyStateBlockFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,DWORD);
using PrimitiveFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,D3DPRIMITIVETYPE,DWORD,void*,DWORD,DWORD);
using IndexedFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,D3DPRIMITIVETYPE,DWORD,void*,DWORD,WORD*,DWORD,DWORD);
using StridedFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,D3DPRIMITIVETYPE,DWORD,D3DDRAWPRIMITIVESTRIDEDDATA*,DWORD,DWORD);
using IndexedStridedFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,D3DPRIMITIVETYPE,DWORD,D3DDRAWPRIMITIVESTRIDEDDATA*,DWORD,WORD*,DWORD,DWORD);
using VbFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,D3DPRIMITIVETYPE,IDirect3DVertexBuffer7*,DWORD,DWORD,DWORD);
using IndexedVbFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,D3DPRIMITIVETYPE,IDirect3DVertexBuffer7*,DWORD,DWORD,WORD*,DWORD,DWORD);

// Shadow cache for D3D7 transforms (WORLD/VIEW/PROJECTION) and render states (< 256).
// Kept coherent by vtable hooks on SetTransform [11], MultiplyTransform [14],
// SetRenderState [20], BeginStateBlock [22], EndStateBlock [23], ApplyStateBlock [39],
// and invalidated at BeginScene [5]. Viewport is intentionally not cached because
// SetRenderTarget [8] (metadata host slot) resets it implicitly.
namespace device_state_cache {
static constexpr DWORD kMaxRs = 256;
static thread_local IDirect3DDevice7* cachedDevice = nullptr;
static thread_local bool recordingStateBlock = false;
static thread_local D3DMATRIX transforms[3] = {};
static thread_local bool transformValid[3] = {};
static thread_local DWORD rsValue[kMaxRs] = {};
static thread_local bool rsValid[kMaxRs] = {};

static inline int TransformSlot(D3DTRANSFORMSTATETYPE state) noexcept {
    if (state == D3DTRANSFORMSTATE_WORLD) return 0;
    if (state == D3DTRANSFORMSTATE_VIEW) return 1;
    if (state == D3DTRANSFORMSTATE_PROJECTION) return 2;
    return -1;
}
static inline void Invalidate() noexcept {
    transformValid[0] = transformValid[1] = transformValid[2] = false;
    memset(rsValid, 0, sizeof(rsValid));
}
static inline void EnsureDevice(IDirect3DDevice7* d) noexcept {
    if (d != cachedDevice) {
        cachedDevice = d;
        recordingStateBlock = false;
        Invalidate();
    }
}
static inline void NoteTransform(IDirect3DDevice7* d, D3DTRANSFORMSTATETYPE state, const D3DMATRIX& m) noexcept {
    if (recordingStateBlock) return;
    EnsureDevice(d);
    const int slot = TransformSlot(state);
    if (slot >= 0) { transforms[slot] = m; transformValid[slot] = true; }
}
static inline void InvalidateTransform(IDirect3DDevice7* d, D3DTRANSFORMSTATETYPE state) noexcept {
    if (recordingStateBlock) return;
    EnsureDevice(d);
    const int slot = TransformSlot(state);
    if (slot >= 0) transformValid[slot] = false;
}
static inline void NoteRenderState(IDirect3DDevice7* d, D3DRENDERSTATETYPE state, DWORD value) noexcept {
    if (recordingStateBlock) return;
    EnsureDevice(d);
    const DWORD idx = static_cast<DWORD>(state);
    if (idx < kMaxRs) { rsValue[idx] = value; rsValid[idx] = true; }
}
static inline HRESULT GetTransform(IDirect3DDevice7* d, D3DTRANSFORMSTATETYPE state, D3DMATRIX* out) {
    const int slot = TransformSlot(state);
    if (slot >= 0 && d == cachedDevice && transformValid[slot]) {
        *out = transforms[slot];
        return D3D_OK;
    }
    const HRESULT hr = d->GetTransform(state, out);
    if (SUCCEEDED(hr) && slot >= 0 && !recordingStateBlock) {
        EnsureDevice(d);
        transforms[slot] = *out;
        transformValid[slot] = true;
    }
    return hr;
}
static inline HRESULT GetRenderState(IDirect3DDevice7* d, D3DRENDERSTATETYPE state, DWORD* out) {
    const DWORD idx = static_cast<DWORD>(state);
    if (idx < kMaxRs && d == cachedDevice && rsValid[idx]) {
        *out = rsValue[idx];
        return D3D_OK;
    }
    const HRESULT hr = d->GetRenderState(state, out);
    if (SUCCEEDED(hr) && idx < kMaxRs && !recordingStateBlock) {
        EnsureDevice(d);
        rsValue[idx] = *out;
        rsValid[idx] = true;
    }
    return hr;
}
} // namespace device_state_cache
#include "PerfSections.inc"
struct TLVertex { float x,y,z,rhw; DWORD diffuse,specular; float u,v; };
static inline bool StackReadDword(const void* returnSlot, size_t byteOffset, DWORD& out) {
    const uintptr_t anchor = reinterpret_cast<uintptr_t>(returnSlot);
    if (!anchor || (anchor & 3u) != 0 || anchor > UINTPTR_MAX - byteOffset - sizeof(DWORD)) return false;
    const NT_TIB* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    const uintptr_t limit = reinterpret_cast<uintptr_t>(tib->StackLimit);
    const uintptr_t base = reinterpret_cast<uintptr_t>(tib->StackBase);
    const uintptr_t addr = anchor + byteOffset;
    if (addr < limit || addr + sizeof(DWORD) > base) return false;
    out = *reinterpret_cast<const DWORD*>(addr);
    return true;
}
static inline size_t StackAvailableDwords(const void* returnSlot, size_t maxDwords) {
    const uintptr_t anchor = reinterpret_cast<uintptr_t>(returnSlot);
    if (!anchor || (anchor & 3u) != 0) return 0;
    const NT_TIB* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    const uintptr_t limit = reinterpret_cast<uintptr_t>(tib->StackLimit);
    const uintptr_t base = reinterpret_cast<uintptr_t>(tib->StackBase);
    if (anchor < limit || anchor >= base) return 0;
    const size_t avail = (base - anchor) / sizeof(DWORD);
    return avail < maxDwords ? avail : maxDwords;
}

// The game's sea-reflection pass (runblack 1.42, LandscapeRender 0x5E42E0):
// the land is drawn a second time into the main target with the height scale
// [0xC3720C] negated and [0xFA92DC] = 1 for the whole pass (0x7FF4F0). The
// view matrix is not mirrored, so a determinant test cannot see it. Remix
// makes real reflections, so these draws are not submitted. render-bridge.ini
// [reflection] keep=1 submits them as before.
// [0xFA2774] is not a pass flag: SkyRender sets it to 1 for the moon halo's
// mirrored second draw at night and never clears it, so after the first game
// night every landscape and object draw counted as "reflection" and the whole
// land vanished (seen 16 Nov 2026 after a clock sweep through midnight). The
// mirrored moon halo is recognised by its call site instead (sky_time::Classify).
namespace reflection_pass {
static bool keep = false;
static volatile LONG skipped = 0;
static bool LandActive() { return *reinterpret_cast<const volatile DWORD*>(0x00fa92dc) != 0; }
static bool Active() { return LandActive(); }
} // namespace reflection_pass

// Inside the temple ([interior] plain=1, 22 Nov 2026). The game's view mode
// [GGame+0x205A28] ([0xD0195C]) is 0 in the world; GGame::EnterCitadel
// 0x553E10 sets 1 (leaving: 0x553A70 / 0x553A10 clear it), and the world
// draw 0x54DA80 then draws the temple rooms (0x794370, 0x793EE0) and the
// map table's landscape (0x5E2160 with [0xFA2760] = 1) instead of the land,
// sea and sky (2 is another non-world mode: 0x553A60). Indoors none of the
// outdoor machinery applies: the bridge's sea plane and seabed, terrain
// marking and mesh, sky classification and dome scaling, the influence-ring
// lift, forests, fire lights, the background (beyond 6000) test and the own
// sun light are all for the island, and they turned the room into the sea and
// sky (walls classed as background/sky, the map table's island redrawn as the
// world mesh). With plain=1 every draw indoors is converted as an ordinary
// draw (objects still whole unless [interior] objects=0), the game's own
// lights reach Remix as set, and the own sun is sent dark with the sky state
// at "day" (no dusk grade). 0 = the outdoor treatment everywhere (old).
namespace interior {
static bool plain = false;     // [interior] plain
static bool objects = true;    // [interior] objects: game objects whole indoors too
// [interior] lightmaps=0: the rooms are drawn twice, the second pass a lightmap multiplied over
// the first (SRCBLEND DESTCOLOR, DESTBLEND SRCCOLOR: 2x modulate, renderer parent 0x858765);
// Remix took that pass as a translucent layer over every wall (ghosted, see-through rooms).
// Left out, Remix lights the rooms itself. 1 = drawn (old).
static bool lightmaps = true;
// [interior] glow_blended=1: alpha-blended draws whose vertex alpha is one constant below 250
// (the light shafts, glass glows: unlit in the game) go to Remix additive, which it shades as
// emissive, instead of a lit translucent surface (black-and-white cut-out shapes). 0 = as drawn.
static bool glowBlended = false;
// [interior] cut_fades=1: alpha-blended draws whose vertex alpha runs from 0 to 255 (the map
// table's island fading into its sea) are submitted opaque with an alpha test at half, so the
// island is a solid, lit surface. 0 = blended (old).
static bool cutFades = false;
// [interior] flame_lights=N: indoors, the flame sprites (renderer 0x840C5C, additive: chandelier
// candles, torches) become up to N warm point lights as fires do outdoors at night ([sky]
// fire_*), at full strength. 0 = none.
static int flameLights = 0;
// [interior] state_mark=1 (24 Nov 2026): indoors the sky-state light carries specular red 1, so the
// renderer knows it is inside (rtx.bwInteriorSkyLight / bwInteriorGrade: no outdoor sky light,
// grades or sun-based exposure in the rooms). 0 = no mark (old).
static bool stateMark = false;
// [interior] glow_scale=F (24 Nov 2026, with glow_blended): the glow draws' vertex colour scaled by
// their constant alpha x F while they go to Remix additive (the game blends them at that alpha;
// drawn additive at full colour, the light shafts flooded the main room in a yellow-white blaze).
// The game's vertices are put back after the draw. 1 = colour as drawn (old).
static float glowScale = 1.f;
// The candle-lit look (27 Nov 2026). Every key defaults to the old behaviour; [interior_alt] holds
// the same keys for the capture camera frames named by [interior] alt_camera=A-B,... (one launch
// shows both). Keys:
//   glow_mark=1      the glow draws (glow_blended's constant-alpha shafts and glass) keep the game's
//                    alpha blend and carry texture factor 0xFFFEFDF7, which the renderer shades with
//                    emission rtx.bwCloudEmissive x their colour (the outdoor cloud mark, unused while
//                    [sky] cloud_mark=0); additive emissive blending under Remix's weighted OIT made
//                    them lit, half-opaque pastel solids ("glassy"). 0 = additive (old).
//   glow_alpha=F     with glow_mark: their vertex alpha x F (how much they hide what is behind them).
//   glow_varying=1   blended draws whose vertex alpha varies but never reaches 250 (the main room's pink,
//                    cyan and green light shafts, if their alpha varies, e.g. 96..157: glow_blended's constant-alpha rule missed
//                    them and they reached Remix as lit translucent surfaces) are glows too. 0 = old.
//   glow_textured=1  the room renderer's (0x82A8D9) alpha-blended draws at full vertex alpha, whose texture
//                    alpha carries the shape (census, launch i5: the alcoves' pink, cyan and green light shafts)
//                    are glows too (glow_mark, glow_alpha apply), and the glow lights come from them only. 0 = old.
//   glow_lights=N    a coloured point light (the draw's mean vertex colour) at each glow draw's centre,
//                    merged within glow_merge units, N at most; brightness by glow_range (Remix sizes a
//                    converted light by its range). 0 = none (old).
//   glow_range=R, glow_merge=M, glow_lift=L (light moved down by L units from the draw's centre)
//   flame_range=R    range of the flame lights indoors (their brightness); 0 = [sky] fire_range (old).
//   flame_colour=r,g,b colour of the flame lights indoors; empty = [sky] fire_colour (old).
//   directional=0    the game's own directional lights indoors go to Remix dark (Remix gives a
//                    converted directional light a fixed intensity whatever its colour: an even
//                    flood over every wall). 1 = as set by the game (old). Applied when the game sets them.
struct Look {
    bool glowMark = false, glowVarying = false, glowTextured = false; float glowAlpha = 1.f;
    int glowLights = 0; float glowRange = 20.f, glowMerge = 12.f, glowLift = 0.f;
    float flameRange = 0.f; float flameColour[3] = {-1.f, -1.f, -1.f};
    bool directional = true;
    // 28 Nov 2026 (InteriorLook.inc): light shafts, lightmap shading, glass.
    bool shaftMark = false, additiveAlpha = false; float shaftAlpha = 1.f, shaftFade = 1.f, shaftChroma = 0.25f, shaftMin = 0.15f;
    int shaftLights = 0; float shaftRange = 60.f, shaftSaturation = 0.f;
    bool lightmapMerge = false;
    bool glass = false, glassGlow = false;
    // 1 Dec 2026 (InteriorLook.inc "real light"): see the key list there.
    float skyFill = -1.f, exposureEv = NAN, tonemapShadows = NAN, flameRadius = 0.f;
    int glassLights = 0; float glassRange = 120.f, glassRadius = 8.f, glassCone = 110.f, glassMin = 40.f, glassTint = 0.5f;
    int lightmapLights = 0; float lightmapRange = 60.f, lightmapLift = 12.f, lightmapRadius = 6.f, lightmapThreshold = 0.3f, lightmapRelative = 2.5f, lightmapSpread = 0.5f;
    float gainRef = 0.f, gainPower = 1.f;
    // 2 Dec 2026 (InteriorLook.inc "real light 2"): see the key list there.
    float flamePool = 0.f, flameMin = 10.f, flameMinFrac = 0.f, flamePoolBase = .8f; int probeFrames = 90;
    float lightmapFloor = 0.f, lightmapMergeDist = 0.f; bool lightmapOcclusion = false;
    int figureLights = 0; float figureRange = 30.f, figureOffset = 1.5f, figureUp = .6f, figureRadius = .4f, figureProbe = 60.f;
    float glassDisk = 0.f, glassDiskLift = 0.f, glassEmissive = 0.f;
    bool mirrorLights = false; float figureMax = 30.f;
    // 3 Dec 2026 (InteriorLook.inc "advisors and dome"): see the key list there.
    int flameMax = -1; bool glassSun = false; float glassSunRange = 0.f;
    int lightBudget = 0;
    // 4 Dec 2026 (InteriorLook.inc "every light, and the rooms' own light lists"): see the key list there.
    int glwLights = 0; float glwGain = 1.f, glwMinReach = 10.f, glwRadius = 2.f, glwCover = 0.f, glwRoomGain = 0.f, glwFlameReach = 0.f, glwNearK = 0.f;
    bool glassTransmit = false; float figureSizeRef = 0.f; bool figureRoomGain = true;
    float figureTexPower = 0.f;   // [interior] figure_tex_power (6 Dec 2026): see the key list in InteriorLook.inc
    bool figureMatte = false;     // [interior] figure_matte (8 Dec 2026): see the key list in InteriorLook.inc
    float glassColour[3] = {1.f, 1.f, 1.f};   // [interior] glass_colour (9 Dec 2026): RGB tint multiplier on opaque dome glass vertices
    float figureAdapt = 0.f;      // [interior] figure_adapt (9 Dec 2026): attenuate advisor figure_lights by existing local room/table/shaft irradiance
    float roomWholeGain = 1.f;    // [interior] room_whole_gain (9 Dec 2026): rangeScale multiplier when room_whole=1 (closed-shell bounce compensation)
    // 15 Dec 2026 (InteriorLook.inc "metal and island lights"): see the key list there.
    int metalLights = 0, metalProps = 2; float metalGap = .35f, metalHeight = .8f, metalSpread = .5f, metalRange = 3.f, metalRadius = .3f, metalMin = 4.f, metalMerge = 4.f, metalCover = 1.15f;
    float metalColour[3] = {1.f, .95f, .88f};
    int metalFillLights = 0; float metalFillRange = 1.f, metalFillRadius = 3.f, metalFillHeight = .75f, metalFillLow = -1.f, metalFillOut = 1.3f;
    int metalFillCount = 0; std::uint64_t metalFillTex[8] = {}; float metalFillGain[8] = {};   // [interior] metal_fill=texid:gain,...
    // 21 Nov 2026 (InteriorLook.inc "back-baked surfaces"): see the key list there.
    int backlitLights = 0; float backlitRange = 40.f, backlitLift = .75f, backlitRadius = 2.f, backlitMin = 1.5f, backlitMerge = 15.f, backlitCover = 0.f;
    bool backlitText = false, backlitDeficit = false; float backlitSoft = .75f, backlitTextMin = 1.5f;
    bool tableLight = false; float tableLightHeight = 1.f, tableLightRange = 2.f, tableLightRadius = 1.f, tableLightCover = 1.1f;
    float tableLightColour[3] = {1.f, .93f, .8f};
};
// [interior] light_budget (3 Dec 2026): the slots the bridge's lights may take indoors, shared out by priority. The
// device (D3D9 through the wrapper and the Remix bridge) keeps at most 8 lights enabled at once (MaxActiveLights 8,
// logged as light_slots.max_active) and silently drops an enable past that; Remix takes only the enabled lights at
// each draw. The bridge asked for up to 35 indoors (main room: 26 flames, 2 shafts, 12 lightmap lights, 2 advisor
// lights), so the flames, enabled first, held the slots and the advisors' lights (enabled last) never reached Remix:
// the advisors were lit only from behind (launch ad2: the same advisor lights with free slots light them).
static int budgetFigures = 0, budgetGlass = 0, budgetLeft = 1 << 20;   // last frame's demand / what is left after flames and glows
static volatile LONG fgDraws = 0, fgSkinned = 0;   // objects drawn after the depth-reset quad indoors (all / skinned)
// [interior] figure_lights (InteriorLook.inc): the world boxes of the skinned models drawn after the depth-reset quad
// indoors (the advisors), this frame and the last.
// game/tex (6 Dec 2026): the mean of the game's own TL colour over the model's vertices (its 2001 lighting) and the
// mean of its stage-0 texture (rgba), weighted by w (vertices); merged pieces average.
struct Figure { float lo[3], hi[3]; float game[3], tex[4], w; };
static std::vector<Figure> figuresNow, figuresLast;
static Look base, alt, alt2, alt3;
static const Look* look = &base;
static LONG altFrom[8] = {}, altTo[8] = {};
static int altCount = 0;
// [interior] alt2_camera / alt3_camera: the same for [interior_alt2] / [interior_alt3] (defaults from [interior]).
static LONG alt2From[8] = {}, alt2To[8] = {}, alt3From[8] = {}, alt3To[8] = {};
static int alt2Count = 0, alt3Count = 0;
static bool inside = false;    // this frame (set at BeginScene)
// [interior] light_gain_ref (InteriorLook.inc): the range of the bridge's lights indoors x this (the room's lightmap brightness).
static float rangeScale = 1.f;
static DWORD mode = 0;
static volatile LONG frames = 0;
// [interior] off_camera=A-B,C-D (diagnostic): plain is off during these capture camera frames
// (one launch shows the room both ways).
static LONG offFrom[8] = {}, offTo[8] = {};
static int offCount = 0;
static void BeginFrame(LONG frame);
static bool Inside() { return inside; }
// [interior] metal_lights / table_light (15 Dec 2026, InteriorLook.inc key list): world boxes of what those lights light.
// metalBoxes: each environment-mapped (chrome) primitive the [objects] reflect_whole route drew indoors, by primitive (the
// game's own marking of its polished metal: the statue and scales, the orrery's sun, planets and rings); tableLo/Hi: the map
// table's island as [interior] table_island drew it (its main matrix, not the pool's mirror image).
struct MetalBox { DWORD prim; float lo[3], hi[3]; LONG seen; std::uint64_t texKey; };   // texKey: its base texture's Remix key (stable per model)
static std::vector<MetalBox> metalBoxes;
static float tableLo[3] = {}, tableHi[3] = {}; static LONG tableSeen = -100000;
static float Det3(const D3DMATRIX& w) {
    return w._11 * (w._22 * w._33 - w._23 * w._32) - w._12 * (w._21 * w._33 - w._23 * w._31) + w._13 * (w._21 * w._32 - w._22 * w._31);
}
static void WorldBox(const D3DMATRIX& w, const float lo[3], const float hi[3], float outLo[3], float outHi[3]) {
    for (int j = 0; j < 3; ++j) { outLo[j] = 1e30f; outHi[j] = -1e30f; }
    for (int c = 0; c < 8; ++c) {
        const float x = (c & 1) ? hi[0] : lo[0], y = (c & 2) ? hi[1] : lo[1], z = (c & 4) ? hi[2] : lo[2];
        const float o[3] = {x * w._11 + y * w._21 + z * w._31 + w._41, x * w._12 + y * w._22 + z * w._32 + w._42, x * w._13 + y * w._23 + z * w._33 + w._43};
        for (int j = 0; j < 3; ++j) { outLo[j] = (std::min)(outLo[j], o[j]); outHi[j] = (std::max)(outHi[j], o[j]); }
    }
}
static void NoteMetal(DWORD prim, std::uint64_t tex, const D3DMATRIX& w, const float lo[3], const float hi[3]) {
    if (!(Det3(w) > 0.f)) return;   // a mirrored copy (a room drawn below a shiny floor)
    MetalBox b = {prim, {}, {}, Frames, tex};
    WorldBox(w, lo, hi, b.lo, b.hi);
    for (int j = 0; j < 3; ++j) if (!std::isfinite(b.lo[j]) || !std::isfinite(b.hi[j])) return;
    for (MetalBox& o : metalBoxes) if (o.prim == prim) { o = b; return; }
    if (metalBoxes.size() < 256) metalBoxes.push_back(b);
}
} // namespace interior

// [objects] foreground_scale=S (22 Nov 2026): the game ends the world with a depth-reset quad
// (DIP 0x82F617 from 0x826C90, called at 0x54E414 in the world draw 0x54DA80) and then draws
// the advisors (and other near-camera models) over everything. Remix has no depth reset, so they
// stood in the world and sank into hills and walls ("advisors vanish or half-vanish"). Draws
// after that quad are moved toward the camera by S (positions eye + S (p - eye)): the same image,
// but nearer than the scene. [objects] foreground_hand=1 includes the Hand. 0 = off (old).
// [effects] projected=0 (22 Nov 2026): the game projects a texture onto the landscape under the
// Hand (0x878350: the block's own flat grid vertices, UVs from the projector's frustum, one
// blended draw a frame, DIP parent 0x8786C0). Drawn on the game's flat triangles it crossed the
// bridge's smoother ground mesh, and Remix showed its glossy slivers as thin bright-blue lines
// and wedges round the cursor ("blue cracks"); the Hand already casts a real shadow. Left out.
// 1 = drawn (old).
static bool SafeCopy(void* out, const void* in, size_t bytes);
// [effects] projected_objects=0 (24 Nov 2026, engine agent "cut-away", launch cw1): the same projected texture (the
// Hand's 32 x 32 shadow blot, black with alpha <= 0.27) is also drawn over every object under the Hand: the object's
// own TL vertices again, two or more triangles covering the projector's frustum, alpha blended, DIP parent 0x85AA7A.
// In the 2001 raster it is a faint darkening (invisible at noon); Remix showed it as a dark crazed crack pattern over
// replaced walls and trees, and as a rectangular hole through the original walls (the redraw shares the wall's
// vertices). It was taken for a "cut-away round the Hand": the game cuts no hole (raster: solid wall, Hand drawn in
// front). Left out like the landscape copy; the Hand casts a real shadow. 1 = drawn (old).
// [effects] projected_vb=0 (18 Dec 2026, hand-marks agent, launches hm-b-base..): the same blot over objects the game draws
// from vertex buffers (houses, rocks and other hardware-T&L models): DrawIndexedPrimitiveVB (return 0x8847D3) with
// 0x85B6A4 at +0x28, a few of the object's own triangles, blended, no depth write, the 32 x 32 blot texture rebuilt each
// frame. projected_objects never saw these (it reads only the TL route). In Remix the 2001 triangles cut through the
// replacement model: pitch-black crooked lines, loops and blobs on the surface under the Hand, shaped by the replacement's
// relief (the user's "black marks below the Hand"). 1 = drawn (old).
namespace projected_texture {
static bool keep = true;
static bool keepObjects = true;
static bool keepVb = true;
static volatile LONG dropped = 0;
static volatile LONG droppedVb = 0;
static bool RecogniseVb(void* caller, const void* returnSlot);
static bool Recognise(void* caller, const void* returnSlot) {
    if (caller != reinterpret_cast<void*>(0x0082f919) || !returnSlot) return false;
    DWORD parent = 0;
    if (!StackReadDword(returnSlot, 0x30u, parent)) return false;
    return (!keep && parent == 0x008786c0u) || (!keepObjects && parent == 0x0085aa7au);
}
static bool RecogniseVb(void* caller, const void* returnSlot) {
    if (keepVb || caller != reinterpret_cast<void*>(0x008847d3) || !returnSlot) return false;
    DWORD parent = 0;
    return StackReadDword(returnSlot, 0x28u, parent) && parent == 0x0085b6a4u;
}
}
// [lod] (22 Nov 2026): the game's object detail bands and draw distance (0x815A70, vtable +0x100
// of the LH3D object classes; docs/PERF_THREADING_ANALYSIS_20261121.md section 3). Per object
// s = min(cap, (obj+0x10 + 1) x radius x factor); finest level below near x s, then mid x s,
// coarsest below far x s, faded out between far x s and fade_end x s, not drawn beyond. With the
// game's values (23.3, 66.7, 86.7, 173.3, cap 5, factor 0.5 from the LevelOfDetail setting) big
// buildings vanished beyond 867 units and trees switched models (new mesh hashes: pop) close
// by. Keys present here are written over the game's values at every BeginScene (the factor is
// re-read from the registry by the game's options code); absent keys keep the game's value.
#include "Compare.inc"   // [compare] key / compare_at: old/new comparison
namespace lod {
struct Value { DWORD address; const wchar_t* key; float set; float original; bool have; };
static Value values[] = {
    {0x00c37e8cu, L"near", 0.f, 0.f, false}, {0x00c37e90u, L"mid", 0.f, 0.f, false}, {0x00c37e94u, L"far", 0.f, 0.f, false},
    {0x00c37e98u, L"fade_end", 0.f, 0.f, false}, {0x00c37ec8u, L"cap", 0.f, 0.f, false}, {0x00c3813cu, L"factor", 0.f, 0.f, false} };
static bool any = false, off = false;   // off: perf phase 29 (the game's values)
static void Configure(const wchar_t* configuration) {
    for (Value& v : values) {
        wchar_t text[32] = {};
        GetPrivateProfileStringW(L"lod", v.key, L"", text, 32, configuration);
        v.have = text[0] != 0;
        if (v.have) { v.set = float(_wtof(text)); any = true; }
    }
}
static void Apply() {
    if (!any) return;
    static bool saved = false;
    for (Value& v : values) {
        if (!v.have) continue;
        float* p = reinterpret_cast<float*>(static_cast<uintptr_t>(v.address));
        if (!saved) v.original = *p;
        *p = (off || bw_compare::Original()) ? v.original : v.set;   // [compare]: the game's values
    }
    if (!saved && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"lod\",\"game\":[%.3f,%.3f,%.3f,%.3f,%.3f,%.4f]}\n",
            *reinterpret_cast<float*>(0x00c37e8cu), *reinterpret_cast<float*>(0x00c37e90u), *reinterpret_cast<float*>(0x00c37e94u),
            *reinterpret_cast<float*>(0x00c37e98u), *reinterpret_cast<float*>(0x00c37ec8u), *reinterpret_cast<float*>(0x00c3813cu));
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    saved = true;
}
}
// [sky] after_ui=1 (25 Nov 2026): Remix puts its path-traced picture into the frame at the first screen-space
// (UI) draw; a sky draw (vertices at infinity, viewport pinned) that comes after it in the same frame is
// rasterised on top of the finished picture. The game's mist billboards (the mist class, drawn as sky with
// [sky] cloud_sky=1) came after the tutorial's help text in some frames and painted white streaks over hills,
// trees and statues. Such sky draws are left out (they would show nowhere else). 0 = drawn (old).
namespace ui_order {
static bool seen = false;          // a UI draw has gone to Remix this frame
static bool dropAfter = false;     // [sky] after_ui
static volatile LONG dropped = 0, skyAfter = 0;
}
// [ui] defer=1 (25 Nov 2026): the screen-space (UI) draws of a frame are held back and drawn at its EndScene, in
// their order, each with the device state it was drawn with (a D3D7 state block plus its two textures). Remix
// composites its path-traced picture at the first UI draw and rasterises every later draw over it with the game's
// depth: a 3D draw after the tutorial's hint (the Hand, which the game draws last) reached Remix as raster on top of
// the finished picture, cut by stale depth into slivers while it moved; the mist drawn as sky after the help text
// painted white streaks over hills. With the UI last, all 3D of the frame is path traced. 0 = in game order (old).
namespace bw_capture { LONG CameraFrameNow(); }
namespace ui_remaster {   // UiRemaster.inc, [ui] text_snapshot: a held text draw keeps its font page as it was drawn
static int TextSnapshotTake(IDirectDrawSurface7* tex, DWORD fvf, const unsigned char* v, DWORD count, uintptr_t caller);
static void TextSnapshotEndFrame();
}
// [objects] strand_fix / strand_log (Strands.inc): a game hair-strand draw left to the old path is in flight on this
// thread; ui_defer::Hold counts it when it is held as interface.
static thread_local bool StrandDrawPending = false;
static volatile LONG StrandDrawsHeldAsUi = 0;
namespace ui_defer {
static bool on = false, replaying = false;
// [ui] defer_off=A-B,C-D (diagnostic): game order in these camera frames, for same-run comparisons.
static LONG offFrom[8] = {}, offTo[8] = {};
static int offCount = 0;
static LONG logFrame = -1, logFrame2 = -1;   // [ui] defer_log=<camera frame> (diagnostic): every held draw of that frame logged
static bool Active() {
    if (!on) return false;
    if (!offCount) return true;
    const LONG camera = bw_capture::CameraFrameNow();
    for (int k = 0; k < offCount; ++k) if (camera >= offFrom[k] && camera <= offTo[k]) return false;
    return true;
}
static void Configure(const wchar_t* configuration) {
    on = GetPrivateProfileIntW(L"ui", L"defer", 0, configuration) != 0;
    wchar_t text[128] = {};
    GetPrivateProfileStringW(L"ui", L"defer_off", L"", text, 128, configuration);
    offCount = 0;
    for (wchar_t* q = text; *q && offCount < 8;) {
        wchar_t* end = nullptr; const long a = wcstol(q, &end, 10);
        if (end == q || *end != L'-') break;
        const long b = wcstol(end + 1, &end, 10);
        offFrom[offCount] = a; offTo[offCount] = b; ++offCount;
        q = end; while (*q == L',' || *q == L' ') ++q;
    }
    logFrame = LONG(GetPrivateProfileIntW(L"ui", L"defer_log", -1, configuration));
    logFrame2 = LONG(GetPrivateProfileIntW(L"ui", L"defer_log2", -1, configuration));
}
// Each held draw keeps the render target it was drawn to; it is replayed there (a draw into a texture surface
// must not land on the back buffer).
// The device state is captured explicitly (render states, two texture stages, transforms, viewport): D3D7 state
// blocks through the DX7->DX9 wrapper did not bring it back (the replayed hint and help text were not seen, 26 Nov).
static const D3DRENDERSTATETYPE kStates[] = {
    D3DRENDERSTATE_ANTIALIAS, D3DRENDERSTATE_TEXTUREPERSPECTIVE, D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_FILLMODE, D3DRENDERSTATE_SHADEMODE,
    D3DRENDERSTATE_ZWRITEENABLE, D3DRENDERSTATE_ALPHATESTENABLE, D3DRENDERSTATE_LASTPIXEL, D3DRENDERSTATE_SRCBLEND, D3DRENDERSTATE_DESTBLEND,
    D3DRENDERSTATE_CULLMODE, D3DRENDERSTATE_ZFUNC, D3DRENDERSTATE_ALPHAREF, D3DRENDERSTATE_ALPHAFUNC, D3DRENDERSTATE_DITHERENABLE,
    D3DRENDERSTATE_ALPHABLENDENABLE, D3DRENDERSTATE_FOGENABLE, D3DRENDERSTATE_SPECULARENABLE, D3DRENDERSTATE_FOGCOLOR, D3DRENDERSTATE_FOGTABLEMODE,
    D3DRENDERSTATE_FOGSTART, D3DRENDERSTATE_FOGEND, D3DRENDERSTATE_FOGDENSITY, D3DRENDERSTATE_COLORKEYENABLE, D3DRENDERSTATE_ZBIAS,
    D3DRENDERSTATE_RANGEFOGENABLE, D3DRENDERSTATE_STENCILENABLE, D3DRENDERSTATE_STENCILFAIL, D3DRENDERSTATE_STENCILZFAIL, D3DRENDERSTATE_STENCILPASS,
    D3DRENDERSTATE_STENCILFUNC, D3DRENDERSTATE_STENCILREF, D3DRENDERSTATE_STENCILMASK, D3DRENDERSTATE_STENCILWRITEMASK, D3DRENDERSTATE_TEXTUREFACTOR,
    D3DRENDERSTATE_WRAP0, D3DRENDERSTATE_WRAP1, D3DRENDERSTATE_CLIPPING, D3DRENDERSTATE_LIGHTING, D3DRENDERSTATE_AMBIENT,
    D3DRENDERSTATE_FOGVERTEXMODE, D3DRENDERSTATE_COLORVERTEX, D3DRENDERSTATE_NORMALIZENORMALS, D3DRENDERSTATE_COLORKEYBLENDENABLE,
    D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, D3DRENDERSTATE_SPECULARMATERIALSOURCE, D3DRENDERSTATE_AMBIENTMATERIALSOURCE,
    D3DRENDERSTATE_EMISSIVEMATERIALSOURCE, D3DRENDERSTATE_VERTEXBLEND };
static const int kStateCount = int(sizeof(kStates) / sizeof(kStates[0]));
static const int kStageStates = 24;   // D3DTSS_COLOROP (1) .. D3DTSS_TEXTURETRANSFORMFLAGS (24)
struct State {
    DWORD rs[kStateCount]; bool rsOk[kStateCount];
    DWORD ts[2][kStageStates]; bool tsOk[2][kStageStates];
    D3DMATRIX m[3]; bool mOk[3];
    D3DVIEWPORT7 vp; bool vpOk;
    void Capture(IDirect3DDevice7* d) {
        for (int k = 0; k < kStateCount; ++k) rsOk[k] = SUCCEEDED(d->GetRenderState(kStates[k], &rs[k]));
        for (DWORD t = 0; t < 2; ++t) for (int k = 0; k < kStageStates; ++k)
            tsOk[t][k] = SUCCEEDED(d->GetTextureStageState(t, D3DTEXTURESTAGESTATETYPE(k + 1), &ts[t][k]));
        const D3DTRANSFORMSTATETYPE kinds[3] = { D3DTRANSFORMSTATE_WORLD, D3DTRANSFORMSTATE_VIEW, D3DTRANSFORMSTATE_PROJECTION };
        for (int k = 0; k < 3; ++k) mOk[k] = SUCCEEDED(d->GetTransform(kinds[k], &m[k]));
        vpOk = SUCCEEDED(d->GetViewport(&vp));
    }
    // Sets what differs from 'now' (or everything when now is null); 'now' becomes this state.
    void Apply(IDirect3DDevice7* d, State* now) const {
        for (int k = 0; k < kStateCount; ++k)
            if (rsOk[k] && (!now || !now->rsOk[k] || now->rs[k] != rs[k])) d->SetRenderState(kStates[k], rs[k]);
        for (DWORD t = 0; t < 2; ++t) for (int k = 0; k < kStageStates; ++k)
            if (tsOk[t][k] && (!now || !now->tsOk[t][k] || now->ts[t][k] != ts[t][k])) d->SetTextureStageState(t, D3DTEXTURESTAGESTATETYPE(k + 1), ts[t][k]);
        const D3DTRANSFORMSTATETYPE kinds[3] = { D3DTRANSFORMSTATE_WORLD, D3DTRANSFORMSTATE_VIEW, D3DTRANSFORMSTATE_PROJECTION };
        for (int k = 0; k < 3; ++k)
            if (mOk[k] && (!now || !now->mOk[k] || memcmp(&now->m[k], &m[k], sizeof(D3DMATRIX)) != 0)) {
                if (k == 2) {
                    if (SUCCEEDED(reinterpret_cast<TransformFn>(OriginalTable[11])(d, kinds[k], const_cast<D3DMATRIX*>(&m[k]))))
                        device_state_cache::NoteTransform(d, kinds[k], m[k]);
                } else d->SetTransform(kinds[k], const_cast<D3DMATRIX*>(&m[k]));
            }
        if (vpOk && (!now || !now->vpOk || memcmp(&now->vp, &vp, sizeof(vp)) != 0)) d->SetViewport(const_cast<D3DVIEWPORT7*>(&vp));
        if (now) *now = *this;
    }
};
struct Held {
    D3DPRIMITIVETYPE type; DWORD fvf, count, flags;
    std::vector<unsigned char> v; std::vector<WORD> idx;
    State state; IDirectDrawSurface7* tex[2]; IDirectDrawSurface7* target;
    uintptr_t caller;
    unsigned int labelGroupId;
    unsigned char labelPart;
    bool skip;
    bool hud3dPreview;
    bool hudButton;   // [ui] hud_button_ui: a HUD button's 2D sprite (ui_remaster::IsHudButtonSprite)
    IDirectDrawSurface7* overrideTex0;
    int textSnap;   // 1-based index of the font-page rows taken at Hold (ui_remaster text_snapshot), 0 = none
};
static std::vector<Held> held;
static volatile LONG deferred = 0, replayed = 0, notDeferred = 0, hud3dPreviewsHeld = 0;
static DWORD FvfSize(DWORD fvf) {
    DWORD n = 0;
    switch (fvf & D3DFVF_POSITION_MASK) {
        case D3DFVF_XYZ: n = 12; break; case D3DFVF_XYZRHW: n = 16; break;
        case D3DFVF_XYZB1: n = 16; break; case D3DFVF_XYZB2: n = 20; break; case D3DFVF_XYZB3: n = 24; break;
        case D3DFVF_XYZB4: n = 28; break; case D3DFVF_XYZB5: n = 32; break; default: return 0;
    }
    if (fvf & D3DFVF_NORMAL) n += 12;
    if (fvf & D3DFVF_RESERVED1) n += 4;
    if (fvf & D3DFVF_DIFFUSE) n += 4;
    if (fvf & D3DFVF_SPECULAR) n += 4;
    const DWORD tex = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    for (DWORD t = 0; t < tex; ++t) {
        const DWORD f = (fvf >> (t * 2 + 16)) & 3;   // D3DFVF_TEXCOORDSIZEn: 0 = 2, 1 = 3, 2 = 4, 3 = 1 floats
        n += f == 0 ? 8 : f == 1 ? 12 : f == 2 ? 16 : 4;
    }
    return n;
}
// Holds the draw; false when it cannot (it is then drawn now).
static bool Hold(IDirect3DDevice7* device, D3DPRIMITIVETYPE type, DWORD fvf, const void* v, DWORD count, const WORD* idx, DWORD indexCount, DWORD flags, uintptr_t caller = 0) {
    if (replaying || !Active()) return false;
    const DWORD stride = FvfSize(fvf);
    if (!stride || !v || !count || held.size() >= 4096) { InterlockedIncrement(&notDeferred); return false; }
    Held h = {};
    h.type = type; h.fvf = fvf; h.count = count; h.flags = flags;
    h.caller = caller;
    h.state.Capture(device);
    h.v.assign(static_cast<const unsigned char*>(v), static_cast<const unsigned char*>(v) + size_t(stride) * count);
    if (idx && indexCount) h.idx.assign(idx, idx + indexCount);
    for (DWORD t = 0; t < 2; ++t) { h.tex[t] = nullptr; device->GetTexture(t, &h.tex[t]); }
    h.target = nullptr; device->GetRenderTarget(&h.target);
    h.textSnap = ui_remaster::TextSnapshotTake(h.tex[0], fvf, h.v.data(), count, caller);
    if ((logFrame >= 0 && bw_capture::CameraFrameNow() == logFrame) || (logFrame2 >= 0 && bw_capture::CameraFrameNow() == logFrame2)) {
        DWORD rs[8] = {};
        const D3DRENDERSTATETYPE names[8] = { D3DRENDERSTATE_ALPHABLENDENABLE, D3DRENDERSTATE_SRCBLEND, D3DRENDERSTATE_DESTBLEND,
            D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_ZWRITEENABLE, D3DRENDERSTATE_ALPHATESTENABLE, D3DRENDERSTATE_ZFUNC, D3DRENDERSTATE_CULLMODE };
        for (int k = 0; k < 8; ++k) device->GetRenderState(names[k], &rs[k]);
        float zMin = 1e30f, zMax = -1e30f, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        if ((fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW || (fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZ) {
            x0 = y0 = 1e30f; x1 = y1 = -1e30f;
            for (DWORD i = 0; i < count; ++i) {
                const float* f = reinterpret_cast<const float*>(h.v.data() + size_t(stride) * i);
                zMin = (std::min)(zMin, f[2]); zMax = (std::max)(zMax, f[2]);
                x0 = (std::min)(x0, f[0]); x1 = (std::max)(x1, f[0]); y0 = (std::min)(y0, f[1]); y1 = (std::max)(y1, f[1]);
            }
        }
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"ui-defer-draw\",\"camera\":%ld,\"n\":%u,\"fvf\":\"%lx\",\"type\":%d,\"count\":%lu,\"indices\":%lu,\"x\":[%.1f,%.1f],\"y\":[%.1f,%.1f],\"z\":[%.4f,%.4f],\"tex\":\"%p\",\"target\":\"%p\",\"blend\":[%lu,%lu,%lu],\"z_state\":[%lu,%lu,%lu],\"alphatest\":%lu,\"cull\":%lu}\n",
            bw_capture::CameraFrameNow(), unsigned(held.size()), fvf, int(type), count, indexCount, x0, x1, y0, y1, zMin, zMax, static_cast<void*>(h.tex[0]), static_cast<void*>(h.target),
            rs[0], rs[1], rs[2], rs[3], rs[4], rs[6], rs[5], rs[7]);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    if (StrandDrawPending) InterlockedIncrement(&StrandDrawsHeldAsUi);   // [objects] strand_log
    held.push_back(std::move(h));
    InterlockedIncrement(&deferred);
    return true;
}
static void PrepareRemaster(IDirect3DDevice7* device);
static void Flush(IDirect3DDevice7* device) {
    if (held.empty()) return;
    PrepareRemaster(device);
    static State saved, now;
    saved.Capture(device);
    now = saved;
    IDirectDrawSurface7* savedTex[2] = {};
    for (DWORD t = 0; t < 2; ++t) device->GetTexture(t, &savedTex[t]);
    IDirectDrawSurface7* savedTarget = nullptr; device->GetRenderTarget(&savedTarget);
    IDirectDrawSurface7* currentTarget = savedTarget;
    replaying = true;
    for (Held& h : held) {
        if (h.skip) {
            for (DWORD t = 0; t < 2; ++t) if (h.tex[t]) h.tex[t]->Release();
            if (h.target) h.target->Release();
            continue;
        }
        if (h.target && h.target != currentTarget) { device->SetRenderTarget(h.target, 0); currentTarget = h.target; }
        h.state.Apply(device, &now);
        device->SetTexture(0, h.overrideTex0 ? h.overrideTex0 : h.tex[0]);
        device->SetTexture(1, h.tex[1]);
        if (h.idx.empty()) reinterpret_cast<PrimitiveFn>(OriginalTable[25])(device, h.type, h.fvf, h.v.data(), h.count, h.flags);
        else reinterpret_cast<IndexedFn>(OriginalTable[26])(device, h.type, h.fvf, h.v.data(), h.count, h.idx.data(), DWORD(h.idx.size()), h.flags);
        for (DWORD t = 0; t < 2; ++t) if (h.tex[t]) h.tex[t]->Release();
        if (h.target) h.target->Release();
        InterlockedIncrement(&replayed);
    }
    replaying = false;
    held.clear();
    ui_remaster::TextSnapshotEndFrame();
    static LONG flushes = 0;
    if (++flushes == 1 || flushes % 600 == 0) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"ui-defer\",\"flushes\":%ld,\"deferred\":%ld,\"replayed\":%ld,\"not_deferred\":%ld,\"hud_3d_previews_held\":%ld}\n", flushes, deferred, replayed, notDeferred, hud3dPreviewsHeld);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    if (savedTarget && currentTarget != savedTarget) device->SetRenderTarget(savedTarget, 0);
    if (savedTarget) savedTarget->Release();
    saved.Apply(device, &now);
    for (DWORD t = 0; t < 2; ++t) { device->SetTexture(t, savedTex[t]); if (savedTex[t]) savedTex[t]->Release(); }
}
static void Drop(IDirect3DDevice7* device) {   // a frame that ended without EndScene
    (void)device;
    for (Held& h : held) { for (DWORD t = 0; t < 2; ++t) if (h.tex[t]) h.tex[t]->Release(); if (h.target) h.target->Release(); }
    held.clear();
    ui_remaster::TextSnapshotEndFrame();
}
}
#include "UiRemaster.inc"
void ui_defer::PrepareRemaster(IDirect3DDevice7* device) { ui_remaster::PrepareFlush(device, held); }
namespace foreground {
static float scale = 0.f;
static bool hand = false;
static bool active = false;   // set by the depth-reset quad, cleared at BeginScene
static volatile LONG draws = 0;
// [objects] foreground_floor=M (10 Dec 2026; 0 = off, old): the advisors are drawn after the depth reset at a point the game
// picks below and in front of the camera; with a low camera (the opening cutscene, eye about 1 above the sea) foreground_scale
// alone left them under the sea plane and the drawn ground, and Remix showed them moving under the water. With M > 0 the scale
// of a frame is lowered (never raised above foreground_scale) so that every foreground point lies at least M above the sea
// and the drawn ground under it: the same picture (positions move along the eye ray), now in front of the water.
// The scale needed is found from the previous frame's draws; it drops at once and rises back slowly.
static float floorMargin = 0.f;
static float now = 0.f;        // the scale used this frame
static float need = 1e30f;     // the largest scale this frame's points allow
static volatile LONG lowered = 0;
static float Scale() { return floorMargin > 0.f && now > 0.f ? now : scale; }
static void Note(float x, float y, float z, const float eye[3]);
static void Frame();
// [objects] foreground_fit=1 (10 Dec 2026, user playtest: the advisors sank under the sea in the opening cutscene):
// draws after the depth-reset quad are things the game shows over everything, not things on the ground, so
// (a) no [objects] ground_lift for them (the shore and sea mesh sit up to several units off the game's ground there,
// and the lift took a floating advisor down with it), and (b) the foreground scale is lowered, for the whole frame,
// until every sampled vertex of the moved model lies at least foreground_fit_margin above the sea plane and the drawn
// ground under it (when the camera itself is above them). Scaling toward the eye keeps the picture the same.
// foreground_fit_min: the smallest scale used (default 0.05). foreground_fit_alt=A-B,... (diagnostic): camera frames
// where the option is flipped. 0 = old (the lift, one fixed scale).
static bool fit = false;
static float fitMargin = .3f, fitMin = .05f;
static float frameScale = 0.f;           // this frame's scale (lowest asked so far), see BeginFit
static volatile LONG fitLowered = 0, liftSkipped = 0;
static float fitLowest = 1.f;            // the lowest scale used since the last counters line
static LONG fitAltFrom[16] = {}, fitAltTo[16] = {}; static int fitAltCount = 0;
static bool FitNow();
static void BeginFit();
static float FitScale(const float eye[3], const unsigned char* positions, size_t count, size_t stride, const float* world);
// [objects] foreground_buried=D (12 Dec 2026; 0 = off, old): a skinned draw of the Hand's renderer (kind 3, world-space bones)
// made after the depth-reset quad is moved toward the eye like the other foreground draws when the game placed it with its
// lowest vertex under the floor (the sea plane or the drawn ground under it), and so far that its farthest vertex lies within
// D units of the eye. Kind 3 is otherwise never moved (foreground_hand=0: the Hand stands on the ground, hand_clear), so the
// advisors, which the opening cutscene draws through that renderer 2-3 units under the beach in front of a camera 2.4 above
// it, stayed buried in the sand and the water and Remix never showed them (launches cutscene-L1..L9, advisors-A2: the draws
// arrive every frame, route replace, kind 3, root y -2..-3, drawn ground 0.1-1.4). The same picture (positions move along the
// eye ray); only draws that could not be seen are changed. The frame's cap drops at once and climbs back by 25% a frame.
// foreground_buried_alt=A-B,... (diagnostic): camera frames where the option is flipped.
static float depthMax = 0.f;
static float depthScale = 0.f;          // this frame's cap (lowest asked so far)
static volatile LONG depthLowered = 0;
static LONG depthAltFrom[16] = {}, depthAltTo[16] = {}; static int depthAltCount = 0;
static float DepthCap(float s, const float eye[3], const unsigned char* positions, size_t count, size_t stride, const float* world);
}

// The sea (runblack 1.42, LH3DWater 0x879930): a screen-space strip with
// constant z = 0, rhw = 1, each row the pixel ray cast onto sea level y = 0.
// It reaches Direct3D through 0x82A500 (DIP return 0x82A5A9), called from
// 0x87A02C (return 0x87A031) or 0x879FB7 (return 0x879FBC); 0x82A500's own
// return address sits 0x34 bytes above the DIP return slot (verified at run
// time). Recognised sea draws are rebuilt on the plane y = 0 (see
// CpuCamera::OntoSeaPlane) so Remix sees a real water surface.
// render-bridge.ini [sea] surface=0 leaves them in screen space as before.
namespace sea_surface {
static bool enabled = true;
// [sea] level=<world y>: height of the rebuilt sea plane (game: 0). Terrain at
// sea level lies exactly in the game's plane (altitude 0 cells), so a plane
// slightly above it is needed for the path tracer to tell sea from seabed;
// the game's shore fade reaches half opacity at about altitude 2.5 (1.7 units).
static float level = 0.f;
// [sea] mark=1 (default: as [terrain] mark): sea draws carry texture factor
// 0xFFFEFDFA, by which the renderer gives them its water material
// (rtx.bwSeaMaterial) and treats them as animated water.
static bool mark = false;
static const DWORD Mark = 0xFFFEFDFAu;
// [sea] uv_period=<world units>: give the rebuilt sea plain world-planar UVs
// (x, z) / period instead of the game's, which scroll and carry a per-screen-
// row wobble (fine for its own texture, but a water normal map would swim
// with the camera). 0 keeps the game's UVs. The renderer animates the water.
static float uvPeriod = 0.f;
// [sea] floor_depth=<world units>: the sea strip is drawn a second time, first,
// unmarked and opaque, as a plane this far below the sea, so a see-through sea
// has a deep floor wherever no terrain lies under it (off the land's grid, and
// blocks the game does not draw). 0 = off.
static float floorDepth = 0.f;
// [sea] cut_under=D: game ground triangles lying wholly more than D units under
// the sea after the sea-floor lowering are not submitted (the seabed mesh is the
// ground there). The renderer's page cut (rtx.bwTerrainPageCutDepth) did not
// remove them where the game draws the ground unblended: its page squares showed
// through the shallows as pale blotches. 0 = off.
static float cutUnder = 0.f;
// [sea] opaque=1: submit the (marked) sea without the game's alpha blending
// and alpha test, for a renderer water material (rtx.bwSeaMaterial); 0 keeps
// the game's blended sea.
static bool opaque = false;
// [sea] plane=1: draw the (marked) sea as one world plane round the camera,
// out to the horizon, instead of the game's screen strip. The strip ends at
// the game's own far distance, short of the horizon: between its top row and
// the horizon the seabed, the deep floor and far blocks showed without water
// (a pale line along the horizon, dark shapes on the far sea).
static bool plane = false;
// [sea] horizon=R (22 Nov 2026, with plane=1): the sea plane and the deep floor go on past their
// 40000-unit square as a ring out to R units, so camera rays meet water to within atan(height / R)
// of the horizon. At 40000 they missed within 0.1 deg (camera 70 up) to 1.4 deg (1000 up) below
// the horizon and showed the sky dome's mirrored lower half there, a dull band under the horizon.
// The ring's own vertices are far, the island's are not, so near hits keep their precision.
// horizon_off=A-B,... (diagnostic): not drawn in these capture camera frames. 0 = off (old).
static float horizon = 0.f;
static LONG horizonOffFrom[16] = {}, horizonOffTo[16] = {};
static int horizonOffCount = 0;
// [sea] depth_colour=1 (with plane=1, 18 Nov 2026): over the island the plane is
// a grid (10-unit cells where any water is shallower than 32 units, one quad
// per 320-unit chunk elsewhere) whose vertex colour carries the water depth
// (red = depth / 32 from the smoothed seabed, white = 32 or deeper), which the
// renderer's analytic waves (rtx.bwSeaWaveModel 1) use to calm the shallows.
// Off: one quad, white, as before.
static bool depthColour = false;
// [sea] seabed_mark=1: the bridge's own ground (seabed mesh, deep floor) gets
// texture factor 0xFFFEFDF9 instead of the landscape mark, so the renderer
// shades it as seabed (vertex colour, no game page, never cut) and can tell it
// from the game's own ground. 0 = the landscape mark, as before.
static bool seabedMark = false;
static const DWORD SeabedMark = 0xFFFEFDF9u;
static volatile LONG draws = 0;
static DWORD GroundMark() { return seabedMark ? SeabedMark : 0xFFFEFDFBu; }   // 0xFFFEFDFB = terrain_mark::Mark
static bool Recognise(void* caller, const void* returnSlot) {
    if (!enabled || caller != reinterpret_cast<void*>(0x0082a5a9)) return false;
    DWORD outer = 0;
    __try { outer = *reinterpret_cast<const DWORD*>(static_cast<const unsigned char*>(returnSlot) + 0x34); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return outer == 0x0087a031 || outer == 0x00879fbc;
}
} // namespace sea_surface
static thread_local bool SeaDrawActive = false;
static LONG TerrainExtentFrame = 0;   // [diagnostics] terrain_extent_frame
static thread_local bool SeaFloorActive = false;   // the sea's deep floor copy (sea_surface::floorDepth)
static DWORD seabed_mesh_colour = 0xffd8c8a0u;    // [sea] seabed_colour: seabed mesh and deep floor

// Read-only light diagnostics prototype. SDK d3d.h IDirect3DDevice7 method
// order (including IUnknown) fixes SetLight=18 and LightEnable=44.
// No translated light values are authored here.
static constexpr size_t SetLight7Slot=18, LightEnable7Slot=44;
static_assert(sizeof(D3DLIGHT7)==104, "Unexpected D3DLIGHT7 ABI");
static_assert(D3DLIGHT_POINT==1 && D3DLIGHT_SPOT==2 && D3DLIGHT_DIRECTIONAL==3,
              "Unexpected legacy light enum");
static bool EnableLightDiagnostics=false;
static bool EnableLightBursts=false;
static LONG LightBurstIntervalFrames=600, LightBurstCallsPerFrame=64;
static SRWLOCK LightBurstLock=SRWLOCK_INIT;
static LONG LightBurstFrame=0, LightBurstCalls=0, LightBurstEntrySequence=0;
static LONG LightDiagnosticsMaxEvents=2048;
static volatile LONG LightSetCalls, LightEnableCalls;
static LONG LightDiagnosticEvents;
static bool LightDiagnosticCapReported=false, LightDiagnosticKeysReported=false;
using SetLight7Fn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,DWORD,LPD3DLIGHT7);
using LightEnable7Fn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,DWORD,BOOL);
struct LightDiagnosticKey {
    bool used=false, enableEvent=false, payloadValid=false;
    DWORD index=0;
    void* caller=nullptr;
    LONG observed=0, emitted=0, lastFrame=0;
    BOOL enabled=FALSE;
    HRESULT result=S_OK;
    D3DLIGHT7 light={};
};
static LightDiagnosticKey LightDiagnosticKeys[64];

struct LightBurstReservation {
    bool selectedFrame=false, emit=false;
    LONG frame=0, ordinal=0, entrySequence=0;
};
static LONG ClampLightBurstInterval(UINT requested) {
    return LONG(requested<1?1:(requested>36000?36000:requested));
}
static LONG ClampLightBurstCalls(UINT requested) {
    return LONG(requested<1?1:(requested>64?64:requested));
}
static LightBurstReservation ReserveLightBurst(LONG frame) {
    LightBurstReservation reservation;
    // light_burst alone never enables logging. Frame0 is not a burst.
    if(!EnableLightDiagnostics || !EnableLightBursts || frame<=0 ||
       frame%LightBurstIntervalFrames!=0) return reservation;
    reservation.selectedFrame=true;
    reservation.frame=frame;
    AcquireSRWLockExclusive(&LightBurstLock);
    reservation.entrySequence=++LightBurstEntrySequence;
    // A delayed entry for an older selected frame cannot reopen its budget.
    if(frame>LightBurstFrame) {
        LightBurstFrame=frame;
        LightBurstCalls=0;
    }
    if(frame==LightBurstFrame && LightBurstCalls<LightBurstCallsPerFrame) {
        reservation.emit=true;
        reservation.ordinal=++LightBurstCalls;
    }
    ReleaseSRWLockExclusive(&LightBurstLock);
    return reservation;
}

static void LightFloat(float value) {
    // Nonfinite values remain JSON-safe; raw_hex preserves all original bits.
    if(std::isfinite(value)) fprintf(LogFile,"%.9g",double(value));
    else fprintf(LogFile,"null");
}
static void LightColor(const D3DCOLORVALUE& c) {
    const float values[]={c.r,c.g,c.b,c.a};
    fprintf(LogFile,"[");
    for(size_t i=0;i<4;i++) { if(i) fprintf(LogFile,","); LightFloat(values[i]); }
    fprintf(LogFile,"]");
}
static void LightVector(const D3DVECTOR& v) {
    const float values[]={v.x,v.y,v.z};
    fprintf(LogFile,"[");
    for(size_t i=0;i<3;i++) { if(i) fprintf(LogFile,","); LightFloat(values[i]); }
    fprintf(LogFile,"]");
}
static void LightPayload(const D3DLIGHT7& light) {
    fprintf(LogFile,"{\"type\":%lu,\"diffuse\":",DWORD(light.dltType));
    LightColor(light.dcvDiffuse);
    fprintf(LogFile,",\"specular\":"); LightColor(light.dcvSpecular);
    fprintf(LogFile,",\"ambient\":"); LightColor(light.dcvAmbient);
    fprintf(LogFile,",\"position\":"); LightVector(light.dvPosition);
    fprintf(LogFile,",\"direction\":"); LightVector(light.dvDirection);
    const char* names[]={"range","falloff","attenuation0","attenuation1","attenuation2","theta","phi"};
    const float values[]={light.dvRange,light.dvFalloff,light.dvAttenuation0,light.dvAttenuation1,light.dvAttenuation2,light.dvTheta,light.dvPhi};
    for(size_t i=0;i<7;i++) {
        fprintf(LogFile,",\"%s\":",names[i]); LightFloat(values[i]);
    }
    fprintf(LogFile,",\"raw_hex\":\"");
    const auto bytes=reinterpret_cast<const unsigned char*>(&light);
    for(size_t i=0;i<sizeof(light);i++) fprintf(LogFile,"%02x",unsigned(bytes[i]));
    fprintf(LogFile,"\"}");
}
#include "LightRoleDiagnostics.inc"
#include "SkyTime.inc"
#include "FrameTrace.inc"
#include "SelectiveSunlight.inc"
#include "ShadowOwnerDiagnostics.inc"

static void LogLightDiagnostic(bool enableEvent, IDirect3DDevice7* device, DWORD index, void* caller,
        LONG ordinal, LONG frame, DWORD thread, ULONGLONG tick,
        HRESULT result, BOOL enabled, bool payloadValid, const D3DLIGHT7& light,
        const LightBurstReservation& burst) {
    if(!EnableLightDiagnostics || !LogFile) return;
    AcquireSRWLockExclusive(&LogLock);
    if(LightDiagnosticEvents>=LightDiagnosticsMaxEvents) {
        if(!LightDiagnosticCapReported) {
            fprintf(LogFile,"{\"event\":\"light-diag-cap\",\"max_events\":%ld,"
                "\"set_calls\":%ld,\"enable_calls\":%ld}\n",
                LightDiagnosticsMaxEvents,
                InterlockedCompareExchange(&LightSetCalls,0,0),
                InterlockedCompareExchange(&LightEnableCalls,0,0));
            fflush(LogFile);
            LightDiagnosticCapReported=true;
        }
        ReleaseSRWLockExclusive(&LogLock);
        return;
    }
    // In a selected burst frame, the first N entry reservations own the entire
    // light-record budget for that frame. Later calls do not fall back to v1.
    if(burst.selectedFrame && !burst.emit) {
        ReleaseSRWLockExclusive(&LogLock);
        return;
    }
    LightDiagnosticKey* key=nullptr;
    for(auto& candidate:LightDiagnosticKeys)
        if(candidate.used && candidate.index==index && candidate.caller==caller &&
           candidate.enableEvent==enableEvent) { key=&candidate; break; }
    if(!key) {
        for(auto& candidate:LightDiagnosticKeys)
            if(!candidate.used) {
                candidate.used=true; candidate.index=index; candidate.caller=caller;
                candidate.enableEvent=enableEvent; key=&candidate; break;
            }
    }
    // Bursts bypass both the per-key sampler and its key-table capacity.
    // Every reserved entry is recorded even for an identical caller/slot/payload.
    if(!key && !burst.emit) {
        if(!LightDiagnosticKeysReported) {
            fprintf(LogFile,"{\"event\":\"light-diag-key-cap\",\"keys\":64}\n");
            fflush(LogFile); LightDiagnosticKeysReported=true;
        }
        ReleaseSRWLockExclusive(&LogLock);
        return;
    }
    if(key) {
        ++key->observed;
        const bool changed=key->result!=result ||
            (enableEvent ? key->enabled!=enabled :
             (key->payloadValid!=payloadValid ||
              (payloadValid && memcmp(&key->light,&light,sizeof(light))!=0)));
        const LONG elapsedFrames=frame-key->lastFrame;
        // With bursts off these are the unchanged v1 sampling boundaries.
        if(!burst.emit && key->emitted>=8 &&
           !(elapsedFrames>=60 && (changed || elapsedFrames>=600))) {
            ReleaseSRWLockExclusive(&LogLock);
            return;
        }
        ++key->emitted; key->lastFrame=frame;
        key->enabled=enabled; key->payloadValid=payloadValid; key->result=result;
        if(payloadValid) key->light=light;
    }
    ++LightDiagnosticEvents;
    fprintf(LogFile,"{\"event\":\"%s\",\"frame\":%ld,\"thread\":%lu,"
        "\"tick_ms\":%llu,\"device\":\"%p\",\"slot\":%lu,\"caller\":\"%p\","
        "\"method_call_ordinal\":%ld,\"observed_for_key\":%ld,\"emitted_for_key\":%ld,"
        "\"result\":%ld,\"result_hex\":\"%08lx\"",
        enableEvent?"light-enable7":"set-light7",frame,thread,
        static_cast<unsigned long long>(tick),
        device,index,caller,ordinal,
        (key?key->observed:0),(key?key->emitted:0),result,static_cast<unsigned long>(result));
    if(burst.emit) fprintf(LogFile,",\"sampling\":\"burst\",\"burst_frame\":%ld,"
        "\"burst_ordinal\":%ld,\"burst_entry_sequence\":%ld,\"key_tracked\":%s",
        burst.frame,burst.ordinal,burst.entrySequence,key?"true":"false");
    if(enableEvent) fprintf(LogFile,",\"enable_raw\":%ld",enabled);
    else {
        fprintf(LogFile,",\"payload_read\":%s,\"light\":",payloadValid?"true":"false");
        if(payloadValid) LightPayload(light); else fprintf(LogFile,"null");
    }
    fprintf(LogFile,"}\n"); fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
static HRESULT SetLightAtCaller(IDirect3DDevice7* device,DWORD index,LPD3DLIGHT7 light,void* caller) {
    const DWORD entryLastError=GetLastError();
    const LONG ordinal=InterlockedIncrement(&LightSetCalls);
    const LONG frame=InterlockedCompareExchange(&Frames,0,0);
    const LightBurstReservation burst=ReserveLightBurst(frame);
    const DWORD thread=GetCurrentThreadId();
    const ULONGLONG tick=GetTickCount64();
    D3DLIGHT7 snapshot={}; SIZE_T bytesRead=0;
    const bool copied=light && ReadProcessMemory(GetCurrentProcess(),light,&snapshot,sizeof(snapshot),&bytesRead) && bytesRead==sizeof(snapshot);
    const bool sunlight=!interior::Inside() && SunlightMatches(device,index,caller,copied,snapshot);
    D3DLIGHT7 submitted=sunlight?SunlightTranslated(snapshot):snapshot;
    // [sky] object_lights=0: light 0 moved onto the camera or the Hand (a white
    // point light) goes to Remix without colour; GetLight still returns the game's.
    const bool zeroed=!sunlight && !interior::Inside() && sky_time::dropObjectLights && EnableSelectiveSunlight && index==0 && copied &&
        snapshot.dltType==D3DLIGHT_POINT && !(snapshot.dvPosition.x==-500000 && snapshot.dvPosition.z==-500000);
    // A zero colour reached Remix as a point light with NaN radiance (seen in
    // the renderer's light table, 18 Nov 2026); a slightly negative colour is
    // rejected by Remix outright ([sky] object_lights_negative=1, default 0).
    const float off=sky_time::objectLightsNegative ? -1.e-4f : 0.f;
    if(zeroed) { submitted.dcvDiffuse={off,off,off,0}; submitted.dcvAmbient={0,0,0,0}; submitted.dcvSpecular={0,0,0,0}; }
    // [sky] own_light: the game's sun goes to Remix without colour; the bridge's own light carries it.
    const bool ownDropped=sunlight && sky_time::ownLight>0;
    if(ownDropped) { submitted=snapshot; submitted.dcvDiffuse={-1.e-4f,-1.e-4f,-1.e-4f,0}; submitted.dcvAmbient={0,0,0,0}; submitted.dcvSpecular={0,0,0,0}; }
    // [interior] directional=0: the game's directional lights indoors go to Remix dark.
    const bool indoorDark=!sunlight && interior::Inside() && copied && snapshot.dltType==D3DLIGHT_DIRECTIONAL && !interior::look->directional;
    if(indoorDark) { submitted=snapshot; submitted.dcvDiffuse={-1.e-4f,-1.e-4f,-1.e-4f,0}; submitted.dcvAmbient={0,0,0,0}; submitted.dcvSpecular={0,0,0,0}; }
    if(interior::Inside() && copied && LogFile) {   // the game's own lights indoors (first 64 sets)
        static volatile LONG logged=0;
        if(InterlockedIncrement(&logged)<=64 || frame%200==0) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile,"{\"event\":\"interior-light\",\"frame\":%ld,\"index\":%lu,\"type\":%d,\"diffuse\":[%.3f,%.3f,%.3f],\"position\":[%.1f,%.1f,%.1f],\"range\":%.1f,\"att\":[%.3f,%.4f,%.5f],\"dark\":%d}\n",
                frame,index,int(snapshot.dltType),snapshot.dcvDiffuse.r,snapshot.dcvDiffuse.g,snapshot.dcvDiffuse.b,snapshot.dvPosition.x,snapshot.dvPosition.y,snapshot.dvPosition.z,
                snapshot.dvRange,snapshot.dvAttenuation0,snapshot.dvAttenuation1,snapshot.dvAttenuation2,indoorDark?1:0);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
    }
    const bool translated=sunlight||zeroed||indoorDark;
    LPD3DLIGHT7 dispatch=translated?&submitted:light;
    SetLastError(entryLastError);
    const HRESULT result=reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device,index,dispatch);
    const DWORD resultLastError=GetLastError();
    UpdateSunlightShadow(device,index,result,translated,snapshot,submitted);
    // The inherited role cache/log deliberately retains the native input view.
    // Actual dispatched bytes are explicit in the separate sunlight-set event.
    ObserveRoleSet(device,index,caller,ordinal,frame,result,copied,snapshot);
    LogLightDiagnostic(false,device,index,caller,ordinal,frame,thread,tick,result,FALSE,copied,snapshot,burst);
    LogSunlightSet(device,index,caller,ordinal,result,copied,translated,snapshot,submitted,light,dispatch);
    SetLastError(resultLastError); return result;
}
static HRESULT STDMETHODCALLTYPE TraceSetLight7(IDirect3DDevice7* device,DWORD index,LPD3DLIGHT7 light) {
    if(bw_compare::Original()) return reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device,index,light);
    void* caller=_ReturnAddress();
    return SetLightAtCaller(device,index,light,caller);
}
static HRESULT STDMETHODCALLTYPE TraceLightEnable7(IDirect3DDevice7* device,
        DWORD index, BOOL enable) {
    if(bw_compare::Original()) return reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device,index,enable);
    void* caller=_ReturnAddress();
    const DWORD entryLastError=GetLastError();
    const LONG ordinal=InterlockedIncrement(&LightEnableCalls);
    const LONG frame=InterlockedCompareExchange(&Frames,0,0);
    const LightBurstReservation burst=ReserveLightBurst(frame);
    const DWORD thread=GetCurrentThreadId();
    const ULONGLONG tick=GetTickCount64();
    SetLastError(entryLastError);
    const HRESULT result=reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])
        (device,index,enable);
    const DWORD resultLastError=GetLastError();
    const D3DLIGHT7 unused={};
    ObserveRoleEnable(device,index,caller,ordinal,frame,result,enable);
    LogLightDiagnostic(true,device,index,caller,ordinal,frame,thread,tick,
        result,enable,false,unused,burst);
    SetLastError(resultLastError);
    return result;
}

static DWORD TlStride(DWORD fvf) {
    const DWORD allowed=D3DFVF_POSITION_MASK|D3DFVF_DIFFUSE|D3DFVF_SPECULAR|D3DFVF_TEXCOUNT_MASK;
    const DWORD textures=(fvf&D3DFVF_TEXCOUNT_MASK)>>D3DFVF_TEXCOUNT_SHIFT;
    if((fvf&~allowed) || (fvf&D3DFVF_POSITION_MASK)!=D3DFVF_XYZRHW ||
       !(fvf&D3DFVF_DIFFUSE) || textures>2) return 0;
    return 16+4+((fvf&D3DFVF_SPECULAR)?4:0)+textures*8;
}
static void RecordOrdinaryBlock64Payload(DWORD pageMode, DWORD indices, const char* reason) {
    if (!LogFile) return;
    static volatile LONG counts[4][2] = {}, lastFrame[4][2] = {};
    const DWORD page = pageMode < 3u ? pageMode : 3u;
    const unsigned status = reason ? 0u : 1u;
    const LONG frame = InterlockedCompareExchange(&Frames, 0, 0);
    const bool first = InterlockedIncrement(&counts[page][status]) <= 2;
    const LONG prior = InterlockedCompareExchange(&lastFrame[page][status], 0, 0);
    if (frame <= prior || (!first && frame - prior < 240) ||
        InterlockedCompareExchange(&lastFrame[page][status], frame, prior) != prior) return;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"canonical-inland-ordinary-block64-v4\",\"block\":64,"
        "\"frame\":%ld,\"page_mode\":%lu,\"native_indices\":%lu,\"reason\":\"%s\"}\n",
        frame, pageMode, indices, reason ? reason : "payload-sealed");
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
}

static void RecordInlandPayload(const InlandTerrainTile& tile, DWORD count, const char* refusal) {
    if (!LogFile) return;
    static volatile LONG logged[7][2] = {};
    const unsigned tileSlot = tile.block == bw_canonical_inland_block16_dry_data_v1::Block ? 6u :
        tile.block == 26u ? 5u : tile.block == 25u ? 4u : tile.block == 53u ? 3u :
        tile.block == 54u ? 2u : (tile.block == 56u ? 0u : 1u);
    const unsigned result = refusal ? 0u : 1u;
    if (InterlockedCompareExchange(&logged[tileSlot][result], 1, 0) != 0) return;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"%s\",\"block\":%u,\"original_vertices\":%lu,\"reason\":\"%s\",\"frame\":%ld}\n",
        refusal ? "canonical-inland-payload-refused-v2" : "canonical-inland-payload-prepared-v2",
        tile.block, count, refusal ? refusal : "sealed", Frames);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}

namespace block15_pair = bw_canonical_inland_block15_pair_v1;

static void RecordBlock15Pair(DWORD pass, DWORD count, DWORD indexCount, const char* refusal) {
    if (!LogFile || (pass != block15_pair::BasePass && pass != block15_pair::AtlasPass)) return;
    static volatile LONG logged[2][2] = {};
    if (InterlockedCompareExchange(&logged[pass - block15_pair::BasePass][refusal ? 0 : 1], 1, 0) != 0) return;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"canonical-inland-block15-pair-v1\",\"frame\":%ld,"
        "\"pass\":%lu,\"original_vertices\":%lu,\"original_indices\":%lu,\"reason\":\"%s\"}\n",
        InterlockedCompareExchange(&Frames, 0, 0), pass, count, indexCount, refusal ? refusal : "sealed");
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
}

#ifdef BW_WORLD_ADAPTER
static const char* AppendCanonicalInlandPayload(const InlandTerrainDraw& inland,
        const unsigned char* source, DWORD count, std::vector<unsigned char>& output) {
    namespace payload = bw_canonical_inland_payload_v2;
    namespace topology = bw_canonical_inland_terrain_topology_v1;
    namespace generation = bw_primary_generation_v1;
    using DirectX::XMFLOAT3;
    using bw_shared_slope_field_v1::detail::NativeCellWidth;
    using bw_shared_slope_field_v1::detail::NativeHeightScale;
    using native_terrain_primary_v1::ReadCanonicalNative;
    static_assert(sizeof(TLVertex) == 32 && offsetof(TLVertex, diffuse) == 16 && offsetof(TLVertex, u) == 24);
    static_assert(sizeof(XMFLOAT3) == 12 && sizeof(TLVertex) - sizeof(float) == payload::VertexStride);
    static_assert(payload::CornerCount == topology::CornerCount);
    if (count > 65536u - payload::TailVertexCount ||
        output.size() != static_cast<std::size_t>(count) * payload::VertexStride) return "vertex-prefix";

    const auto& tile = *inland.tile;
    std::array<std::array<std::uint8_t, 8>, payload::CornerCount> corners;
    std::array<TLVertex, payload::CornerCount> staged;
    if (!ReadCanonicalNative(inland.nativeBlock, corners.data(), static_cast<unsigned>(sizeof(corners))))
        return "live-corners-unreadable";
    if (!ReadCanonicalNative(reinterpret_cast<std::uintptr_t>(source), staged.data(),
            static_cast<unsigned>(sizeof(staged)))) return "producer-vertices-unreadable";
    const bool paired15 = tile.block == block15_pair::Block;
    if (paired15 && (inland.drawBlock != inland.nativeBlock ||
        (inland.pairPass != block15_pair::BasePass && inland.pairPass != block15_pair::AtlasPass)))
        return "block15-pair-context";
    const bool block64 = tile.block == bw_inland_block64_atlas_v1::Block;
    const bool block16 = tile.block == bw_canonical_inland_block16_dry_data_v1::Block;
    const bool generatedInlandPage = (block16 || tile.block == 25u || tile.block == 26u) && inland.pageMode == 2u;
    const bool block53Atlas = tile.block == 53u && inland.pageMode == 1u;
    const bool block62Atlas = tile.block == 62u && inland.pageMode == 1u;
    const bool block63Atlas = tile.block == bw_canonical_inland_block63_v1::Block && inland.pageMode == 1u;
    std::array<std::array<std::uint8_t, 8>, payload::CornerCount> scratch;
    const bool checkScratch = (block64 || block63Atlas || block62Atlas || block53Atlas ||
        (tile.block == 26u && generatedInlandPage)) &&
        inland.drawBlock != inland.nativeBlock;
    if (checkScratch && !ReadCanonicalNative(inland.drawBlock, scratch.data(),
            static_cast<unsigned>(sizeof(scratch)))) return "scratch-corners-unreadable";
    const auto matching = [&](const std::array<std::uint8_t, 8>& corner, std::size_t i) {
        const auto flags = static_cast<std::uint16_t>(corner[6] | (std::uint16_t(corner[7]) << 8u));
        return corner[4] == tile.heights[i] && !((flags ^ tile.flags[i]) & topology::TopologyFlags);
    };
    for (std::size_t i = 0; i < corners.size(); ++i) {
        if (!matching(corners[i], i) || (checkScratch && !matching(scratch[i], i)))
            return "live-land1-corner-mismatch";
        if (!std::isfinite(staged[i].u) || !std::isfinite(staged[i].v)) return "producer-uv-not-finite";
        if (paired15) {
            if (std::fabs(staged[i].u - block15_pair::uv(i, true, inland.pairPass)) > 1e-6f ||
                std::fabs(staged[i].v - block15_pair::uv(i, false, inland.pairPass)) > 1e-6f)
                return "block15-pair-uv";
        } else if (block64 || block63Atlas || block62Atlas || block53Atlas || generatedInlandPage ||
            (tile.block == 54u && inland.pageMode == 1u)) {
            // Scalar 874AF0–874B3D. The same staged native TL records carry
            // per-corner native fog/diffuse and specular, including outcodes.
            const bool atlasPage = inland.pageMode == 1u;
            const float quadrant = block64 ? .75f : .25f;
            namespace target = bw_canonical_inland_block63_v1;
            const float atlasU = block53Atlas ? 0.f : block62Atlas ? .25f : block63Atlas ? target::AtlasU : quadrant;
            const float originU = atlasPage ? atlasU + 1.f / 255.f : 0.f;
            const float originV = atlasPage ? ((block62Atlas || block63Atlas) ? target::AtlasV : quadrant) + 1.f / 255.f : 0.f;
            const float step = atlasPage ? .2421875f / 16.f : 1.f / 16.f;
            const float u = originU + static_cast<float>(i % generation::CornerSide) * step;
            const float v = originV + static_cast<float>(i / generation::CornerSide) * step;
            if (std::fabs(staged[i].u - u) > 1e-6f || std::fabs(staged[i].v - v) > 1e-6f)
                return "inland-native-uv";
        }
    }

    const auto prefixBytes = output.size();
    try { output.resize(prefixBytes + payload::TailVertexCount * payload::VertexStride); }
    catch (...) { return "payload-allocation"; }
    auto* destination = output.data() + prefixBytes;
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const auto height = corners[i][4];
        const XMFLOAT3 position{
            static_cast<float>(tile.gridX * generation::CellSide + i / generation::CornerSide) * NativeCellWidth,
            height < 4u ? 0.f : static_cast<float>(height) * NativeHeightScale,
            static_cast<float>(tile.gridZ * generation::CellSide + i % generation::CornerSide) * NativeCellWidth};
        memcpy(destination, &position, sizeof(position));
        // 874AA0 initializes these attributes even when the corner is outcoded.
        memcpy(destination + sizeof(position), &staged[i].diffuse, sizeof(TLVertex) - offsetof(TLVertex, diffuse));
        destination += payload::VertexStride;
    }
    if (paired15) {
        const auto trailer = block15_pair::makeTrailer(count, inland.pairPass, inland.reverseWinding);
        memcpy(destination, &trailer, sizeof(trailer));
    } else {
        const auto trailer = payload::makeTrailer(count, tile.block, inland.reverseWinding);
        memcpy(destination, &trailer, sizeof(trailer));
    }
    return nullptr;
}

// Refusals of world conversion, tallied by reason and by the game's calling
// address so the draws that stay in screen space (and are skipped by Remix)
// can be identified. Summarised with the counters every 600 frames.
static thread_local void* ConversionCaller = nullptr;
struct RefusalTally { const char* reason; void* caller; LONG count; float a, b, c; };
static RefusalTally RefusalTallies[64];
static SRWLOCK RefusalLock = SRWLOCK_INIT;
static void LogConversionRefusal(const char* reason, float a = 0, float b = 0, float c = 0) {
    AcquireSRWLockExclusive(&RefusalLock);
    for (auto& t : RefusalTallies) {
        if (t.reason == reason && t.caller == ConversionCaller) { ++t.count; break; }
        if (!t.reason) { t = {reason, ConversionCaller, 1, a, b, c}; break; }
    }
    ReleaseSRWLockExclusive(&RefusalLock);
}
static void WriteRefusalTallies(FILE* file) {
    AcquireSRWLockShared(&RefusalLock);
    fprintf(file, ",\"refusals\":[");
    bool first = true;
    for (const auto& t : RefusalTallies) {
        if (!t.reason) break;
        fprintf(file, "%s{\"reason\":\"%s\",\"caller\":\"%p\",\"count\":%ld,\"example\":[%.6g,%.6g,%.6g]}",
            first ? "" : ",", t.reason, t.caller, t.count, t.a, t.b, t.c);
        first = false;
    }
    fprintf(file, "]");
    ReleaseSRWLockShared(&RefusalLock);
}
// The game's own CPU camera, read from runblack.exe 1.42 globals. Its transform
// for screen-space vertices (decompiled at 0x840530 and used by the landscape):
//   Xv,Yv,W = [x y z] * R + t            view 3x4 at 0xEA1D28 (rows R0..R2, t)
//   sx  = (cotX * Xv / W + 1) * halfW     cotX 0xE83A00, halfW 0xE839F0
//   sy  = halfH * (1 - cotY * Yv / W)     cotY 0xE83A04, halfH 0xE839F4
//   rhw = near / W,  z = 1 - rhw          near 0xE839E0
// Inverting exactly this (rather than the D3D device matrices, which need not be
// the camera these vertices were made with) puts converted geometry in true
// world coordinates, the same space as the landscape data.
struct CpuCamera {
    float r[9], t[3], inv[9];
    float cotX, cotY, halfW, halfH, nearPlane;
    float invHalfW = 0.f, invHalfH = 0.f, invCotX = 0.f, invCotY = 0.f;
    D3DMATRIX viewMatrix = {}, projMatrix = {};
    float determinant = 0;   // of the view rotation; the sea reflection does not mirror it (see reflection_pass)
    bool valid = false;
    static const CpuCamera& Read() {
        struct RawKey {
            float m[12];
            float cotX, cotY, halfW, halfH, nearPlane;
        };
        RawKey now;
        memcpy(now.m, reinterpret_cast<const void*>(0x00ea1d28), sizeof(now.m));
        now.cotX = *reinterpret_cast<const float*>(0x00e83a00);
        now.cotY = *reinterpret_cast<const float*>(0x00e83a04);
        now.halfW = *reinterpret_cast<const float*>(0x00e839f0);
        now.halfH = *reinterpret_cast<const float*>(0x00e839f4);
        now.nearPlane = *reinterpret_cast<const float*>(0x00e839e0);
        static thread_local bool haveCache = false;
        static thread_local RawKey cachedKey = {};
        static thread_local CpuCamera cachedCam = {};
        if (haveCache && memcmp(&now, &cachedKey, sizeof(RawKey)) == 0) return cachedCam;
        CpuCamera c;
        for (int i = 0; i < 9; ++i) c.r[i] = now.m[i];
        for (int i = 0; i < 3; ++i) c.t[i] = now.m[9 + i];
        c.cotX = now.cotX; c.cotY = now.cotY; c.halfW = now.halfW; c.halfH = now.halfH; c.nearPlane = now.nearPlane;
        const float* a = c.r;
        const float det = a[0] * (a[4] * a[8] - a[5] * a[7]) - a[1] * (a[3] * a[8] - a[5] * a[6]) + a[2] * (a[3] * a[7] - a[4] * a[6]);
        c.determinant = det;
        bool finite = std::isfinite(det) && std::abs(det) > 1e-6f;
        for (float v : {c.cotX, c.cotY, c.halfW, c.halfH, c.nearPlane}) finite = finite && std::isfinite(v) && v > 0;
        if (finite) {
            const float d = 1.f / det;
            c.inv[0] = (a[4] * a[8] - a[5] * a[7]) * d; c.inv[1] = (a[2] * a[7] - a[1] * a[8]) * d; c.inv[2] = (a[1] * a[5] - a[2] * a[4]) * d;
            c.inv[3] = (a[5] * a[6] - a[3] * a[8]) * d; c.inv[4] = (a[0] * a[8] - a[2] * a[6]) * d; c.inv[5] = (a[2] * a[3] - a[0] * a[5]) * d;
            c.inv[6] = (a[3] * a[7] - a[4] * a[6]) * d; c.inv[7] = (a[1] * a[6] - a[0] * a[7]) * d; c.inv[8] = (a[0] * a[4] - a[1] * a[3]) * d;
            c.invHalfW = 1.f / c.halfW;
            c.invHalfH = 1.f / c.halfH;
            c.invCotX = 1.f / c.cotX;
            c.invCotY = 1.f / c.cotY;
            c.viewMatrix._11 = c.r[0]; c.viewMatrix._12 = c.r[1]; c.viewMatrix._13 = c.r[2];
            c.viewMatrix._21 = c.r[3]; c.viewMatrix._22 = c.r[4]; c.viewMatrix._23 = c.r[5];
            c.viewMatrix._31 = c.r[6]; c.viewMatrix._32 = c.r[7]; c.viewMatrix._33 = c.r[8];
            c.viewMatrix._41 = c.t[0]; c.viewMatrix._42 = c.t[1]; c.viewMatrix._43 = c.t[2]; c.viewMatrix._44 = 1.f;
            constexpr float FarPlane = 5000.f;
            c.projMatrix._11 = c.cotX; c.projMatrix._22 = c.cotY;
            c.projMatrix._33 = FarPlane / (FarPlane - c.nearPlane); c.projMatrix._34 = 1.f;
            c.projMatrix._43 = -c.projMatrix._33 * c.nearPlane;
            c.valid = true;
        }
        cachedKey = now;
        cachedCam = c;
        haveCache = true;
        return cachedCam;
    }
    // Screen vertex back to world. depthW overrides W (used for vertices at infinity).
    bool Unproject(float sx, float sy, float rhw, float depthW, float out[3]) const {
        const float w = depthW > 0 ? depthW : (rhw > 0 ? nearPlane / rhw : 0.f);
        if (!(w > 0) || !std::isfinite(w)) return false;
        const float vx = (sx * invHalfW - 1.f) * w * invCotX - t[0];
        const float vy = (1.f - sy * invHalfH) * w * invCotY - t[1];
        const float vz = w - t[2];
        out[0] = vx * inv[0] + vy * inv[3] + vz * inv[6];
        out[1] = vx * inv[1] + vy * inv[4] + vz * inv[7];
        out[2] = vx * inv[2] + vy * inv[5] + vz * inv[8];
        return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
    }
    // The pixel ray through (sx, sy) cast onto the sea, world y = 0 (the game
    // finds its sea rows the same way, 0x81B370). Rays that miss the plane or
    // meet it beyond SeaRadius (above or near the horizon) are placed on the
    // plane at SeaRadius in the ray's horizontal direction, so the strip stays
    // one flat surface out to the horizon. `up` is the normal's y: +1 seen
    // from above, -1 from below.
    static constexpr float SeaRadius = 40000.f;
    bool OntoSeaPlane(float sx, float sy, float out[3], float& up) const {
        const float dv[3] = {(sx * invHalfW - 1.f) * invCotX, (1.f - sy * invHalfH) * invCotY, 1.f};
        float origin[3], dir[3];
        for (int j = 0; j < 3; ++j) {
            origin[j] = -(t[0] * inv[0 * 3 + j] + t[1] * inv[1 * 3 + j] + t[2] * inv[2 * 3 + j]);
            dir[j] = dv[0] * inv[0 * 3 + j] + dv[1] * inv[1 * 3 + j] + dv[2] * inv[2 * 3 + j];
        }
        const float plane = sea_surface::level - (SeaFloorActive ? sea_surface::floorDepth : 0.f);
        const float h = origin[1] - plane;
        up = h >= 0 ? 1.f : -1.f;
        const float along = std::abs(dir[1]) > 1e-9f ? -h / dir[1] : -1.f;
        float hx = dir[0], hz = dir[2];
        const float flat = std::sqrt(hx * hx + hz * hz);
        if (!(flat > 1e-9f) || !std::isfinite(flat)) return false;
        float reach = along > 0 && std::isfinite(along) ? along * flat : SeaRadius;
        if (reach > SeaRadius) reach = SeaRadius;
        hx /= flat; hz /= flat;
        out[0] = origin[0] + hx * reach; out[1] = plane; out[2] = origin[2] + hz * reach;
        return std::isfinite(out[0]) && std::isfinite(out[2]);
    }
    const D3DMATRIX& View() const { return viewMatrix; }
    // Same mapping as the CPU transform: NDC x = cotX*Xv/W, y = cotY*Yv/W.
    const D3DMATRIX& Projection() const { return projMatrix; }
};
static bool MarkSkyViewport = true;   // render-bridge.ini [diagnostics] sky_viewport=0 turns sky marking off
static bool UseCpuCamera = true;   // render-bridge.ini [diagnostics] cpu_camera=0 restores device-matrix conversion

// Diagnostic: around frame 1500, log converted world positions of a few
// landscape-dispatcher draws (caller 0x82F919) together with the game's render
// camera, to check reconstruction scale against the landscape grid (10 units).
static volatile LONG ConvertedSamples = 0, FlatSamples = 0;
static LONG LowerLogMax = 0; static volatile LONG LowerLogged = 0;   // [diagnostics] lower_log=N
static thread_local bool terrain_mesh_pending_shore = false;   // the shore cells of a mesh-drawn block are on the pre-mesh path
// [effects] (19 Nov 2026): the influence ring, the game's player-coloured boundary strip
// (one indexed draw a frame, ~700 screen vertices, texture alpha up to ~0.47, diffuse = the
// player colour), drawn by 0x81C5B6 from 0x826F85 (DIP parents at +0x30 and +0x50; frame dump
// of 19 Nov). Converted to world space it lies on the sea plane and on the game's coarse
// ground, so Remix met it and the water or the bridge's smoother ground in random order:
// patches of pink dots on the sea and smears on land.
//   ring_lift=H: the converted ring is raised H world units (0 = as drawn, old).
//   ring_additive=1: drawn with additive blending (source alpha, one), which Remix renders
//     as an emissive glow (rtx.enableEmissiveBlendModeTranslation) instead of a lit,
//     shadowed translucent layer. 0 = the game's alpha blend (old).
static bool SafeCopy(void* out, const void* in, size_t bytes);
namespace terrain_mesh { static float DrawnHeight(float x, float z); }
// [objects] foreground_floor (see namespace foreground).
void foreground::Note(float x, float y, float z, const float eye[3]) {
    // The whole sight line from the eye to the moved point must stay above the floor, not only the ground under
    // the point: from the cutscene's low camera (2.4 above the beach) the advisors, held above the ground under
    // them, were still hidden behind the sand between them and the eye (launch cutscene-L6). Marched in 12 steps
    // along the line to the unmoved point; every 8th noted vertex (callers note every 8th) is enough for the bound.
    static LONG calls = 0;
    if ((++calls & 7) != 0) return;
    if (!(floorMargin > 0.f)) return;
    const int steps = 12;
    float last = 0.f;
    for (int k = 1; k <= steps; ++k) {
        const float t = float(k) / steps;
        const float qx = eye[0] + (x - eye[0]) * t, qy = eye[1] + (y - eye[1]) * t, qz = eye[2] + (z - eye[2]) * t;
        float floor = sea_surface::level;
        const float g = terrain_mesh::DrawnHeight(qx, qz);
        if (std::isfinite(g)) floor = (std::max)(floor, g);
        if (qy < floor + floorMargin) break;
        last = t;
    }
    if (last < 1.f && last < need) need = (std::max)(last, 1.f / (2 * steps));
}
void foreground::Frame() {
    if (!(floorMargin > 0.f) || !(scale > 0.f)) { now = scale; need = 1e30f; return; }
    const float target = (std::max)(.05f * scale, (std::min)(scale, need * .95f));
    if (!(now > 0.f) || target < now) now = target;
    else now = (std::min)(target, now + .01f * scale);
    if (now < scale) InterlockedIncrement(&lowered);
    need = 1e30f;
}
// [effects] ring_light (27 Nov 2026, engine "ring + gate"): the influence ring casts a soft red light. Defined after fire_lights.
namespace ring_light { static bool enabled = false; static void Collect(float x, float z, float ground); static void Lights(IDirect3DDevice7* device); }
// [effects] ring_glow (28 Nov 2026, engine "ring light" round 2): a soft red glow on the ground along the ring. Defined after ring_light.
namespace ring_glow { static bool enabled = false; static void Collect(D3DPRIMITIVETYPE type, const unsigned char* v, DWORD stride, DWORD count, const std::vector<unsigned char>& used, const WORD* indices, DWORD indexCount, DWORD colourOffset); static void Draw(IDirect3DDevice7* device); }
namespace influence_ring {
static float lift = 0.f;
// ring_height=F (20 Nov 2026): the ring is a curtain standing about 20 units up from the ground
// (its bottom row transparent, the alpha rising toward the top; ring_log), which the high camera
// sees as a band and a near camera as a tall ribbon. Its height above the drawn ground (the sea
// at 0) is scaled by F, so the band narrows and nothing towers near the camera. 1 = as the game.
static float height = 1.f;
static bool additive = false;
static bool hide = false;   // diagnostic (perf phase 11): the ring not drawn
// ring_untextured=1: the ring drawn from its vertex colour and alpha alone (the game fades the
// strip's alpha across its width), so it reads as a soft band instead of the blotchy cloud
// texture that, tinted the player's colour, made pink patches and dots. 0 = textured (old).
static bool untextured = false;
// 20 Nov 2026: the ring toward the game's own look (a soft, wispy boundary in the player's colour):
// ring_alpha=F scales the strip's vertex alpha (1 = as the game); ring_colour=RRGGBB replaces its
// vertex colour (empty = the game's 0xFF4646, which reads pink once lit or added to the water);
// ring_soft_texture=1 keeps the cloud texture only as a brightness modulation of the vertex
// colour (colour = texture x vertex colour, alpha = vertex alpha alone: the texture's alpha speckle
// is left out); ring_mark=1 sets texture factor 0xFFFEFDF6 so the renderer (rtx.bwRingEmissive)
// lets the alpha-blended ring glow in its colour. All default off (old).
static float alphaScale = 1.f;
// ring_sea_alpha=F (24 Nov 2026): where the ground under a ring vertex lies at or below the sea
// (the drawn ground below 0.5, or none), its alpha is scaled by F. The game draws the ring as a
// faint curtain that reads on the land; laid over open water, lit red and glowing, it became a
// bright red arc across the sea from the high camera. 1 = as the land (old).
static float seaAlpha = 1.f;
static LONG logVertices = 0;   // [effects] ring_log=N: the first N converted ring vertices logged (position, screen, alpha, uv)
static bool colourSet = false;
static DWORD colour = 0;
static bool softTexture = false, mark = false;
static thread_local bool converting = false;   // read by ConvertedDraw::Prepare (colour and alpha)
static volatile LONG draws = 0;
static thread_local float convertLift = 0.f;   // read by ConvertedDraw::Prepare
static bool Recognise(void* caller, const void* returnSlot) {
    if ((lift <= 0.f && !additive && !hide && !untextured && alphaScale == 1.f && seaAlpha == 1.f && height == 1.f && !colourSet && !softTexture && !mark && logVertices <= 0 && !ring_light::enabled && !ring_glow::enabled) || caller != reinterpret_cast<void*>(0x0082f919)) return false;
    DWORD parent = 0, grand = 0;
    if (!StackReadDword(returnSlot, 0x30u, parent) || parent != 0x0081c5b6u) return false;
    return StackReadDword(returnSlot, 0x50u, grand) && grand == 0x00826f85u;
}
struct Scope {
    IDirect3DDevice7* device = nullptr, *textureDevice = nullptr;
    IDirectDrawSurface7* texture = nullptr;
    DWORD dest = 0, colorOp = 0, colorArg = 0, alphaOp = 0, alphaArg = 0, alphaArg2 = 0, factor = 0;
    IDirect3DDevice7* softDevice = nullptr, *markDevice = nullptr;
    Scope(IDirect3DDevice7* d, void* caller, const void* returnSlot) {
        if (!Recognise(caller, returnSlot)) return;
        InterlockedIncrement(&draws);
        convertLift = lift;
        converting = true;
        if (mark && SUCCEEDED(d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &factor)) &&
            SUCCEEDED(d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEFDF6u))) markDevice = d;
        if (softTexture && !untextured) {
            d->GetTextureStageState(0, D3DTSS_COLOROP, &colorOp); d->GetTextureStageState(0, D3DTSS_COLORARG1, &colorArg);
            d->GetTextureStageState(0, D3DTSS_ALPHAOP, &alphaOp); d->GetTextureStageState(0, D3DTSS_ALPHAARG1, &alphaArg);
            d->GetTextureStageState(0, D3DTSS_ALPHAARG2, &alphaArg2);
            d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE); d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
            d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
            softDevice = d;
        }
        if (additive && SUCCEEDED(d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dest)) &&
            SUCCEEDED(d->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE))) device = d;
        if (untextured && SUCCEEDED(d->GetTexture(0, &texture))) {
            d->GetTextureStageState(0, D3DTSS_COLOROP, &colorOp); d->GetTextureStageState(0, D3DTSS_COLORARG1, &colorArg);
            d->GetTextureStageState(0, D3DTSS_ALPHAOP, &alphaOp); d->GetTextureStageState(0, D3DTSS_ALPHAARG1, &alphaArg);
            d->SetTexture(0, nullptr);
            d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
            d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
            textureDevice = d;
        }
    }
    ~Scope() {
        convertLift = 0.f;
        converting = false;
        if (markDevice) markDevice->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, factor);
        if (softDevice) {
            softDevice->SetTextureStageState(0, D3DTSS_COLOROP, colorOp); softDevice->SetTextureStageState(0, D3DTSS_COLORARG1, colorArg);
            softDevice->SetTextureStageState(0, D3DTSS_ALPHAOP, alphaOp); softDevice->SetTextureStageState(0, D3DTSS_ALPHAARG1, alphaArg);
            softDevice->SetTextureStageState(0, D3DTSS_ALPHAARG2, alphaArg2);
        }
        if (device) device->SetRenderState(D3DRENDERSTATE_DESTBLEND, dest);
        if (textureDevice) {
            textureDevice->SetTexture(0, texture);
            textureDevice->SetTextureStageState(0, D3DTSS_COLOROP, colorOp); textureDevice->SetTextureStageState(0, D3DTSS_COLORARG1, colorArg);
            textureDevice->SetTextureStageState(0, D3DTSS_ALPHAOP, alphaOp); textureDevice->SetTextureStageState(0, D3DTSS_ALPHAARG1, alphaArg);
        }
        if (texture) texture->Release();
    }
};
} // namespace influence_ring
static LONG FrameDumpAt = 0;   // render-bridge.ini [dump] frame=N: log every draw of frame N
namespace bw_capture { LONG CameraFrameNow(); void SceneTick(); }
// [diag] hide=MASK@A-B,MASK@C-D,... (diagnostic, 5 Dec 2026): in these capture camera frames the draws of
// the classes in MASK are left out, to tell in one launch which draw a picture fault is: 1 landscape draws
// the bridge's mesh did not take (the game's own triangles), 2 the shore remainder of mesh-drawn landscape
// draws (and the mesh's near fill), 4 the bridge's landscape mesh, 8 the seabed mesh, 16 the sea plane/grid,
// 32 objects drawn whole, 64 other draws of the object/landscape dispatcher 0x82F919 (not sky, not mist,
// not landscape, not whole objects), 128 draws of any other caller (not sea, not sky). Unset = nothing hidden.
namespace diag_hide {
static LONG from[64] = {}, to[64] = {}; static unsigned mask[64] = {}; static int count = 0;
static LONG originalFrom[32] = {}, originalTo[32] = {}; static DWORD originalAddr[32] = {}; static int originalCount = 0;
static bool On(unsigned bit) {
    if (!count) return false;
    const LONG camera = bw_capture::CameraFrameNow();
    for (int k = 0; k < count; ++k) if ((mask[k] & bit) && camera >= from[k] && camera <= to[k]) return true;
    return false;
}
static void Configure(const wchar_t* configuration) {
    static wchar_t text[2048] = {};
    GetPrivateProfileStringW(L"diag", L"hide", L"", text, 2048, configuration);
    count = 0;
    for (wchar_t* p = text; *p && count < 64;) {
        wchar_t* end = nullptr;
        const unsigned long m = wcstoul(p, &end, 0);
        if (end == p || *end != L'@') { ++p; continue; }
        p = end + 1;
        const long a = wcstol(p, &end, 10);
        if (end == p || *end != L'-') { p = end == p ? p + (*p ? 1 : 0) : end; continue; }
        p = end + 1;
        const long b = wcstol(p, &end, 10);
        if (end == p) { if (*p) ++p; continue; }
        p = end;
        mask[count] = unsigned(m); from[count] = a; to[count] = b; ++count;
    }
    // hide_original=ADDR@A-B,... (diagnostic, 12 Dec 2026, fields): in [compare] original frames of camera frames A..B,
    // draws whose Direct3D caller, or whose return address at +0x28/+0x2C/+0x30/+0x34 from the DIP return slot, is
    // ADDR (hex) are left out: which game draw carries a thing in the 2001 picture.
    GetPrivateProfileStringW(L"diag", L"hide_original", L"", text, 2048, configuration);
    originalCount = 0;
    for (wchar_t* p = text; *p && originalCount < 32;) {
        wchar_t* end = nullptr;
        const unsigned long v = wcstoul(p, &end, 16);
        if (end == p || *end != L'@') { ++p; continue; }
        p = end + 1;
        const long a = wcstol(p, &end, 10);
        if (end == p || *end != L'-') { p = end == p ? p + (*p ? 1 : 0) : end; continue; }
        p = end + 1;
        const long b = wcstol(p, &end, 10);
        if (end == p) { if (*p) ++p; continue; }
        p = end;
        originalAddr[originalCount] = DWORD(v); originalFrom[originalCount] = a; originalTo[originalCount] = b; ++originalCount;
    }
}
static bool OriginalOn(void* caller, const void* returnSlot) {
    if (!originalCount) return false;
    const LONG camera = bw_capture::CameraFrameNow();
    DWORD parents[4] = {};
    for (int s = 0; s < 4; ++s) SafeCopy(&parents[s], static_cast<const unsigned char*>(returnSlot) + 0x28 + 4 * s, 4);
    for (int k = 0; k < originalCount; ++k) {
        if (camera < originalFrom[k] || camera > originalTo[k]) continue;
        if (DWORD(uintptr_t(caller)) == originalAddr[k]) return true;
        for (int s = 0; s < 4; ++s) if (parents[s] == originalAddr[k]) return true;
    }
    return false;
}
}
// [dump] camera_frames=a,b,...: also log every draw of the first bridge frame at each of these capture camera frames.
static LONG DumpCameraFrames[16] = {};
static int DumpCameraCount = 0;
static bool DumpNow = false;   // this bridge frame is dumped (set at BeginScene)
static void UpdateDumpNow(LONG frame) {
    DumpNow = FrameDumpAt && frame == FrameDumpAt;
    static LONG dumpedCamera = -1;
    const LONG camera = bw_capture::CameraFrameNow();
    for (int i = 0; i < DumpCameraCount && !DumpNow; ++i)
        if (DumpCameraFrames[i] == camera && dumpedCamera != camera) { DumpNow = true; dumpedCamera = camera; }
    if (DumpNow && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"dump-frame\",\"frame\":%ld,\"camera_frame\":%ld}\n", frame, camera);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
}
static thread_local LONG DumpSequence = 0;
static void LogConvertedSample(const unsigned char* data, DWORD stride, DWORD count, const std::vector<unsigned char>& used) {
    if (Frames < 1500 || !LogFile) return;
    const bool wantFlat = FlatSamples < 10;
    const bool wantSample = ConversionCaller == reinterpret_cast<void*>(0x0082f919) && ConvertedSamples < 60;
    if (!DumpNow && !wantFlat && !wantSample) return;
    if (DumpNow) {   // one whole frame: every converted draw with caller and extents
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (DWORD i = 0; i < count; ++i) if (used[i]) {
            const float* p = reinterpret_cast<const float*>(data + i * stride);
            for (int k = 0; k < 3; ++k) { lo[k] = (std::min)(lo[k], p[k]); hi[k] = (std::max)(hi[k], p[k]); }
        }
        const DWORD diffuse = *reinterpret_cast<const DWORD*>(data + 12);
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"frame-draw\",\"seq\":%ld,\"caller\":\"%p\",\"count\":%lu,\"x\":[%.1f,%.1f],\"y\":[%.2f,%.2f],\"z\":[%.1f,%.1f],\"diffuse\":\"%08lx\"}\n",
            DumpSequence, ConversionCaller, count, lo[0], hi[0], lo[1], hi[1], lo[2], hi[2], diffuse);
        ReleaseSRWLockExclusive(&LogLock);
    }
    if (wantFlat) {   // Large flat draws from any caller (the sea): log their height and extent.
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (DWORD i = 0; i < count; ++i) if (used[i]) {
            const float* p = reinterpret_cast<const float*>(data + i * stride);
            for (int k = 0; k < 3; ++k) { lo[k] = (std::min)(lo[k], p[k]); hi[k] = (std::max)(hi[k], p[k]); }
        }
        const bool waterBlock = ConversionCaller == reinterpret_cast<void*>(0x0082f919) && std::abs(hi[1]) < .01f && std::abs(lo[1]) < .01f;
        if (!waterBlock && hi[1] - lo[1] < 1.f && (hi[0] - lo[0] > 15.f || hi[2] - lo[2] > 15.f) && InterlockedIncrement(&FlatSamples) <= 10) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"flat-sample\",\"frame\":%ld,\"caller\":\"%p\",\"count\":%lu,\"y\":[%.3f,%.3f],\"x\":[%.1f,%.1f],\"z\":[%.1f,%.1f]}\n",
                Frames, ConversionCaller, count, lo[1], hi[1], lo[0], hi[0], lo[2], hi[2]);
            fflush(LogFile);
            ReleaseSRWLockExclusive(&LogLock);
        }
    }
    if (!wantSample) return;
    if (InterlockedIncrement(&ConvertedSamples) > 60) return;
    const float* camera = reinterpret_cast<const float*>(0x00ea1db8);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"converted-sample\",\"frame\":%ld,\"camera\":[%.3f,%.3f,%.3f],\"vertices\":[", Frames, camera[0], camera[1], camera[2]);
    int written = 0;
    for (DWORD i = 0; i < count && written < 12; ++i) {
        if (!used[i]) continue;
        const float* p = reinterpret_cast<const float*>(data + i * stride);
        fprintf(LogFile, "%s[%.3f,%.3f,%.3f]", written ? "," : "", p[0], p[1], p[2]);
        ++written;
    }
    fprintf(LogFile, "]}\n");
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
// The game submits the sky with every vertex at infinity (z = 1, rhw = 0).
// Such vertices are unprojected at this depth instead, which with the game's
// near 3.5 / far 5000 projection is roughly 2,900 units along the view ray.
constexpr float InfiniteVertexDepth = 0.9995f;
static inline bool IsInfiniteVertex(const TLVertex& point) {
    return point.z == 1.f && point.rhw == 0.f && std::isfinite(point.x) && std::isfinite(point.y);
}
// Smooth terrain normals. The game's landscape draws carry no normals, so
// Remix shaded each triangle flat. Every converted landscape vertex lies on
// the 10-unit landscape grid, so heights seen in any landscape draw (never
// the sea-reflection pass, which draws y = -h; see reflection_pass) are kept
// in one grid cache for the whole land, and a vertex normal is the central
// difference of its neighbours' heights. Block edges match once both blocks have been seen.
// render-bridge.ini [terrain] normals=0 turns it off.
static thread_local bool TerrainMarkActive = false;
static volatile LONG TerrainMarkedDraws = 0, TerrainNormalDraws = 0;
namespace forest_trees { static void ResetForLand(); }
namespace terrain_heights {
static bool enabled = true;
static const int Side = 32 * 16 + 1;          // 32 blocks of 16 cells per land axis
static const float Cell = 10.f;
static float heights[Side * Side];
static bool initialised = false;
static void Init() { if (!initialised) { for (float& h : heights) h = NAN; initialised = true; } }
static bool Grid(float x, float z, int& gx, int& gz) {
    gx = int(std::lround(x / Cell)); gz = int(std::lround(z / Cell));
    return gx >= 0 && gz >= 0 && gx < Side && gz < Side &&
        std::abs(x - gx * Cell) < .05f && std::abs(z - gz * Cell) < .05f;
}
static float At(int gx, int gz) {
    return gx >= 0 && gz >= 0 && gx < Side && gz < Side ? heights[gz * Side + gx] : NAN;
}
// The whole land's heights straight from the game's block data (runblack 1.42,
// docs/GAME_TERRAIN_CULLING_SEA_SKY_20261116.md): block pointers
// [0xE9C564 + 4*i], i = 1..[0xE9CD70]-1; 17x17 cells of 8 bytes, altitude byte
// at +4, cell (r,c) at world x = [+0x90C] + 10r, z = [+0x910] + 10c (floats);
// y = altitude * [0xC3720C] (negated during the reflection pass). With it a
// vertex's neighbours are known before they are drawn, so normals do not
// change when new terrain comes into view. Draws still record what they show.
static LONG filledCount = 0;
static DWORD filledFirst = 0;
static float filledScale = 0;
static int filledBlocks = 0;
static volatile LONG recorded = 0, mismatched = 0;
static int FillFromGame() {
    int blocks = 0;
    bool landChanged = false;
    __try {
        const LONG count = *reinterpret_cast<const volatile LONG*>(0x00e9cd70);
        float scale = *reinterpret_cast<const volatile float*>(0x00c3720c);
        if (scale < 0) scale = -scale;
        if (count <= 1 || count > 1025 || !(scale > 0.01f && scale < 10.f)) return 0;
        const DWORD first = *reinterpret_cast<const volatile DWORD*>(0x00e9c564 + 4);
        if (count == filledCount && first == filledFirst) return filledBlocks;
        const bool hadLand = filledCount != 0 || filledFirst != 0;
        for (LONG i = 1; i < count; ++i) {
            const unsigned char* block = *reinterpret_cast<const unsigned char* const*>(0x00e9c564 + 4 * i);
            if (!block) continue;
            const float x0 = *reinterpret_cast<const float*>(block + 0x90c);
            const float z0 = *reinterpret_cast<const float*>(block + 0x910);
            if (!std::isfinite(x0) || !std::isfinite(z0)) continue;
            const int bx = int(std::lround(x0 / Cell)), bz = int(std::lround(z0 / Cell));
            for (int r = 0; r < 17; ++r) for (int c = 0; c < 17; ++c) {
                const int gx = bx + r, gz = bz + c;
                if (gx < 0 || gz < 0 || gx >= Side || gz >= Side) continue;
                heights[gz * Side + gx] = block[8 * (r * 17 + c) + 4] * scale;
            }
            ++blocks;
        }
        filledCount = count; filledFirst = first; filledScale = scale; filledBlocks = blocks;
        landChanged = hadLand;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    if (landChanged) forest_trees::ResetForLand();
    return blocks;
}
static bool fromGame = true;   // [terrain] heights_from_game=0: only what draws record
// Seabed ([sea] seabed_depth > 0). The game's sea floor is flat at sea level
// (altitude 0), in the plane of the sea itself, so a see-through sea had
// nothing under it. Ground below [sea] seabed_shore (world height) is lowered
// by depth * (1 - exp(-d / seabed_reach)), d the distance (world units) to
// the nearest grid point at or above seabed_shore, faded in from the shore
// height to sea level. One rule from the whole land's height field, so every
// land gets shallows along its coasts deepening out to sea. Normals follow
// the lowered ground.
static float seabedDepth = 0.f, seabedReach = 120.f, seabedShore = 1.f;
// [sea] lake_depth (see seabed_mesh::lakeDepth): the bed of water enclosed by land is lowered by
// at least this much too (the distance-from-land rule left the Land 1 lake 3-10 units deep, and the
// renderer's clear shallows showed its sand bed: a dry-looking lake).
static float lakeLower = 0.f;
static float seabed[Side * Side];
static LONG seabedCount = -1;
static DWORD seabedFirst = 0;
static void BuildSeabed() {
    if (!(seabedDepth > 0) || (seabedCount == filledCount && seabedFirst == filledFirst)) return;
    // Two-pass chamfer distance (10 / 14 per step) to grid points on land.
    static float d[Side * Side];
    const float far_ = 1e9f;
    // Grid points without a block are open sea (the game has no block there).
    for (int i = 0; i < Side * Side; ++i) d[i] = std::isfinite(heights[i]) && heights[i] >= seabedShore ? 0.f : far_;
    const float a = Cell, b = Cell * 1.41421356f;
    for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x) {
        float& v = d[z * Side + x];
        if (x > 0) v = (std::min)(v, d[z * Side + x - 1] + a);
        if (z > 0) {
            v = (std::min)(v, d[(z - 1) * Side + x] + a);
            if (x > 0) v = (std::min)(v, d[(z - 1) * Side + x - 1] + b);
            if (x + 1 < Side) v = (std::min)(v, d[(z - 1) * Side + x + 1] + b);
        }
    }
    for (int z = Side - 1; z >= 0; --z) for (int x = Side - 1; x >= 0; --x) {
        float& v = d[z * Side + x];
        if (x + 1 < Side) v = (std::min)(v, d[z * Side + x + 1] + a);
        if (z + 1 < Side) {
            v = (std::min)(v, d[(z + 1) * Side + x] + a);
            if (x + 1 < Side) v = (std::min)(v, d[(z + 1) * Side + x + 1] + b);
            if (x > 0) v = (std::min)(v, d[(z + 1) * Side + x - 1] + b);
        }
    }
    for (int i = 0; i < Side * Side; ++i) {
        const float h = std::isfinite(heights[i]) ? heights[i] : 0.f;
        if (h >= seabedShore || d[i] >= far_) { seabed[i] = 0.f; continue; }
        const float t = (std::min)(1.f, (std::max)(0.f, (seabedShore - h) / seabedShore));
        seabed[i] = seabedDepth * (1.f - std::exp(-d[i] / (std::max)(seabedReach, 1.f))) * t * t * (3.f - 2.f * t);
    }
    if (lakeLower > 0) {
        // Wet points (below the shore height) not connected to the grid's edge: lakes.
        static unsigned char open[Side * Side];
        memset(open, 0, sizeof(open));
        std::vector<int> stack;
        auto wet = [&](int i) { const float h = std::isfinite(heights[i]) ? heights[i] : 0.f; return h < seabedShore; };
        for (int k = 0; k < Side; ++k) {
            const int edge[4] = {k, (Side - 1) * Side + k, k * Side, k * Side + Side - 1};
            for (int i : edge) if (wet(i) && !open[i]) { open[i] = 1; stack.push_back(i); }
        }
        while (!stack.empty()) {
            const int p = stack.back(); stack.pop_back();
            const int x = p % Side, z = p / Side;
            const int nb[4] = {x + 1 < Side ? p + 1 : -1, x > 0 ? p - 1 : -1, z + 1 < Side ? p + Side : -1, z > 0 ? p - Side : -1};
            for (int q : nb) if (q >= 0 && !open[q] && wet(q)) { open[q] = 1; stack.push_back(q); }
        }
        for (int i = 0; i < Side * Side; ++i) if (wet(i) && !open[i]) {
            const float h = std::isfinite(heights[i]) ? heights[i] : 0.f;
            const float t = (std::min)(1.f, (std::max)(0.f, (seabedShore - h) / seabedShore));
            seabed[i] = (std::max)(seabed[i], lakeLower * t * t * (3.f - 2.f * t));
        }
    }
    seabedCount = filledCount; seabedFirst = filledFirst;
}
// Off the land's grid the game still draws sea-level ground out to the
// horizon (no block data there): it is open sea, at the full depth. Left at
// sea level it lay in the plane of the water and showed through it as dark
// shapes and dotted rows on the far sea.
static float SeabedAt(int gx, int gz) {
    if (!(seabedDepth > 0)) return 0.f;
    return gx >= 0 && gz >= 0 && gx < Side && gz < Side ? seabed[gz * Side + gx] : seabedDepth;
}
// Lowering anywhere: bilinear between the surrounding grid points.
static float SeabedAtWorld(float x, float z) {
    if (!(seabedDepth > 0) || seabedCount < 0) return 0.f;
    const float fx = x / Cell, fz = z / Cell;
    const int x0 = int(std::floor(fx)), z0 = int(std::floor(fz));
    const float tx = fx - x0, tz = fz - z0;
    return (1 - tx) * (1 - tz) * SeabedAt(x0, z0) + tx * (1 - tz) * SeabedAt(x0 + 1, z0) +
        (1 - tx) * tz * SeabedAt(x0, z0 + 1) + tx * tz * SeabedAt(x0 + 1, z0 + 1);
}
static void Record(float x, float y, float z, LONG& localRecorded, LONG& localMismatched) {
    int gx, gz;
    if (!Grid(x, z, gx, gz) || !std::isfinite(y)) return;
    float& cached = heights[gz * Side + gx];
    ++localRecorded;
    if (std::isfinite(cached) && std::abs(cached - y) > .02f) ++localMismatched;
    cached = y;
}
// Normal at a grid vertex from the cached neighbours (one-sided where missing).
static float Ground(int gx, int gz) { return At(gx, gz) - SeabedAt(gx, gz); }
static bool Normal(int gx, int gz, float out[3]) {
    const float c = Ground(gx, gz);
    if (!std::isfinite(c)) return false;
    auto slope = [&](float lo, float hi) {
        if (std::isfinite(lo) && std::isfinite(hi)) return (hi - lo) / (2 * Cell);
        if (std::isfinite(hi)) return (hi - c) / Cell;
        if (std::isfinite(lo)) return (c - lo) / Cell;
        return 0.f;
    };
    const float dx = slope(Ground(gx - 1, gz), Ground(gx + 1, gz));
    const float dz = slope(Ground(gx, gz - 1), Ground(gx, gz + 1));
    const float len = std::sqrt(dx * dx + 1 + dz * dz);
    out[0] = -dx / len; out[1] = 1 / len; out[2] = -dz / len;
    return true;
}
// Normal anywhere: bilinear between the four surrounding grid normals, so
// vertices the game's clipper adds between grid points (screen edges, near
// plane) get the slope of the ground instead of straight up.
static bool NormalAt(float x, float z, float out[3]) {
    int gx, gz;
    if (Grid(x, z, gx, gz)) return Normal(gx, gz, out);
    const float fx = x / Cell, fz = z / Cell;
    const int x0 = int(std::floor(fx)), z0 = int(std::floor(fz));
    const float tx = fx - x0, tz = fz - z0;
    float sum[3] = {}, weight = 0;
    for (int k = 0; k < 4; ++k) {
        const int ox = k & 1, oz = k >> 1;
        const float w = (ox ? tx : 1 - tx) * (oz ? tz : 1 - tz);
        float n[3];
        if (w <= 0 || !Normal(x0 + ox, z0 + oz, n)) continue;
        for (int i = 0; i < 3; ++i) sum[i] += w * n[i];
        weight += w;
    }
    const float len = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
    if (weight <= 0 || !(len > 1e-6f)) return false;
    for (int i = 0; i < 3; ++i) out[i] = sum[i] / len;
    return true;
}
// Landscape curvature for the general terrain material ([terrain]
// curvature=1): at a grid vertex, how far the ring of neighbours one and two
// cells out lies above it (each ring scaled to the same parabola), so > 0 is a
// hollow, gully or cliff foot and < 0 a ridge or edge. Written into the
// vertex alpha as 0.5 + 0.5 * clamp(value / curvature_range) and read by the
// shader (rtx.bwTerrainCurvature). Continuous across triangles, because it is
// a per-vertex value of the whole land's height field.
static bool curvature = false;
static float curvatureRange = 3.f;
static bool Curvature(int gx, int gz, float& out) {
    const float c = At(gx, gz);
    if (!std::isfinite(c)) return false;
    float sum1 = 0, sum2 = 0; int n1 = 0, n2 = 0;
    for (int dz = -2; dz <= 2; ++dz) for (int dx = -2; dx <= 2; ++dx) {
        const int ring = (std::max)(std::abs(dx), std::abs(dz));
        if (ring == 0) continue;
        const float h = At(gx + dx, gz + dz);
        if (!std::isfinite(h)) continue;
        // Distance squared in cells, so each sample estimates the same parabola.
        const float d2 = float(dx * dx + dz * dz);
        if (ring == 1) { sum1 += (h - c) / d2; ++n1; } else { sum2 += (h - c) / d2; ++n2; }
    }
    if (!n1) return false;
    out = n2 ? .5f * (sum1 / n1 + sum2 / n2) : sum1 / n1;
    return true;
}
static bool CurvatureAt(float x, float z, float& out) {
    int gx, gz;
    if (Grid(x, z, gx, gz)) return Curvature(gx, gz, out);
    const float fx = x / Cell, fz = z / Cell;
    const int x0 = int(std::floor(fx)), z0 = int(std::floor(fz));
    const float tx = fx - x0, tz = fz - z0;
    float sum = 0, weight = 0;
    for (int k = 0; k < 4; ++k) {
        const int ox = k & 1, oz = k >> 1;
        const float w = (ox ? tx : 1 - tx) * (oz ? tz : 1 - tz);
        float v;
        if (w <= 0 || !Curvature(x0 + ox, z0 + oz, v)) continue;
        sum += w * v; weight += w;
    }
    if (weight <= 0) return false;
    out = sum / weight;
    return true;
}
} // namespace terrain_heights

namespace terrain_mesh { static bool FieldOn(); static unsigned char FieldAlpha(float x, float z, bool landOnly); }
namespace additive_sea_sink {   // [effects] additive_sea_sink (see ConvertedDraw::Prepare)
static float depth = 0.f;
static volatile LONG draws = 0;
static bool Additive(IDirect3DDevice7* d) {
    DWORD blend = 0, src = 0, dst = 0;
    return SUCCEEDED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) && blend &&
        SUCCEEDED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_DESTBLEND, &dst)) && dst == D3DBLEND_ONE &&
        SUCCEEDED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_SRCBLEND, &src)) && (src == D3DBLEND_SRCALPHA || src == D3DBLEND_SRCCOLOR);
}
}
namespace black_factor { static thread_local bool shadowPush = false; }
struct ConvertedDraw {
    static std::vector<unsigned char>& ScratchVertices() {
        static thread_local std::vector<unsigned char> buf;
        return buf;
    }
    static std::vector<WORD>& ScratchKeptIndices() {
        static thread_local std::vector<WORD> buf;
        return buf;
    }
    static bool& ScratchInUse() {
        static thread_local bool busy = false;
        return busy;
    }
    IDirect3DDevice7* device=nullptr;
    D3DMATRIX world={},view={},projection={};
    DWORD lighting=0;
    bool worldModified=false, viewModified=false, projModified=false, lightingModified=false;
    bool orthographicChoice=false, normals=false, skyViewport=false;
    bool sea=false;   // set before Prepare for the game's sea strip (see SeaDrawActive)
    D3DVIEWPORT7 savedViewport={};
    DWORD OutputFvf(DWORD fvf) const { return (fvf&~D3DFVF_POSITION_MASK)|D3DFVF_XYZ|(normals?D3DFVF_NORMAL:0); }
    std::vector<unsigned char> fallbackVertices;
    std::vector<WORD> fallbackKeptIndices;
    bool ownsScratch=false;
    std::vector<unsigned char>& vertices;
    DWORD vertexCount=0;
    const CpuCamera* cpuPtr=nullptr;
    std::vector<WORD>& keptIndices;   // [sea] cut_under: the triangles left
    bool indicesFiltered=false;
    ConvertedDraw()
        : ownsScratch(!ScratchInUse()),
          vertices(ownsScratch ? ScratchVertices() : fallbackVertices),
          keptIndices(ownsScratch ? ScratchKeptIndices() : fallbackKeptIndices) {
        if (ownsScratch) ScratchInUse() = true;
    }
    ConvertedDraw(const ConvertedDraw&) = delete;
    ConvertedDraw& operator=(const ConvertedDraw&) = delete;
    void Restore() {
        if(skyViewport) { device->SetViewport(&savedViewport); skyViewport=false; }
        if(worldModified) { device->SetTransform(D3DTRANSFORMSTATE_WORLD,&world); worldModified=false; }
        if(viewModified) { device->SetTransform(D3DTRANSFORMSTATE_VIEW,&view); viewModified=false; }
        if(projModified) {
            if(SUCCEEDED(reinterpret_cast<TransformFn>(OriginalTable[11])(device,D3DTRANSFORMSTATE_PROJECTION,&projection)))
                device_state_cache::NoteTransform(device,D3DTRANSFORMSTATE_PROJECTION,projection);
            projModified=false;
        }
        if(lightingModified) { device->SetRenderState(D3DRENDERSTATE_LIGHTING,lighting); lightingModified=false; }
    }
    ~ConvertedDraw() {
        Restore();
        if (ownsScratch) ScratchInUse() = false;
    }
    bool Prepare(IDirect3DDevice7* input,D3DPRIMITIVETYPE type,DWORD fvf,void* data,DWORD count,WORD* indices=nullptr,DWORD indexCount=0,bool explicitOverlay=false,const InlandTerrainDraw* inland=nullptr) {
        using namespace DirectX;
        const DWORD sourceStride=TlStride(fvf);
        if(!sourceStride || !data || !count || count>65536 || type<D3DPT_TRIANGLELIST) {
            LogConversionRefusal("shape", float(fvf), float(count), float(type));
            return false;
        }
        const unsigned char* source=static_cast<const unsigned char*>(data);
        sea=sea && !inland && !explicitOverlay && !(fvf&D3DFVF_NORMAL);
        normals=sea || (terrain_heights::enabled && TerrainMarkActive && !inland && !explicitOverlay && !(fvf&D3DFVF_NORMAL));
        const DWORD outputStride=sourceStride-4+(normals?12:0);
        const DWORD tailOffset=normals?24:12;
        static thread_local std::vector<unsigned char> used;
        std::uint32_t firstUsed=0;
        if(!BuildReferenceMask(count,indices,indexCount,used,firstUsed)) { LogConversionRefusal("reference-mask", float(count), float(indexCount)); return false; }
        // The observed overlay sentinel must stay in screen space.
        bool overlay=!sea;
        bool constantDepth=true;
        bool anyInfinite=false;
        bool anyBackground=false;
        bool allBackground=!sea;
        const float nearNow=(UseCpuCamera && !sea) ? *reinterpret_cast<const float*>(0x00e839e0) : 0.f;
        const TLVertex& firstPoint=*reinterpret_cast<const TLVertex*>(source+firstUsed*sourceStride);
        // The sea strip carries no depth (z = 0, rhw = 1); its depth comes from
        // the sea plane below, so the depth checks do not apply.
        if(!sea) for(DWORD i=0;i<count;i++) {
            if(!used[i]) continue;
            const TLVertex& point=*reinterpret_cast<const TLVertex*>(source+i*sourceStride);
            // Vertices at infinity (z = 1, rhw = 0: the sky dome) are placed far
            // along their view ray below instead of refusing the draw.
            if(IsInfiniteVertex(point) || sky_time::forceInfinite) { overlay=false; constantDepth=false; anyInfinite=true; anyBackground=true; continue; }
            // Clipping leaves unused original vertices in the buffer. Only
            // indexed vertices are submitted to the GPU and need validation.
            if(!std::isfinite(point.z)||!std::isfinite(point.rhw)||point.rhw<=0 ||
               point.z<0 || point.z>=1 || std::abs(point.z+point.rhw-1)>0.002f) { LogConversionRefusal("vertex-depth", point.z, point.rhw, point.z+point.rhw); return false; }
            if(point.z>0.02f || point.rhw<0.98f) overlay=false;
            if(std::abs(point.z-firstPoint.z)>1e-5f || std::abs(point.rhw-firstPoint.rhw)>1e-5f) constantDepth=false;
            if(UseCpuCamera) {
                if(point.rhw*6000.f<nearNow) anyBackground=true;
                else allBackground=false;
            }
        }
        if(!anyBackground) allBackground=false;
        if(EnableOrthographicUi && explicitOverlay && constantDepth) overlay=true;
        // Only the observed native overlay path may trigger Remix UI injection.
        // Near-depth world effects alone must not make a draw orthographic.
        if(overlay && EnableOrthographicUi && !explicitOverlay) { LogConversionRefusal("overlay-not-explicit"); return false; }
        if(overlay && !EnableOrthographicUi) return false;
        device=input;
        D3DVIEWPORT7 vp={};
        if(FAILED(device_state_cache::GetTransform(device,D3DTRANSFORMSTATE_VIEW,&view)) ||
           FAILED(device_state_cache::GetTransform(device,D3DTRANSFORMSTATE_PROJECTION,&projection)) ||
           FAILED(device_state_cache::GetTransform(device,D3DTRANSFORMSTATE_WORLD,&world)) ||
           FAILED(device_state_cache::GetRenderState(device,D3DRENDERSTATE_LIGHTING,&lighting)) ||
           FAILED(device->GetViewport(&vp))) { LogConversionRefusal("device-query"); return false; }
        if(vp.dvMinZ!=0 || vp.dvMaxZ!=1) { LogConversionRefusal("viewport-depth", vp.dvMinZ, vp.dvMaxZ); return false; } // Nondefault depth ranges are not reconstructed.
        // Refuse an orthographic or invalid projection. This path is perspective only.
        if(std::abs(projection._34-1)>0.001f || std::abs(projection._44)>0.001f) {
            LogConversionRefusal("projection-not-perspective", projection._34, projection._44, projection._43);
            return false;
        }
        // Sky draws (vertices at infinity) use the device-matrix style inverse, but
        // with the game's CPU camera so a forced pose does not misplace the sky.
        // Background draws (sky dome, sun, the far sea plane) are also any whose
        // exact depth near/rhw lies beyond the game's 5000 far plane.
        D3DMATRIX skyView=view, skyProjection=projection;
        bool skyCpu=false;
        if(UseCpuCamera && !overlay && !sea && anyBackground) {
            const CpuCamera& skyCamera=CpuCamera::Read();
            if(skyCamera.valid) { skyView=skyCamera.View(); skyProjection=skyCamera.Projection(); skyCpu=true; }
        }
        Viewport viewport={(float)vp.dwX,(float)vp.dwY,(float)vp.dwWidth,(float)vp.dwHeight};
        // Exact inverse of the game's CPU transform when its camera is readable.
        // The sky dome (vertices at infinity) keeps the device-matrix path, which
        // Remix renders as sky; through the CPU camera it came out black.
        cpuPtr=((sea || UseCpuCamera) && !overlay && !skyCpu) ? &CpuCamera::Read() : nullptr;
        const bool cpuValid=cpuPtr && cpuPtr->valid;
        if(sea && !cpuValid) { LogConversionRefusal("sea-camera"); return false; }
        XMMATRIX inverse=XMMatrixIdentity();
        if(!sea && !overlay && !cpuValid) {
            XMMATRIX v=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(&skyView));
            XMMATRIX p=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(&skyProjection));
            XMVECTOR determinant;
            inverse=XMMatrixInverse(&determinant,XMMatrixMultiply(v,p));
            if(!std::isfinite(XMVectorGetX(determinant))||std::abs(XMVectorGetX(determinant))<1e-10f) {
                LogConversionRefusal("view-projection-singular", XMVectorGetX(determinant), projection._33, projection._43);
                return false;
            }
        }
        try { vertices.resize(size_t(count)*outputStride); } catch(...) { return false; }
        unsigned char* const outBase=vertices.data();
        const DWORD tailBytes=sourceStride-16;
        const bool hasDiffuse=(fvf&D3DFVF_DIFFUSE)!=0;
        const bool hasDomeTint=hasDiffuse && (sky_time::domeScale!=1.f || sky_time::domeFill[0]!=1.f || sky_time::domeFill[1]!=1.f || sky_time::domeFill[2]!=1.f);
        const bool hasSeaFloorDiffuse=sea && SeaFloorActive && hasDiffuse;
        const bool hasRingDiffuse=influence_ring::converting && hasDiffuse;
        const bool hasRingHeight=influence_ring::converting && influence_ring::height!=1.f;
        const bool hasSeaUv=sea && sea_surface::uvPeriod>0 && sourceStride>=32;
        const bool hasShadowPush=black_factor::shadowPush;
        for(DWORD i=0;i<count;i++) {
            if(!used[i]) continue;
            const TLVertex& point=*reinterpret_cast<const TLVertex*>(source+i*sourceStride);
            const bool infinite=anyInfinite && (IsInfiniteVertex(point) || sky_time::forceInfinite);
            XMFLOAT3 position;
            unsigned char* const dstVert=outBase+size_t(i)*outputStride;
            float ringGround=NAN;
            bool haveRingGround=false;
            auto getRingGround=[&]() {
                if(!haveRingGround) { ringGround=terrain_mesh::DrawnHeight(position.x,position.z); haveRingGround=true; }
                return ringGround;
            };
            if(sea) {
                float world3[3], up=1;
                if(!cpuPtr->OntoSeaPlane(point.x,point.y,world3,up)) { LogConversionRefusal("sea-unproject", point.x, point.y); return false; }
                position={world3[0],world3[1],world3[2]};
                const float n[3]={0,up,0};
                memcpy(dstVert+12,n,sizeof(n));
            }
            else if(overlay) position={point.x,point.y,point.z};
            else if(cpuValid) {
                float world3[3];
                // [colour] black_factor Draw 1 (black drop-shadow): push slightly along the camera ray so the
                // shadow quad sits cleanly behind the yellow foreground quad in the BVH with zero coplanar Z-fighting.
                const float useRhw = (hasShadowPush && !infinite) ? (point.rhw * 0.9985f) : point.rhw;
                if(!cpuPtr->Unproject(point.x,point.y,useRhw,infinite?4000.f:0.f,world3)) { LogConversionRefusal("cpu-unproject", point.x, point.y, point.rhw); return false; }
                position={world3[0],world3[1]+(infinite?0.f:influence_ring::convertLift),world3[2]};
                if(hasRingHeight && !infinite) {   // [effects] ring_height
                    float ground=getRingGround();
                    ground=std::isfinite(ground) ? (std::max)(0.f,ground) : 0.f;
                    const float base=ground+influence_ring::convertLift;
                    if(position.y>base) position.y=base+(position.y-base)*influence_ring::height;
                }
            }
            else {
                ScreenPoint screen={point.x,point.y,infinite?InfiniteVertexDepth:point.z,infinite?1.f:point.rhw};
                if(hasShadowPush && !infinite) { screen.rhw*=0.9985f; screen.z=(std::min)(0.9999f,1.f-screen.rhw); }
                if(!ScreenToWorld(screen,viewport,inverse,position)) return false;
            }
            memcpy(dstVert,&position,sizeof(position));
            // Preserve both colour channels and every original UV set.
            memcpy(dstVert+tailOffset,source+size_t(i)*sourceStride+16,tailBytes);
            if(hasDomeTint) {   // [sky] dusk_sky / night_sky / dusk_fill / good_night_aurora
                unsigned char* colour=dstVert+tailOffset;
                for(int k=0;k<3;++k) colour[k]=static_cast<unsigned char>((std::min)(255.f,float(colour[k])*sky_time::domeScale*sky_time::domeFill[2-k]+.5f));   // B,G,R in memory
            }
            if(hasSeaFloorDiffuse) memcpy(dstVert+tailOffset,&seabed_mesh_colour,4);
            if(hasRingDiffuse) {   // [effects] ring_colour / ring_alpha
                unsigned char* c=dstVert+tailOffset;   // B,G,R,A
                if(influence_ring::colourSet) { c[0]=static_cast<unsigned char>(influence_ring::colour&0xff); c[1]=static_cast<unsigned char>((influence_ring::colour>>8)&0xff); c[2]=static_cast<unsigned char>((influence_ring::colour>>16)&0xff); }
                float ringAlpha=influence_ring::alphaScale;
                if(influence_ring::seaAlpha!=1.f) {
                    const float ground=getRingGround();
                    if(!std::isfinite(ground) || ground<.5f) ringAlpha*=influence_ring::seaAlpha;
                }
                c[3]=static_cast<unsigned char>((std::min)(255.f,float(c[3])*ringAlpha+.5f));
                if(ring_light::enabled) {
                    const float ground=getRingGround();
                    if(std::isfinite(ground)) ring_light::Collect(position.x,position.z,ground);
                }
                if(influence_ring::logVertices>0 && Frames>1500 && LogFile) {
                    float uv[2]={0.f,0.f};
                    if(sourceStride>=32) memcpy(uv,source+size_t(i)*sourceStride+24,8);
                    AcquireSRWLockExclusive(&LogLock);
                    fprintf(LogFile,"{\"event\":\"ring-vertex\",\"frame\":%ld,\"i\":%lu,\"count\":%lu,\"p\":[%.2f,%.2f,%.2f],\"screen\":[%.1f,%.1f],\"a\":%u,\"uv\":[%.3f,%.3f]}\n",
                        Frames,i,count,position.x,position.y,position.z,point.x,point.y,unsigned(c[3]),uv[0],uv[1]);
                    if(--influence_ring::logVertices==0) fflush(LogFile);
                    ReleaseSRWLockExclusive(&LogLock);
                }
            }
            if(hasSeaUv) {
                const float uv[2]={position.x/sea_surface::uvPeriod,position.z/sea_surface::uvPeriod};
                memcpy(dstVert+tailOffset+8,uv,sizeof(uv));
            }
        }
        if(influence_ring::converting && ring_glow::enabled && cpuValid && !overlay && !sea)   // [effects] ring_glow: the ring's ground line
            ring_glow::Collect(type,outBase,outputStride,count,used,indices,indexCount,hasDiffuse?tailOffset:0);
        if(normals && !sea) {
            InterlockedIncrement(&TerrainNormalDraws);
            // Only the main pass records heights; the reflection pass draws y = -h.
            terrain_heights::Init();
            if(terrain_heights::fromGame) terrain_heights::FillFromGame();
            static volatile LONG heightsLogged=0;
            if(Frames>=2000 && LogFile && !InterlockedExchange(&heightsLogged,1)) {
                // Drawn grid heights that disagreed with the game's block data show
                // whether the block reading is right (expect ~0 besides block edges).
                AcquireSRWLockExclusive(&LogLock);
                fprintf(LogFile,"{\"event\":\"terrain-heights\",\"frame\":%ld,\"from_game\":%d,\"blocks\":%d,\"scale\":%.4f,\"recorded\":%ld,\"mismatched\":%ld}\n",
                    Frames,terrain_heights::fromGame?1:0,terrain_heights::filledBlocks,terrain_heights::filledScale,
                    terrain_heights::recorded,terrain_heights::mismatched);
                fflush(LogFile);
                ReleaseSRWLockExclusive(&LogLock);
            }
            const bool mirrored=reflection_pass::Active();
            if(!mirrored && cpuValid) {
                LONG localRecorded=0, localMismatched=0;
                for(DWORD i=0;i<count;i++) if(used[i]) {
                    const float* q=reinterpret_cast<const float*>(outBase+size_t(i)*outputStride);
                    terrain_heights::Record(q[0],q[1],q[2],localRecorded,localMismatched);
                }
                if(localRecorded) InterlockedExchangeAdd(&terrain_heights::recorded,localRecorded);
                if(localMismatched) InterlockedExchangeAdd(&terrain_heights::mismatched,localMismatched);
            }
            if(!mirrored && terrain_heights::seabedDepth>0) {
                terrain_heights::BuildSeabed();
                for(DWORD i=0;i<count;i++) if(used[i]) {
                    float* q=reinterpret_cast<float*>(vertices.data()+i*outputStride);
                    // Off the grid only low ground is sea (no heights there to say otherwise).
                    const bool onGrid=q[0]>=0 && q[2]>=0 && q[0]<=(terrain_heights::Side-1)*terrain_heights::Cell && q[2]<=(terrain_heights::Side-1)*terrain_heights::Cell;
                    const float drawnY=q[1];
                    if(onGrid || q[1]<terrain_heights::seabedShore) q[1]-=terrain_heights::SeabedAtWorld(q[0],q[2]);
                    // [diagnostics] lower_log=N: the first N vertices lowered by more than 1 unit
                    // that were drawn above the shore height (land the sea floor should not reach).
                    if(LowerLogMax>0 && drawnY>=terrain_heights::seabedShore && drawnY-q[1]>1.f && LogFile && InterlockedIncrement(&LowerLogged)<=LowerLogMax) {
                        const int gx=int(std::lround(q[0]/terrain_heights::Cell)), gz=int(std::lround(q[2]/terrain_heights::Cell));
                        AcquireSRWLockExclusive(&LogLock);
                        fprintf(LogFile,"{\"event\":\"lowered-land\",\"frame\":%ld,\"pos\":[%.2f,%.2f,%.2f],\"drawn_y\":%.3f,\"lowered\":%.3f,\"node\":[%d,%d],\"height\":%.3f,\"seabed\":%.3f,\"mesh\":%d}\n",
                            Frames,q[0],q[1],q[2],drawnY,drawnY-q[1],gx,gz,terrain_heights::At(gx,gz),terrain_heights::SeabedAt(gx,gz),terrain_mesh_pending_shore?1:0);
                        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
                    }
                    // The game fades sea-level ground out through its vertex
                    // alpha, which Remix alpha-tests: with a seabed the ground
                    // under the water must stay (the material sets opacity).
                    if(fvf&D3DFVF_DIFFUSE) vertices[i*outputStride+tailOffset+3]=0xff;
                }
                if(sea_surface::cutUnder>0 && indices && indexCount>=3 && type==D3DPT_TRIANGLELIST) {
                    const float limit=sea_surface::level-sea_surface::cutUnder;
                    keptIndices.clear(); keptIndices.reserve(indexCount);
                    for(DWORD k=0;k+2<indexCount;k+=3) {
                        bool under=true;
                        for(int corner=0;corner<3 && under;++corner) {
                            const WORD i=indices[k+corner];
                            under=i<count && reinterpret_cast<const float*>(vertices.data()+i*outputStride)[1]<limit;
                        }
                        if(!under) keptIndices.insert(keptIndices.end(),indices+k,indices+k+3);
                    }
                    indicesFiltered=keptIndices.size()!=indexCount;
                }
            }
            for(DWORD i=0;i<count;i++) {
                if(!used[i]) continue;
                float* q=reinterpret_cast<float*>(vertices.data()+i*outputStride);
                float n[3]={0,1,0};
                terrain_heights::NormalAt(q[0],q[2],n);
                if(mirrored) n[1]=-n[1];
                memcpy(q+3,n,sizeof(n));
                float k=0;
                if(terrain_heights::curvature && (fvf&D3DFVF_DIFFUSE) && terrain_heights::CurvatureAt(q[0],q[2],k)) {
                    const float a=.5f+.5f*(std::max)(-1.f,(std::min)(1.f,k/terrain_heights::curvatureRange));
                    unsigned char* diffuse=vertices.data()+i*outputStride+tailOffset;
                    diffuse[3]=static_cast<unsigned char>(a*255.f+.5f);
                }
                // [mesh] shore_field: the smooth shore height in the vertex alpha (TerrainMesh.inc).
                if(terrain_mesh::FieldOn() && (fvf&D3DFVF_DIFFUSE)) vertices[i*outputStride+tailOffset+3]=terrain_mesh::FieldAlpha(q[0],q[2],false);
            }
        }
        // [diagnostics] terrain_extent_frame=N: at bridge frame N, log the world
        // extent of every marked landscape draw and whether it was lowered.
        if(TerrainExtentFrame && Frames==TerrainExtentFrame && TerrainMarkActive && LogFile) {
            float lo[3]={1e30f,1e30f,1e30f}, hi[3]={-1e30f,-1e30f,-1e30f};
            for(DWORD i=0;i<count;i++) if(used[i]) {
                const float* q=reinterpret_cast<const float*>(vertices.data()+i*outputStride);
                for(int k=0;k<3;++k) { lo[k]=(std::min)(lo[k],q[k]); hi[k]=(std::max)(hi[k],q[k]); }
            }
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile,"{\"event\":\"terrain-extent\",\"frame\":%ld,\"normals\":%d,\"inland\":%d,\"overlay\":%d,\"cpu\":%d,\"mirrored\":%d,\"n\":%lu,\"x\":[%.0f,%.0f],\"y\":[%.2f,%.2f],\"z\":[%.0f,%.0f]}\n",
                Frames,normals?1:0,inland?1:0,overlay?1:0,cpuValid?1:0,reflection_pass::Active()?1:0,count,lo[0],hi[0],lo[1],hi[1],lo[2],hi[2]);
            ReleaseSRWLockExclusive(&LogLock);
        }
        // [effects] additive_sea_sink=D (23 Nov 2026): an additive draw (SRCALPHA or SRCCOLOR / ONE) lying wholly in the
        // plane of the game's sea floor (every used vertex within 0.05 of the sea level) is lowered D units, under the sea
        // surface. The game draws such glows on its sea-level floor before the sea, whose alpha-blended strip then covers
        // them; at the sea plane's own height the path tracer showed them over the water at full strength. 0 = as drawn (old).
        if(additive_sea_sink::depth>0.f && !sea && !overlay && !skyCpu && cpuValid && !inland &&
           std::abs(reinterpret_cast<const float*>(outBase+size_t(firstUsed)*outputStride)[1]-sea_surface::level)<.05f &&
           additive_sea_sink::Additive(device)) {
            bool flat=true;
            for(DWORD i=0;i<count && flat;i++) if(used[i]) flat=std::abs(reinterpret_cast<const float*>(outBase+size_t(i)*outputStride)[1]-sea_surface::level)<.05f;
            if(flat) {
                for(DWORD i=0;i<count;i++) if(used[i]) reinterpret_cast<float*>(outBase+size_t(i)*outputStride)[1]-=additive_sea_sink::depth;
                InterlockedIncrement(&additive_sea_sink::draws);
            }
        }
        // [objects] foreground_scale: draws after the depth-reset quad toward the camera.
        if(foreground::active && foreground::scale>0.f && !interior::Inside() && !overlay && !skyCpu && cpuValid && !sea) {
            float eye[3];
            for(int j=0;j<3;++j) eye[j]=-(cpuPtr->t[0]*cpuPtr->inv[0*3+j]+cpuPtr->t[1]*cpuPtr->inv[1*3+j]+cpuPtr->t[2]*cpuPtr->inv[2*3+j]);
            static thread_local std::vector<float> fitPoints;
            fitPoints.clear();
            for(DWORD i=0;i<count;i++) if(used[i]) { const float* q=reinterpret_cast<const float*>(outBase+size_t(i)*outputStride); fitPoints.insert(fitPoints.end(),q,q+3); }
            const float s=foreground::floorMargin>0.f?foreground::Scale():foreground::FitScale(eye,reinterpret_cast<const unsigned char*>(fitPoints.data()),fitPoints.size()/3,12,nullptr);
            for(DWORD i=0;i<count;i++) if(used[i]) {
                float* q=reinterpret_cast<float*>(outBase+size_t(i)*outputStride);
                if(foreground::floorMargin>0.f && (i&7)==0) foreground::Note(q[0],q[1],q[2],eye);
                for(int j=0;j<3;++j) q[j]=eye[j]+(q[j]-eye[j])*s;
            }
            InterlockedIncrement(&foreground::draws);
        }
        if(indices) {
            const unsigned char* const firstOut=outBase+size_t(firstUsed)*outputStride;
            for(DWORD i=0;i<count;i++) if(!used[i])
                memcpy(outBase+size_t(i)*outputStride,firstOut,outputStride);
        }
        LogConvertedSample(outBase, outputStride, count, used);
        D3DMATRIX identity={}; identity._11=identity._22=identity._33=identity._44=1;
        if(memcmp(&world,&identity,sizeof(D3DMATRIX))!=0) {
            if(FAILED(device->SetTransform(D3DTRANSFORMSTATE_WORLD,&identity))) return false;
            worldModified=true;
        }
        if(skyCpu && allBackground && MarkSkyViewport) {
            // Tell Remix this is sky the standard way: viewport depth range pinned
            // to 1 (rtx.skyMinZThreshold). No texture-hash list is needed, which
            // matters because the game regenerates the sky dome texture.
            D3DVIEWPORT7 skyVp=vp; skyVp.dvMinZ=0.9999f; skyVp.dvMaxZ=1;
            if(SUCCEEDED(device->SetViewport(&skyVp))) { savedViewport=vp; skyViewport=true; }
        }
        if(skyCpu) {
            if(memcmp(&view,&skyView,sizeof(D3DMATRIX))!=0) {
                if(FAILED(device->SetTransform(D3DTRANSFORMSTATE_VIEW,&skyView))) { Restore(); return false; }
                viewModified=true;
            }
            if(memcmp(&projection,&skyProjection,sizeof(D3DMATRIX))!=0) {
                if(FAILED(reinterpret_cast<TransformFn>(OriginalTable[11])(device,D3DTRANSFORMSTATE_PROJECTION,&skyProjection))) { Restore(); return false; }
                device_state_cache::NoteTransform(device,D3DTRANSFORMSTATE_PROJECTION,skyProjection);
                projModified=true;
            }
        }
        if(cpuValid) {
            // Render with the camera the vertices were made with.
            const D3DMATRIX& cpuView=cpuPtr->View();
            const D3DMATRIX& cpuProjection=cpuPtr->Projection();
            if(memcmp(&view,&cpuView,sizeof(D3DMATRIX))!=0) {
                if(FAILED(device->SetTransform(D3DTRANSFORMSTATE_VIEW,const_cast<D3DMATRIX*>(&cpuView)))) { Restore(); return false; }
                viewModified=true;
            }
            if(memcmp(&projection,&cpuProjection,sizeof(D3DMATRIX))!=0) {
                if(FAILED(reinterpret_cast<TransformFn>(OriginalTable[11])(device,D3DTRANSFORMSTATE_PROJECTION,const_cast<D3DMATRIX*>(&cpuProjection)))) { Restore(); return false; }
                device_state_cache::NoteTransform(device,D3DTRANSFORMSTATE_PROJECTION,cpuProjection);
                projModified=true;
            }
        }
        if(overlay) {
            D3DMATRIX orthographic;
            XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(&orthographic),
                XMMatrixOrthographicOffCenterLH(viewport.x,viewport.x+viewport.width,
                    viewport.y+viewport.height,viewport.y,0,1));
            if(memcmp(&view,&identity,sizeof(D3DMATRIX))!=0) {
                if(FAILED(device->SetTransform(D3DTRANSFORMSTATE_VIEW,&identity))) { Restore(); return false; }
                viewModified=true;
            }
            if(memcmp(&projection,&orthographic,sizeof(D3DMATRIX))!=0) {
                if(FAILED(device->SetTransform(D3DTRANSFORMSTATE_PROJECTION,&orthographic))) { Restore(); return false; }
                projModified=true;
            }
        }
        if(lighting!=FALSE) {
            if(FAILED(device->SetRenderState(D3DRENDERSTATE_LIGHTING,FALSE))) { Restore(); return false; }
            lightingModified=true;
        }
        orthographicChoice=overlay;
        vertexCount=count;
        if (inland) {
            // BuildReferenceMask already proved each original index is below count.
            const char* refusal = !overlay && fvf == 0x1c4u && sourceStride == sizeof(TLVertex)
                ? AppendCanonicalInlandPayload(*inland, source, count, vertices) : "converted-layout";
            if (!refusal) vertexCount += bw_canonical_inland_payload_v2::TailVertexCount;
            if (inland->tile->block == bw_inland_block64_atlas_v1::Block) {
                if (refusal) RecordOrdinaryBlock64Payload(inland->pageMode, indexCount, refusal);
            } else if (inland->tile->block == block15_pair::Block) {
                RecordBlock15Pair(inland->pairPass, count, indexCount, refusal);
            } else {
                RecordInlandPayload(*inland->tile, count, refusal);
            }
        }
        InterlockedIncrement(overlay?&AdaptedUiCalls:&AdaptedCalls);
        if(fvf<4096) InterlockedIncrement(&AdaptedFormats[fvf]);
        return true;
    }
};
#endif

static bool MatchesImage(wchar_t (&path)[MAX_PATH]) {
    if (!GetModuleFileNameW(nullptr,path,MAX_PATH)) return false;
    wchar_t* name=wcsrchr(path,L'\\');
    if (!name || _wcsicmp(name+1,L"runblack.exe")!=0) return false;
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE) return false;
    BCRYPT_ALG_HANDLE algorithm=nullptr; BCRYPT_HASH_HANDLE hash=nullptr;
    unsigned char digest[32]={},buffer[65536]; DWORD read=0;
    bool ok=BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0;
    if(ok) ok=BCryptCreateHash(algorithm,&hash,nullptr,0,nullptr,0,0)>=0;
    while(ok && ReadFile(file,buffer,sizeof(buffer),&read,nullptr) && read)
        ok=BCryptHashData(hash,buffer,read,0)>=0;
    if(ok) ok=BCryptFinishHash(hash,digest,sizeof(digest),0)>=0;
    if(hash) BCryptDestroyHash(hash);
    if(algorithm) BCryptCloseAlgorithmProvider(algorithm,0);
    CloseHandle(file);
    char hex[65]={};
    for(int i=0;i<32;i++) sprintf_s(hex+i*2,3,"%02x",digest[i]);
    if(!ok) return false;
    if(strcmp(hex,bw_live_metadata::CombinedNativeImageSHA256)==0) { Expected=bw_live_metadata::CombinedNativeImageSHA256; return true; }
    // The launcher's 4 GB switch sets only the PE large-address-aware flag of the same file (CombinedNativePinsV1.h).
    if(strcmp(hex,bw_live_metadata::CombinedNativeImageLaaSHA256)==0) { Expected=bw_live_metadata::CombinedNativeImageLaaSHA256; return true; }
    return false;
}

static void Matrix(FILE* file,const char* name,const D3DMATRIX& matrix) {
    const float* values=reinterpret_cast<const float*>(&matrix);
    fprintf(file,"\"%s\":[",name);
    for(int i=0;i<16;i++) fprintf(file,"%s%.9g",i?",":"",values[i]);
    fprintf(file,"]");
}

static void DrawStates(IDirect3DDevice7* device) {
    IDirectDrawSurface7* target=nullptr;
    DDSURFACEDESC2 desc={}; desc.dwSize=sizeof(desc);
    HRESULT targetResult=device->GetRenderTarget(&target);
    HRESULT descResult=target?target->GetSurfaceDesc(&desc):E_FAIL;
    fprintf(LogFile,",\"render_target\":{\"pointer\":\"%p\",\"get_result\":%ld,\"desc_result\":%ld,\"width\":%lu,\"height\":%lu,\"caps\":%lu,\"caps2\":%lu}",
        target,targetResult,descResult,desc.dwWidth,desc.dwHeight,desc.ddsCaps.dwCaps,desc.ddsCaps.dwCaps2);
    if(target) target->Release();
    fprintf(LogFile,",\"textures\":[");
    for(DWORD stage=0;stage<2;stage++) {
        IDirectDrawSurface7* texture=nullptr; device->GetTexture(stage,&texture);
        DDSURFACEDESC2 textureDesc={}; textureDesc.dwSize=sizeof(textureDesc);
        HRESULT result=texture?texture->GetSurfaceDesc(&textureDesc):E_FAIL;
        fprintf(LogFile,"%s{\"pointer\":\"%p\",\"result\":%ld,\"width\":%lu,\"height\":%lu,\"bits\":%lu,\"fourcc\":%lu}",stage?",":"",texture,result,
            textureDesc.dwWidth,textureDesc.dwHeight,textureDesc.ddpfPixelFormat.dwRGBBitCount,textureDesc.ddpfPixelFormat.dwFourCC);
        if(texture) texture->Release();
    }
    fprintf(LogFile,"]");
    struct NamedState { const char* name; D3DRENDERSTATETYPE state; };
    const NamedState states[]={
        {"cull",D3DRENDERSTATE_CULLMODE},{"z_enable",D3DRENDERSTATE_ZENABLE},
        {"z_write",D3DRENDERSTATE_ZWRITEENABLE},{"z_func",D3DRENDERSTATE_ZFUNC},
        {"alpha_blend",D3DRENDERSTATE_ALPHABLENDENABLE},{"alpha_test",D3DRENDERSTATE_ALPHATESTENABLE},
        {"src_blend",D3DRENDERSTATE_SRCBLEND},{"dst_blend",D3DRENDERSTATE_DESTBLEND},
        {"clip_planes",D3DRENDERSTATE_CLIPPLANEENABLE},{"stencil",D3DRENDERSTATE_STENCILENABLE}
    };
    fprintf(LogFile,",\"render_states\":{");
    for(size_t i=0;i<sizeof(states)/sizeof(states[0]);i++) {
        DWORD value=0; HRESULT result=device->GetRenderState(states[i].state,&value);
        fprintf(LogFile,"%s\"%s\":[%ld,%lu]",i?",":"",states[i].name,result,value);
    }
    fprintf(LogFile,"},\"texture_stages\":[");
    const D3DTEXTURESTAGESTATETYPE stageStates[]={D3DTSS_COLOROP,D3DTSS_COLORARG1,D3DTSS_COLORARG2,D3DTSS_ALPHAOP,D3DTSS_ALPHAARG1,D3DTSS_ALPHAARG2,D3DTSS_TEXCOORDINDEX};
    for(DWORD stage=0;stage<2;stage++) {
        fprintf(LogFile,"%s[",stage?",":"");
        for(size_t i=0;i<sizeof(stageStates)/sizeof(stageStates[0]);i++) {
            DWORD value=0; device->GetTextureStageState(stage,stageStates[i],&value);
            fprintf(LogFile,"%s%lu",i?",":"",value);
        }
        fprintf(LogFile,"]");
    }
    fprintf(LogFile,"]");
}

// Last perspective projection the game submitted with a usable near plane, as
// actually passed on (after the CPU aspect correction below). The whole-island
// terrain draw reuses it so Remix sees one camera for the frame.
static D3DMATRIX LastWorldProjection = {};
static volatile LONG HaveWorldProjection = 0;
static void RememberWorldProjection(const D3DMATRIX& m) {
    if (std::abs(m._34 - 1) < .001f && std::abs(m._44) < .001f && std::abs(m._43) > 1e-6f &&
        std::isfinite(m._11) && std::isfinite(m._22) && std::isfinite(m._33) && std::isfinite(m._43)) {
        LastWorldProjection = m;
        InterlockedExchange(&HaveWorldProjection, 1);
    }
}
static HRESULT STDMETHODCALLTYPE TraceTransform(IDirect3DDevice7* device,D3DTRANSFORMSTATETYPE state,D3DMATRIX* matrix) {
    if(state==D3DTRANSFORMSTATE_PROJECTION && matrix) {
        D3DMATRIX passed=*matrix;
#ifdef BW_WORLD_ADAPTER
        if(EnableCpuProjection && std::abs(passed._34-1)<.001f && std::abs(passed._44)<.001f) {
            const float cpuX=*reinterpret_cast<volatile float*>(0x00e83a00);
            const float cpuY=*reinterpret_cast<volatile float*>(0x00e83a04);
            if(std::isfinite(cpuX) && std::isfinite(cpuY) && cpuX>.1f && cpuX<100 &&
               cpuY>.1f && cpuY<100 && std::abs(cpuX-passed._11)<.005f) passed._22=cpuY;
        }
#endif
        RememberWorldProjection(passed);
    }
#ifdef BW_WORLD_ADAPTER
    if(EnableCpuProjection && state==D3DTRANSFORMSTATE_PROJECTION && matrix &&
       std::abs(matrix->_34-1)<.001f && std::abs(matrix->_44)<.001f) {
        // REA ev_ee1338...: native CPU SetFOV stores cot(FOV/2) and
        // aspect*cot(FOV/2). Native hardware SetProjMatrix hardcodes 4:3.
        // This opt-in experiment uses the independently observed CPU camera
        // for both hardware draws and inverse reconstruction. Never apply a
        // camera-only point correction while leaving native meshes unchanged.
        float cpuX=*reinterpret_cast<volatile float*>(0x00e83a00);
        float cpuY=*reinterpret_cast<volatile float*>(0x00e83a04);
        if(std::isfinite(cpuX) && std::isfinite(cpuY) && cpuX>.1f && cpuX<100 &&
           cpuY>.1f && cpuY<100 && std::abs(cpuX-matrix->_11)<.005f) {
            D3DMATRIX adjusted=*matrix; adjusted._22=cpuY;
            const HRESULT hr=reinterpret_cast<TransformFn>(OriginalTable[11])(device,state,&adjusted);
            if(SUCCEEDED(hr)) device_state_cache::NoteTransform(device,state,adjusted);
            return hr;
        }
    }
#endif
    const HRESULT hr=reinterpret_cast<TransformFn>(OriginalTable[11])(device,state,matrix);
    if(SUCCEEDED(hr) && matrix) device_state_cache::NoteTransform(device,state,*matrix);
    return hr;
}
static HRESULT STDMETHODCALLTYPE TraceMultiplyTransform(IDirect3DDevice7* device,D3DTRANSFORMSTATETYPE state,D3DMATRIX* matrix) {
    const HRESULT hr=reinterpret_cast<TransformFn>(OriginalTable[14])(device,state,matrix);
    if(SUCCEEDED(hr)) device_state_cache::InvalidateTransform(device,state);
    return hr;
}
static HRESULT STDMETHODCALLTYPE TraceSetRenderState(IDirect3DDevice7* device,D3DRENDERSTATETYPE state,DWORD value) {
    const HRESULT hr=reinterpret_cast<SetRenderStateFn>(OriginalTable[20])(device,state,value);
    if(SUCCEEDED(hr)) device_state_cache::NoteRenderState(device,state,value);
    return hr;
}
static HRESULT STDMETHODCALLTYPE TraceBeginStateBlock(IDirect3DDevice7* device) {
    const HRESULT hr=reinterpret_cast<BeginStateBlockFn>(OriginalTable[22])(device);
    if(SUCCEEDED(hr)) { device_state_cache::EnsureDevice(device); device_state_cache::recordingStateBlock=true; }
    return hr;
}
static HRESULT STDMETHODCALLTYPE TraceEndStateBlock(IDirect3DDevice7* device,LPDWORD handle) {
    const HRESULT hr=reinterpret_cast<EndStateBlockFn>(OriginalTable[23])(device,handle);
    if(SUCCEEDED(hr)) device_state_cache::recordingStateBlock=false;
    return hr;
}
static HRESULT STDMETHODCALLTYPE TraceApplyStateBlock(IDirect3DDevice7* device,DWORD handle) {
    const HRESULT hr=reinterpret_cast<ApplyStateBlockFn>(OriginalTable[39])(device,handle);
    if(SUCCEEDED(hr)) device_state_cache::Invalidate();
    return hr;
}

static void Sample(IDirect3DDevice7* device,const char* call,D3DPRIMITIVETYPE type,DWORD fvf,void* vertices,DWORD count,DWORD indexCount,void* caller=nullptr,WORD* indices=nullptr) {
    if(fvf<4096) InterlockedIncrement(&Formats[fvf]);
    if(!EnableDrawSamples) return;
    LONG sample=InterlockedIncrement(&Samples);
    // Bounded vertex samples plus occasional per-frame counters; no full data dump.
    bool depthConvention=false;
    if(Frames>1500 && TlStride(fvf) && vertices && count) {
        DWORD firstIndex=indices&&indexCount?indices[0]:0;
        if(firstIndex>=count) return;
        const float* first=reinterpret_cast<const float*>(static_cast<const unsigned char*>(vertices)+firstIndex*TlStride(fvf));
        depthConvention=std::abs(1-first[2]-first[3])>0.002f;
    }
    bool captureConvention=depthConvention && InterlockedIncrement(&NonstandardSamples)<=16;
    bool panelSample=false;
    DWORD panelStride=TlStride(fvf);
    if(Frames>1000 && caller==reinterpret_cast<void*>(0x0082a81b) && panelStride &&
       vertices && count==4 && indexCount==6) {
        DWORD depthFunction=0,depthWrite=1;
        if(SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_ZFUNC,&depthFunction)) &&
           SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE,&depthWrite)) &&
           depthFunction==D3DCMP_ALWAYS && !depthWrite) {
            float minX=1e20f,minY=1e20f,maxX=-1e20f,maxY=-1e20f;
            DWORD signature=2166136261u;
            const unsigned char* bytes=static_cast<const unsigned char*>(vertices);
            for(DWORD i=0;i<4;i++) {
                const TLVertex& p=*reinterpret_cast<const TLVertex*>(bytes+i*panelStride);
                minX=(p.x<minX)?p.x:minX; maxX=(p.x>maxX)?p.x:maxX;
                minY=(p.y<minY)?p.y:minY; maxY=(p.y>maxY)?p.y:maxY;
                for(DWORD b=0;b<panelStride;b++) signature=(signature^bytes[i*panelStride+b])*16777619u;
            }
            if(std::isfinite(minX) && std::isfinite(maxX) && std::isfinite(minY) && std::isfinite(maxY) &&
               (maxX-minX)*(maxY-minY)>10000) {
                LONG key=static_cast<LONG>(signature?signature:1);
                for(size_t i=0;i<64;i++) {
                    LONG previous=InterlockedCompareExchange(&PanelSignatures[i],key,0);
                    if(previous==key) break;
                    if(!previous) { panelSample=true; break; }
                }
            }
        }
    }
    // Capture a bounded sample of each format after the intro, including the
    // less frequent two-UV terrain draws. No extra render state is changed.
    bool worldSample=Frames>3500 && fvf<4096 && InterlockedIncrement(&WorldSamples[fvf])<=128;
    if(sample>96 && (sample%30000)!=0 && !captureConvention && !worldSample && !panelSample) return;
    D3DMATRIX view={},projection={},world={}; D3DVIEWPORT7 viewport={};
    device->GetTransform(D3DTRANSFORMSTATE_VIEW,&view);
    device->GetTransform(D3DTRANSFORMSTATE_PROJECTION,&projection);
    device->GetTransform(D3DTRANSFORMSTATE_WORLD,&world);
    device->GetViewport(&viewport);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile,"{\"event\":\"draw\",\"frame\":%ld,\"call\":\"%s\",\"caller\":\"%p\",\"nonstandard_depth\":%s,\"type\":%d,\"fvf\":%lu,\"vertices\":%lu,\"indices\":%lu,\"viewport\":[%lu,%lu,%lu,%lu],",Frames,call,caller,depthConvention?"true":"false",(int)type,fvf,count,indexCount,viewport.dwX,viewport.dwY,viewport.dwWidth,viewport.dwHeight);
    Matrix(LogFile,"view",view); fputc(',',LogFile);
    Matrix(LogFile,"projection",projection); fputc(',',LogFile);
    Matrix(LogFile,"world",world);
    fprintf(LogFile,",\"panel_candidate\":%s",panelSample?"true":"false");
    fprintf(LogFile,",\"viewport_depth\":[%.9g,%.9g],\"cpu_projection_scales\":[%.9g,%.9g]",viewport.dvMinZ,viewport.dvMaxZ,
        *reinterpret_cast<volatile float*>(0x00e83a00),*reinterpret_cast<volatile float*>(0x00e83a04));
    DrawStates(device);
    if(TlStride(fvf) && vertices && count) {
        const unsigned char* points=static_cast<const unsigned char*>(vertices);
        const DWORD stride=TlStride(fvf);
        const DWORD uvOffset=20+((fvf&D3DFVF_SPECULAR)?4:0);
        fprintf(LogFile,",\"first_tl_vertices\":[");
        for(DWORD i=0;i<count && i<3;i++) {
            const TLVertex& point=*reinterpret_cast<const TLVertex*>(points+i*stride);
            const float* uv=reinterpret_cast<const float*>(points+i*stride+uvOffset);
            bool hasUv=(fvf&D3DFVF_TEXCOUNT_MASK)!=0;
            fprintf(LogFile,"%s[%.9g,%.9g,%.9g,%.9g,%.9g,%.9g]",i?",":"",point.x,point.y,point.z,point.rhw,hasUv?uv[0]:0,hasUv?uv[1]:0);
        }
        fputc(']',LogFile);
        if(indices && indexCount) {
            fprintf(LogFile,",\"first_used_tl_vertices\":[");
            for(DWORD i=0;i<indexCount && i<3;i++) {
                DWORD index=indices[i];
                if(index>=count) { fprintf(LogFile,"%snull",i?",":""); continue; }
                const TLVertex& point=*reinterpret_cast<const TLVertex*>(points+index*stride);
                fprintf(LogFile,"%s[%.9g,%.9g,%.9g,%.9g]",i?",":"",point.x,point.y,point.z,point.rhw);
            }
            fprintf(LogFile,"],\"first_indices\":[");
            for(DWORD i=0;i<indexCount && i<12;i++) fprintf(LogFile,"%s%u",i?",":"",indices[i]);
            fputc(']',LogFile);
            fprintf(LogFile,",\"first_used_attributes\":[");
            for(DWORD i=0;i<indexCount && i<6;i++) {
                DWORD index=indices[i];
                if(index>=count) { fprintf(LogFile,"%snull",i?",":""); continue; }
                const unsigned char* point=points+index*stride;
                DWORD diffuse=0,specular=0; memcpy(&diffuse,point+16,4);
                if(fvf&D3DFVF_SPECULAR) memcpy(&specular,point+20,4);
                const float* uv=reinterpret_cast<const float*>(point+uvOffset);
                DWORD textureCount=(fvf&D3DFVF_TEXCOUNT_MASK)>>D3DFVF_TEXCOUNT_SHIFT;
                fprintf(LogFile,"%s[%lu,%lu,%lu",i?",":"",index,diffuse,specular);
                for(DWORD t=0;t<textureCount*2;t++) fprintf(LogFile,",%.9g",uv[t]);
                fprintf(LogFile,"]");
            }
            fputc(']',LogFile);
        }
    }
    fprintf(LogFile,"}\n"); fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}

// Frame dump ([dump] frame=N): for every indexed draw of frame N,
// the caller, game return addresses found on the stack above the draw, the
// reflection-pass flags and the screen-space extent of the used vertices; at
// the frame's first landscape draw also the game's block draw list and camera.
// SafeReadV1.h (18 Dec 2026): a fault caught here is counted per call site in the "safe-read" line.
static __declspec(noinline) bool SafeCopy(void* out, const void* in, size_t bytes) { return bw_safe_read::Copy(out, in, bytes, _ReturnAddress()); }
static void DumpBlockList() {
    DWORD head = 0;
    SafeCopy(&head, reinterpret_cast<const void*>(0x00fa92d8), 4);
    float pos[3] = {}, fwd[3] = {}, m[12] = {}, nearPlane = 0;
    SafeCopy(pos, reinterpret_cast<const void*>(0x00ea1db8), sizeof(pos));
    SafeCopy(fwd, reinterpret_cast<const void*>(0x00ea1dd4), sizeof(fwd));
    SafeCopy(m, reinterpret_cast<const void*>(0x00ea9e40), sizeof(m));
    SafeCopy(&nearPlane, reinterpret_cast<const void*>(0x00e839e0), 4);
    fprintf(LogFile, "{\"event\":\"dump-camera\",\"frame\":%ld,\"pos\":[%.3f,%.3f,%.3f],\"fwd\":[%.4f,%.4f,%.4f],\"near\":%.4f,\"ea9e40\":[",
        Frames, pos[0], pos[1], pos[2], fwd[0], fwd[1], fwd[2], nearPlane);
    for (int i = 0; i < 12; ++i) fprintf(LogFile, "%s%.5g", i ? "," : "", m[i]);
    fprintf(LogFile, "],\"blocks\":[");
    DWORD block = head;
    for (int n = 0; block && n < 400; ++n) {
        float x = 0, z = 0; DWORD clip = 0, flags = 0, lod = 0, mode = 0, next = 0;
        const auto b = reinterpret_cast<const unsigned char*>(static_cast<uintptr_t>(block));
        if (!SafeCopy(&x, b + 0x90c, 4) || !SafeCopy(&z, b + 0x910, 4) || !SafeCopy(&clip, b + 0x91c, 4) ||
            !SafeCopy(&flags, b + 0x920, 4) || !SafeCopy(&lod, b + 0x930, 4) || !SafeCopy(&mode, b + 0x938, 4) ||
            !SafeCopy(&next, b + 0x9b8, 4)) break;
        fprintf(LogFile, "%s[%.1f,%.1f,%lu,%lu,%lu,%lu]", n ? "," : "", x, z, clip, flags, lod, mode);
        block = next;
    }
    fprintf(LogFile, "]}\n");
}
// [dump] detail=1 (28 Nov 2026): each dumped draw also lists its stage-0 texture's mean colour and alpha (16 x 16
// samples), stage 0/1 texture states, the vertex and index pointers, uv ranges (both sets), its mean vertex colour
// and a 48 x 27 coverage grid of the viewport (cell centres inside its triangles, hex, row-major): with a shot taken
// at the dumped camera frame the draws covering any screen position can be read off afterwards.
static bool DumpDetail = false;
static DWORD DumpPrimType = D3DPT_TRIANGLELIST;   // set by the indexed/primitive hooks before DumpDraw
static void DumpTextureStats(IDirectDrawSurface7* texture, float out[4]) {
    static std::unordered_map<IDirectDrawSurface7*, std::array<float, 4>> cache;
    out[0] = out[1] = out[2] = out[3] = -1.f;
    if (!texture) return;
    const auto it = cache.find(texture);
    if (it != cache.end()) { for (int k = 0; k < 4; ++k) out[k] = it->second[k]; return; }
    std::array<float, 4> c = {-1.f, -1.f, -1.f, -1.f};
    DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
    if (SUCCEEDED(texture->Lock(nullptr, &desc, DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, nullptr))) {
        const DDPIXELFORMAT& f = desc.ddpfPixelFormat;
        const DWORD bits = f.dwRGBBitCount, masks[4] = {f.dwRBitMask, f.dwGBitMask, f.dwBBitMask, f.dwRGBAlphaBitMask};
        auto channel = [](DWORD v, DWORD m) { if (!m) return 1.f; DWORD sh = 0; while (!((m >> sh) & 1)) ++sh; return float((v & m) >> sh) / float(m >> sh); };
        double sum[3] = {}, wsum = 0, asum = 0;
        if ((bits == 16 || bits == 32) && masks[0] && desc.dwWidth && desc.dwHeight) {
            for (DWORD y = 0; y < 16; ++y) for (DWORD x = 0; x < 16; ++x) {
                const unsigned char* row = static_cast<const unsigned char*>(desc.lpSurface) + size_t((y * 2 + 1) * desc.dwHeight / 32) * desc.lPitch;
                const DWORD px = (x * 2 + 1) * desc.dwWidth / 32;
                DWORD v = 0;
                if (bits == 32) memcpy(&v, row + px * 4, 4); else memcpy(&v, row + px * 2, 2);
                const float a = channel(v, masks[3]);
                for (int k = 0; k < 3; ++k) sum[k] += (0.02 + a) * channel(v, masks[k]);
                wsum += 0.02 + a; asum += a;
            }
            for (int k = 0; k < 3; ++k) c[k] = float(sum[k] / wsum);
            c[3] = float(asum / 256.);
        }
        texture->Unlock(nullptr);
    }
    if (cache.size() < 4096) cache[texture] = c;
    for (int k = 0; k < 4; ++k) out[k] = c[k];
}
// [effects] streak_additive (27 Nov 2026, engine "miracles r3"): faint streak sprites drawn as the game's raster showed them.
// The water miracle's rain (S_RAIN_CONE: SRCALPHA/INVSRCALPHA, no depth write, a pale texture that is almost all
// transparent, mean alpha ~0.02, max ~0.4) was lost in Remix's stochastic alpha blend: a surface that covers a pixel with
// a few percent is taken as a hit in a few percent of the frames and denoised away. Such draws are defined by their state
// and texture alone (blended over, no depth writes, texture alpha mean <= streak_mean and max <= streak_max, alpha-weighted
// colour at least streak_pale bright): they are drawn with additive blending (SRCALPHA/ONE), which the renderer adds to the
// finished picture in display space (rtx.bwAdditiveDisplay) as pale streaks over the scene, depth-tested by the rays.
// Dark low-coverage textures (the game's drop shadows: black) never qualify. 0 = the game's blend (old).
//   streak_log=1: each texture that qualifies (or nearly) is logged once with its statistics.
extern "C" volatile LONG BWTourGameColour;   // ObjectsWhole.inc: tour key 'colour game' (a 2001 raster frame: the game's own draws)
namespace streak_additive {
static bool enabled = false, log = false;
static float meanMax = 0.06f, maxMax = 0.8f, paleMin = 0.5f;
static volatile LONG draws = 0;
// streak_alt=A-B,... (diagnostic): camera frames where it is off (same-run comparisons).
static LONG altFrom[16] = {}, altTo[16] = {}; static int altCount = 0;
static bool AltNow() {
    if (!altCount) return false;
    const LONG f = bw_capture::CameraFrameNow();
    for (int k = 0; k < altCount; ++k) if (f >= altFrom[k] && f <= altTo[k]) return true;
    return false;
}
struct Stats { float mean = -1.f, max = -1.f, pale = -1.f; };
// The statistics are taken over the part of the texture the draw uses (its uv box, in 1/32 steps; an axis spanning a
// whole repeat or more is taken whole): the rain cone uses one quarter-width strip of a shared effects texture.
static Stats TextureStats(IDirectDrawSurface7* texture, int b0, int b1, int b2, int b3) {
    static std::unordered_map<unsigned long long, Stats> cache;
    static SRWLOCK lock = SRWLOCK_INIT;
    const unsigned long long key = (unsigned long long)(uintptr_t)texture << 24 ^ (unsigned long long)(((b0 & 63) << 18) | ((b1 & 63) << 12) | ((b2 & 63) << 6) | (b3 & 63));
    AcquireSRWLockShared(&lock);
    const auto it = cache.find(key);
    if (it != cache.end()) { const Stats s = it->second; ReleaseSRWLockShared(&lock); return s; }
    ReleaseSRWLockShared(&lock);
    Stats s;
    DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
    if (SUCCEEDED(texture->Lock(nullptr, &desc, DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, nullptr))) {
        const DDPIXELFORMAT& f = desc.ddpfPixelFormat;
        const DWORD bits = f.dwRGBBitCount, masks[4] = {f.dwRBitMask, f.dwGBitMask, f.dwBBitMask, f.dwRGBAlphaBitMask};
        auto channel = [](DWORD v, DWORD m) { DWORD sh = 0; while (!((m >> sh) & 1)) ++sh; return float((v & m) >> sh) / float(m >> sh); };
        if ((bits == 16 || bits == 32) && masks[0] && masks[1] && masks[2] && masks[3] && !(f.dwFlags & DDPF_FOURCC) && desc.dwWidth && desc.dwHeight && desc.lpSurface) {
            const DWORD n = 64;
            double asum = 0, lsum = 0; float amax = 0.f;
            for (DWORD y = 0; y < n; ++y) {
                const float fv = (float(b2) + (float(b3 - b2)) * (float(y) + .5f) / float(n)) / 32.f;
                const DWORD py = DWORD(int(std::floor((fv - std::floor(fv)) * float(desc.dwHeight)))) % desc.dwHeight;
                const unsigned char* row = static_cast<const unsigned char*>(desc.lpSurface) + size_t(py) * desc.lPitch;
                for (DWORD x = 0; x < n; ++x) {
                    const float fu = (float(b0) + (float(b1 - b0)) * (float(x) + .5f) / float(n)) / 32.f;
                    const DWORD px = DWORD(int(std::floor((fu - std::floor(fu)) * float(desc.dwWidth)))) % desc.dwWidth;
                    DWORD v = 0;
                    if (bits == 32) memcpy(&v, row + px * 4, 4); else memcpy(&v, row + px * 2, 2);
                    const float a = channel(v, masks[3]);
                    asum += a; amax = (std::max)(amax, a);
                    lsum += a * (.2126f * channel(v, masks[0]) + .7152f * channel(v, masks[1]) + .0722f * channel(v, masks[2]));
                }
            }
            s.mean = float(asum / double(n * n)); s.max = amax; s.pale = asum > 0 ? float(lsum / asum) : 0.f;
        }
        texture->Unlock(nullptr);
    }
    AcquireSRWLockExclusive(&lock);
    if (cache.size() < 8192) cache[key] = s;
    ReleaseSRWLockExclusive(&lock);
    return s;
}
// The draw's uv box in 1/32 steps (b0..b1 across u, b2..b3 across v), each axis within one repeat: 0..32 when it spans one
// or more, else floor/ceil of its range shifted so it starts in [0, 32).
static bool UvBox(DWORD fvf, const void* vertices, DWORD count, const WORD* indices, DWORD indexCount, int box[4]) {
    const DWORD stride = TlStride(fvf);
    if (!stride || !vertices || !count || count > 65536 || ((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT) == 0) return false;
    const DWORD uvOffset = 16 + ((fvf & D3DFVF_DIFFUSE) ? 4 : 0) + ((fvf & D3DFVF_SPECULAR) ? 4 : 0);
    static thread_local std::vector<unsigned char> copy;
    copy.resize(size_t(count) * stride);
    if (!SafeCopy(copy.data(), vertices, copy.size())) return false;
    float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
    const DWORD n = indices ? indexCount : count;
    for (DWORD k = 0; k < n; ++k) {
        const DWORD i = indices ? indices[k] : k; if (i >= count) continue;
        float uv[2];
        memcpy(uv, copy.data() + size_t(i) * stride + uvOffset, 8);
        for (int a = 0; a < 2; ++a) { lo[a] = (std::min)(lo[a], uv[a]); hi[a] = (std::max)(hi[a], uv[a]); }
    }
    for (int a = 0; a < 2; ++a) {
        if (!std::isfinite(lo[a]) || !std::isfinite(hi[a]) || lo[a] > hi[a]) return false;
        if (hi[a] - lo[a] >= 1.f) { box[2 * a] = 0; box[2 * a + 1] = 32; continue; }
        const float base = std::floor(lo[a]);
        int b0 = int(std::floor((lo[a] - base) * 32.f)), b1 = int(std::ceil((hi[a] - base) * 32.f));
        if (b1 <= b0) b1 = b0 + 1;
        if (b1 - b0 > 32) b1 = b0 + 32;
        box[2 * a] = b0; box[2 * a + 1] = b1;   // b1 may exceed 32 (wraps in the sampling)
    }
    return true;
}
struct Scope {
    IDirect3DDevice7* device = nullptr; DWORD dest = 0;
    Scope(IDirect3DDevice7* d, DWORD fvf, const void* vertices, DWORD count, const WORD* indices, DWORD indexCount) {
        if ((!enabled && !log) || !d || influence_ring::converting || BWTourGameColour) return;
        DWORD blend = 0, src = 0, dst = 0, zw = 1;
        if (FAILED(d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) || !blend ||
            FAILED(d->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src)) || src != D3DBLEND_SRCALPHA ||
            FAILED(d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst)) || dst != D3DBLEND_INVSRCALPHA ||
            FAILED(d->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zw)) || zw) return;
        int box[4];
        if (!UvBox(fvf, vertices, count, indices, indexCount, box)) return;
        IDirectDrawSurface7* texture = nullptr;
        if (FAILED(d->GetTexture(0, &texture)) || !texture) return;
        const Stats s = TextureStats(texture, box[0], box[1], box[2], box[3]);
        const bool take = enabled && !AltNow() && s.mean >= 0.f && s.mean <= meanMax && s.max <= maxMax && s.max > 0.02f && s.pale >= paleMin;
        if (log && LogFile) {
            static std::unordered_map<unsigned long long, int> seen;
            static SRWLOCK seenLock = SRWLOCK_INIT;
            AcquireSRWLockExclusive(&seenLock);
            const bool first = seen.size() < 512 && seen.emplace((unsigned long long)(uintptr_t)texture << 16 ^ (unsigned long long)((box[0] << 8) | box[1]) ^ (unsigned long long)take << 63, 1).second;
            ReleaseSRWLockExclusive(&seenLock);
            if (first) {
                AcquireSRWLockExclusive(&LogLock);
                fprintf(LogFile, "{\"event\":\"streak-texture\",\"frame\":%ld,\"camera\":%ld,\"texture\":\"%p\",\"uv_box\":[%d,%d,%d,%d],\"mean_alpha\":%.4f,\"max_alpha\":%.3f,\"pale\":%.3f,\"fvf\":%lu,\"count\":%lu,\"taken\":%d}\n",
                    Frames, bw_capture::CameraFrameNow(), static_cast<void*>(texture), box[0], box[1], box[2], box[3], s.mean, s.max, s.pale, fvf, count, take ? 1 : 0);
                fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
            }
        }
        texture->Release();
        if (!take) return;
        if (SUCCEEDED(d->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE))) { device = d; dest = dst; InterlockedIncrement(&draws); }
    }
    ~Scope() { if (device) device->SetRenderState(D3DRENDERSTATE_DESTBLEND, dest); }
};
} // namespace streak_additive
// [effects] additive_specular (27 Nov 2026, engine "miracles r3"): the game passes its dynamic lights (the fireball's
// burst, lightning) in the specular vertex colour, which D3D adds after texturing (with D3DRENDERSTATE_SPECULARENABLE)
// and Remix ignores. During a fireball burst the one-shot bubbles near it (additive meshes) carry specular up to
// ~135,95,55 (0 otherwise) and in 2001 glow white-hot in a column above the burst. For additive draws (SRCALPHA/ONE or
// ONE/ONE) with specular enabled, the specular is folded into the diffuse colour for the draw (diffuse + specular, per
// channel, clamped), so the display-space add carries the burst's light as the raster did (texture x (diffuse + spec)
// instead of texture x diffuse + spec: slightly less, tinted by the texture). The game's colours are restored after.
// 0 = ignored (old).
namespace additive_specular {
static bool enabled = false;
static int mode = 0;
static volatile LONG draws = 0;
static thread_local std::vector<DWORD> savedDiffuse;
struct Scope {
    unsigned char* base = nullptr; DWORD stride = 0;
    Scope(IDirect3DDevice7* d, DWORD fvf, void* vertices, DWORD count) {
        if (!enabled || !d || !vertices || !count || !(fvf & D3DFVF_DIFFUSE) || !(fvf & D3DFVF_SPECULAR) || streak_additive::AltNow() || BWTourGameColour) return;   // streak_alt: off too
        const DWORD s = TlStride(fvf); if (!s) return;
        DWORD blend = 0, src = 0, dst = 0, spec = 0;
        if (FAILED(d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) || !blend ||
            FAILED(d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst)) || dst != D3DBLEND_ONE ||
            FAILED(d->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src)) || (src != D3DBLEND_SRCALPHA && src != D3DBLEND_ONE)) return;
        d->GetRenderState(D3DRENDERSTATE_SPECULARENABLE, &spec);
        unsigned char* b = static_cast<unsigned char*>(vertices);
        bool any = false;
        for (DWORD i = 0; i < count; ++i) {
            DWORD sp = 0; if (!SafeCopy(&sp, b + size_t(i) * s + 20, 4)) return;
            if (sp & 0x00ffffffu) { any = true; break; }
        }
        if (!any) return;
        static volatile LONG logged = 0;
        if (LogFile && InterlockedIncrement(&logged) <= 8) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"additive-specular\",\"frame\":%ld,\"camera\":%ld,\"specular_enable\":%lu,\"mode\":%d,\"count\":%lu}\n", Frames, bw_capture::CameraFrameNow(), spec, mode, count);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
        if (!spec && mode < 2) return;   // additive_specular=2: folded whatever the state says (diagnostic)
        // The raster added the specular untextured; folded into the diffuse it is multiplied by the texture, so it is
        // divided by the texture's mean (alpha-weighted) brightness over the draw's uv box first (at most x2: the mean is no texel's).
        float gain = 1.f;
        {
            int box[4]; IDirectDrawSurface7* texture = nullptr;
            if (streak_additive::UvBox(fvf, vertices, count, nullptr, 0, box) && SUCCEEDED(d->GetTexture(0, &texture)) && texture) {
                const streak_additive::Stats st = streak_additive::TextureStats(texture, box[0], box[1], box[2], box[3]);
                if (st.pale > 0.f) gain = 1.f / (std::max)(st.pale, 0.5f);
                texture->Release();
            }
        }
        savedDiffuse.resize(count);
        for (DWORD i = 0; i < count; ++i) {
            DWORD c = 0, sp = 0;
            if (!SafeCopy(&c, b + size_t(i) * s + 16, 4) || !SafeCopy(&sp, b + size_t(i) * s + 20, 4)) { savedDiffuse.clear(); return; }
            savedDiffuse[i] = c;
        }
        for (DWORD i = 0; i < count; ++i) {
            DWORD sp = 0; memcpy(&sp, b + size_t(i) * s + 20, 4);
            const DWORD c = savedDiffuse[i];
            DWORD out = c & 0xff000000u;
            for (int sh = 0; sh < 24; sh += 8) out |= (std::min)(DWORD(255), ((c >> sh) & DWORD(255)) + DWORD(float((sp >> sh) & DWORD(255)) * gain + .5f)) << sh;
            memcpy(b + size_t(i) * s + 16, &out, 4);
        }
        base = b; stride = s; InterlockedIncrement(&draws);
    }
    ~Scope() { if (base) { for (size_t i = 0; i < savedDiffuse.size(); ++i) memcpy(base + i * stride + 16, &savedDiffuse[i], 4); savedDiffuse.clear(); } }
};
} // namespace additive_specular
static void DumpDrawDetail(IDirect3DDevice7* device, DWORD fvf, const void* vertices, DWORD count, const WORD* indices, DWORD indexCount, DWORD stride) {
    IDirectDrawSurface7* t0 = nullptr; IDirectDrawSurface7* t1 = nullptr;
    device->GetTexture(0, &t0); device->GetTexture(1, &t1);
    float ts[4]; DumpTextureStats(t0, ts);
    DWORD s0[5] = {}, s1[3] = {};
    const D3DTEXTURESTAGESTATETYPE q0[5] = {D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_TEXCOORDINDEX, D3DTSS_ADDRESS};
    for (int k = 0; k < 5; ++k) device->GetTextureStageState(0, q0[k], &s0[k]);
    const D3DTEXTURESTAGESTATETYPE q1[3] = {D3DTSS_COLOROP, D3DTSS_ALPHAOP, D3DTSS_TEXCOORDINDEX};
    for (int k = 0; k < 3; ++k) device->GetTextureStageState(1, q1[k], &s1[k]);
    fprintf(LogFile, ",\"tex_rgba\":[%.3f,%.3f,%.3f,%.3f],\"stage0\":[%lu,%lu,%lu,%lu,%lu],\"tex1\":\"%p\",\"stage1\":[%lu,%lu,%lu],\"vb\":\"%p\",\"ib\":\"%p\",\"ptype\":%lu",
        ts[0], ts[1], ts[2], ts[3], s0[0], s0[1], s0[2], s0[3], s0[4], static_cast<void*>(t1), s1[0], s1[1], s1[2], vertices, static_cast<const void*>(indices), DumpPrimType);
    if (t0) t0->Release();
    if (t1) t1->Release();
    const DWORD textures = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    const DWORD uvOffset = 16 + 4 + ((fvf & D3DFVF_SPECULAR) ? 4 : 0);
    const DWORD sets = (std::min)(textures, DWORD(2));
    float uvLo[4] = {1e30f, 1e30f, 1e30f, 1e30f}, uvHi[4] = {-1e30f, -1e30f, -1e30f, -1e30f};
    double col[3] = {}, spec[4] = {}; DWORD used = 0;
    const bool hasSpecular = (fvf & D3DFVF_SPECULAR) != 0;
    const DWORD n = indices ? indexCount : count;
    for (DWORD k = 0; k < n; ++k) {
        const DWORD i = indices ? indices[k] : k; if (i >= count) continue;
        const unsigned char* v = static_cast<const unsigned char*>(vertices) + size_t(i) * stride;
        DWORD c = 0, sp = 0; float uv[4] = {};
        if (!SafeCopy(&c, v + 16, 4) || (sets && !SafeCopy(uv, v + uvOffset, 8 * sets))) break;
        for (DWORD j = 0; j < 2 * sets; ++j) { uvLo[j] = (std::min)(uvLo[j], uv[j]); uvHi[j] = (std::max)(uvHi[j], uv[j]); }
        col[0] += (c >> 16) & 0xff; col[1] += (c >> 8) & 0xff; col[2] += c & 0xff; ++used;
        if (hasSpecular && SafeCopy(&sp, v + 20, 4)) { spec[0] += (sp >> 16) & 0xff; spec[1] += (sp >> 8) & 0xff; spec[2] += sp & 0xff; spec[3] += sp >> 24; }
    }
    if (used) fprintf(LogFile, ",\"vcol\":[%.0f,%.0f,%.0f]", col[0] / used, col[1] / used, col[2] / used);
    if (used && hasSpecular) {   // 24 Nov 2026: the specular colour and its alpha (the game's per-vertex fog factor) and the fog switch
        DWORD fog = 0; device->GetRenderState(D3DRENDERSTATE_FOGENABLE, &fog);
        fprintf(LogFile, ",\"spec\":[%.0f,%.0f,%.0f,%.0f],\"fog\":%lu", spec[0] / used, spec[1] / used, spec[2] / used, spec[3] / used, fog);
    }
    if (sets) fprintf(LogFile, ",\"uv0\":[%.3f,%.3f,%.3f,%.3f]", uvLo[0], uvHi[0], uvLo[1], uvHi[1]);
    if (sets) {   // 23 Nov 2026 (additive survey): the stage-0 texture inside the used uv box (8 x 8 samples): mean rgb, mean and max alpha
        IDirectDrawSurface7* tb = nullptr; device->GetTexture(0, &tb);
        float box[5] = {-1.f, -1.f, -1.f, -1.f, -1.f};
        DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
        if (tb && SUCCEEDED(tb->Lock(nullptr, &desc, DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, nullptr))) {
            const DDPIXELFORMAT& f = desc.ddpfPixelFormat;
            const DWORD bits = f.dwRGBBitCount, masks[4] = {f.dwRBitMask, f.dwGBitMask, f.dwBBitMask, f.dwRGBAlphaBitMask};
            auto channel = [](DWORD v, DWORD m) { if (!m) return 1.f; DWORD sh = 0; while (!((m >> sh) & 1)) ++sh; return float((v & m) >> sh) / float(m >> sh); };
            if ((bits == 16 || bits == 32) && masks[0] && desc.dwWidth && desc.dwHeight) {
                double s[4] = {}; float amax = 0.f;
                for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) {
                    float u = uvLo[0] + (uvHi[0] - uvLo[0]) * (x + .5f) / 8.f, v = uvLo[1] + (uvHi[1] - uvLo[1]) * (y + .5f) / 8.f;
                    u -= std::floor(u); v -= std::floor(v);
                    const DWORD px = (std::min)(desc.dwWidth - 1, DWORD(u * desc.dwWidth)), py = (std::min)(desc.dwHeight - 1, DWORD(v * desc.dwHeight));
                    const unsigned char* row = static_cast<const unsigned char*>(desc.lpSurface) + size_t(py) * desc.lPitch;
                    DWORD p = 0; if (bits == 32) memcpy(&p, row + px * 4, 4); else memcpy(&p, row + px * 2, 2);
                    for (int k = 0; k < 4; ++k) s[k] += channel(p, masks[k]);
                    amax = (std::max)(amax, channel(p, masks[3]));
                }
                for (int k = 0; k < 4; ++k) box[k] = float(s[k] / 64.);
                box[4] = amax;
            }
            tb->Unlock(nullptr);
        }
        if (tb) tb->Release();
        fprintf(LogFile, ",\"tex_box\":[%.3f,%.3f,%.3f,%.3f,%.3f]", box[0], box[1], box[2], box[3], box[4]);
    }
    if (sets > 1) fprintf(LogFile, ",\"uv1\":[%.3f,%.3f,%.3f,%.3f]", uvLo[2], uvHi[2], uvLo[3], uvHi[3]);
    // Coverage grid.
    D3DVIEWPORT7 vp = {};
    if (FAILED(device->GetViewport(&vp)) || !vp.dwWidth || !vp.dwHeight) return;
    constexpr int GX = 48, GY = 27;
    unsigned char grid[GX * GY] = {};
    auto vertexAt = [&](DWORD k, float out[2]) {
        const DWORD i = indices ? (k < indexCount ? indices[k] : 0xffffu) : k;
        if (i >= count) return false;
        float p[2]; if (!SafeCopy(p, static_cast<const unsigned char*>(vertices) + size_t(i) * stride, 8)) return false;
        out[0] = p[0]; out[1] = p[1]; return true;
    };
    auto triangle = [&](const float* a, const float* b, const float* c) {
        const float x0 = (std::min)(a[0], (std::min)(b[0], c[0])), x1 = (std::max)(a[0], (std::max)(b[0], c[0]));
        const float y0 = (std::min)(a[1], (std::min)(b[1], c[1])), y1 = (std::max)(a[1], (std::max)(b[1], c[1]));
        const float area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
        if (area == 0.f) return;
        const int gx0 = (std::max)(0, int((x0 - float(vp.dwX)) / float(vp.dwWidth) * GX - .5f)), gx1 = (std::min)(GX - 1, int((x1 - float(vp.dwX)) / float(vp.dwWidth) * GX + .5f));
        const int gy0 = (std::max)(0, int((y0 - float(vp.dwY)) / float(vp.dwHeight) * GY - .5f)), gy1 = (std::min)(GY - 1, int((y1 - float(vp.dwY)) / float(vp.dwHeight) * GY + .5f));
        for (int gy = gy0; gy <= gy1; ++gy) for (int gx = gx0; gx <= gx1; ++gx) {
            const float px = float(vp.dwX) + (gx + .5f) * float(vp.dwWidth) / GX, py = float(vp.dwY) + (gy + .5f) * float(vp.dwHeight) / GY;
            const float w0 = (b[0] - px) * (c[1] - py) - (b[1] - py) * (c[0] - px);
            const float w1 = (c[0] - px) * (a[1] - py) - (c[1] - py) * (a[0] - px);
            const float w2 = (a[0] - px) * (b[1] - py) - (a[1] - py) * (b[0] - px);
            if ((w0 >= 0 && w1 >= 0 && w2 >= 0) || (w0 <= 0 && w1 <= 0 && w2 <= 0)) grid[gy * GX + gx] = 1;
        }
    };
    const DWORD m = indices ? indexCount : count;
    float a[2], b[2], c[2];
    if (DumpPrimType == D3DPT_TRIANGLELIST) {
        for (DWORD k = 0; k + 2 < m; k += 3) if (vertexAt(k, a) && vertexAt(k + 1, b) && vertexAt(k + 2, c)) triangle(a, b, c);
    } else if (DumpPrimType == D3DPT_TRIANGLESTRIP) {
        for (DWORD k = 0; k + 2 < m; ++k) if (vertexAt(k, a) && vertexAt(k + 1, b) && vertexAt(k + 2, c)) triangle(a, b, c);
    } else if (DumpPrimType == D3DPT_TRIANGLEFAN) {
        if (vertexAt(0, a)) for (DWORD k = 1; k + 1 < m; ++k) if (vertexAt(k, b) && vertexAt(k + 1, c)) triangle(a, b, c);
    }
    fprintf(LogFile, ",\"grid\":\"");
    for (int k = 0; k < GX * GY; k += 4) fprintf(LogFile, "%x", unsigned(grid[k] | (grid[k + 1] << 1) | (grid[k + 2] << 2) | (grid[k + 3] << 3)));
    fprintf(LogFile, "\"");
}
static std::uint64_t DumpTextureKey(IDirect3DDevice7* device);   // 10 Dec 2026: Remix key of the stage-0 texture (defined after ObjectsWhole.inc)
static void DumpDraw(IDirect3DDevice7* device, void* caller, const void* returnSlot, DWORD fvf, const void* vertices, DWORD count, const WORD* indices, DWORD indexCount, int skyKind, const char* call = "indexed") {
    if (!DumpNow || !LogFile) return;
    static LONG listedFrame = 0;
    AcquireSRWLockExclusive(&LogLock);
    if (listedFrame != Frames && caller == reinterpret_cast<void*>(0x0082f919)) { listedFrame = Frames; DumpBlockList(); }
    DWORD landMirror = 0, cloudMirror = 0; float heightScale = 0;
    SafeCopy(&landMirror, reinterpret_cast<const void*>(0x00fa92dc), 4);
    SafeCopy(&cloudMirror, reinterpret_cast<const void*>(0x00fa2774), 4);
    SafeCopy(&heightScale, reinterpret_cast<const void*>(0x00c3720c), 4);
    DWORD primitive = 0, submesh = 0, submeshFlags = 0;
    if (caller == reinterpret_cast<void*>(0x0082f919) && SafeCopy(&primitive, reinterpret_cast<const void*>(0x00f0517c), 4) &&
        SafeCopy(&submesh, reinterpret_cast<const void*>(0x00fa93bc), 4) && submesh) SafeCopy(&submeshFlags, reinterpret_cast<const void*>(static_cast<uintptr_t>(submesh)), 4);
    fprintf(LogFile, "{\"event\":\"dump-draw\",\"frame\":%ld,\"call\":\"%s\",\"prim\":\"%08lx\",\"submesh_flags\":%lu,", Frames, call, primitive, submeshFlags);
    {   // 30 Nov 2026: primitive type, vertex buffer and the primitive's own counts (eyes and whiskers survey).
        DWORD primCounts[3] = {}; unsigned char primFlags = 0;
        if (primitive) { SafeCopy(primCounts, reinterpret_cast<const void*>(static_cast<uintptr_t>(primitive) + 0x10), 12); SafeCopy(&primFlags, reinterpret_cast<const void*>(static_cast<uintptr_t>(primitive) + 5), 1); }
        fprintf(LogFile, "\"type\":%lu,\"vb\":\"%p\",\"prim_verts\":%lu,\"prim_tris\":%lu,\"prim_b5\":%u,", DumpPrimType, vertices, primCounts[0] & 0xffffu, primCounts[2], unsigned(primFlags));
    }
    fprintf(LogFile, "\"seq\":%ld,\"caller\":\"%p\",\"fa92dc\":%lu,\"fa2774\":%lu,\"c3720c\":%.4f,\"fvf\":%lu,\"count\":%lu,\"indices\":%lu,\"sky\":%d,",
        ++DumpSequence, caller, landMirror, cloudMirror, heightScale, fvf, count, indexCount, skyKind | (sky_time::IsMist(caller, returnSlot) ? 16 : 0));
    {   // Blend, depth and lighting states and the stage-0 texture.
        static const D3DRENDERSTATETYPE states[] = {D3DRENDERSTATE_ALPHABLENDENABLE, D3DRENDERSTATE_SRCBLEND, D3DRENDERSTATE_DESTBLEND,
            D3DRENDERSTATE_ALPHATESTENABLE, D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_ZWRITEENABLE, D3DRENDERSTATE_ZFUNC, D3DRENDERSTATE_TEXTUREFACTOR, D3DRENDERSTATE_CULLMODE,
            D3DRENDERSTATE_ZBIAS};   // 27 Nov 2026 (food pile / campfire round): depth bias appended
        fprintf(LogFile, "\"states\":[");
        for (size_t k = 0; k < sizeof(states) / sizeof(states[0]); ++k) { DWORD v = 0; device->GetRenderState(states[k], &v); fprintf(LogFile, "%s%lu", k ? "," : "", v); }
        IDirectDrawSurface7* texture = nullptr; DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
        if (SUCCEEDED(device->GetTexture(0, &texture)) && texture) { texture->GetSurfaceDesc(&desc); }
        DWORD colorOp = 0; device->GetTextureStageState(0, D3DTSS_COLOROP, &colorOp);
        fprintf(LogFile, "],\"texture\":\"%p\",\"tex_key\":\"%016llX\",\"tex_size\":[%lu,%lu],\"colorop\":%lu,\"stack\":[", texture, static_cast<unsigned long long>(texture ? DumpTextureKey(device) : 0), desc.dwWidth, desc.dwHeight, colorOp);
        if (texture) texture->Release();
    }
    const auto slot = reinterpret_cast<const DWORD*>(returnSlot);
    int found = 0;
    for (int i = 1; i < 160 && found < 10; ++i) {
        DWORD value = 0;
        if (!SafeCopy(&value, slot + i, 4)) break;
        if (value >= 0x00401000 && value < 0x008a0000) fprintf(LogFile, "%s\"+%x:%lx\"", found++ ? "," : "", i * 4, value);
    }
    fprintf(LogFile, "]");
    const DWORD stride = TlStride(fvf);
    if (stride && vertices && count) {
        float lo[4] = {1e30f, 1e30f, 1e30f, 1e30f}, hi[4] = {-1e30f, -1e30f, -1e30f, -1e30f};
        DWORD alphaLo = 255, alphaHi = 0, badDepth = 0;
        const DWORD n = indices ? indexCount : count;
        for (DWORD k = 0; k < n; ++k) {
            const DWORD i = indices ? indices[k] : k;
            if (i >= count) continue;
            TLVertex p;
            if (!SafeCopy(&p, static_cast<const unsigned char*>(vertices) + i * stride, sizeof(p))) break;
            const float v[4] = {p.x, p.y, p.z, p.rhw};
            for (int c = 0; c < 4; ++c) { lo[c] = (std::min)(lo[c], v[c]); hi[c] = (std::max)(hi[c], v[c]); }
            alphaLo = (std::min)(alphaLo, DWORD(p.diffuse >> 24)); alphaHi = (std::max)(alphaHi, DWORD(p.diffuse >> 24));
            if (std::abs(p.z + p.rhw - 1) > 0.002f) ++badDepth;
        }
        TLVertex first = {};
        SafeCopy(&first, vertices, sizeof(first));
        fprintf(LogFile, ",\"sx\":[%.1f,%.1f],\"sy\":[%.1f,%.1f],\"z\":[%.5f,%.5f],\"rhw\":[%.5f,%.5f],\"alpha\":[%lu,%lu],\"bad_depth\":%lu,\"diffuse0\":\"%08lx\"",
            lo[0], hi[0], lo[1], hi[1], lo[2], hi[2], lo[3], hi[3], alphaLo, alphaHi, badDepth, first.diffuse);
        {   // 23 Nov 2026 (additive survey): the used vertices back in world space by the game's CPU camera (as the conversion places them)
            const CpuCamera cam = CpuCamera::Read();
            float wlo[3] = {1e30f, 1e30f, 1e30f}, whi[3] = {-1e30f, -1e30f, -1e30f}; DWORD placed = 0;
            for (DWORD k = 0; cam.valid && k < n; ++k) {
                const DWORD i = indices ? indices[k] : k;
                if (i >= count) continue;
                TLVertex p;
                if (!SafeCopy(&p, static_cast<const unsigned char*>(vertices) + i * stride, sizeof(p))) break;
                float w[3];
                if (!(p.rhw > 0.f) || !cam.Unproject(p.x, p.y, p.rhw, 0.f, w)) continue;
                for (int c = 0; c < 3; ++c) { wlo[c] = (std::min)(wlo[c], w[c]); whi[c] = (std::max)(whi[c], w[c]); }
                ++placed;
            }
            if (placed) fprintf(LogFile, ",\"wlo\":[%.2f,%.2f,%.2f],\"whi\":[%.2f,%.2f,%.2f]", wlo[0], wlo[1], wlo[2], whi[0], whi[1], whi[2]);
        }
        if (DumpDetail) DumpDrawDetail(device, fvf, vertices, count, indices, indexCount, stride);
    }
    fprintf(LogFile, "}\n");
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}

#ifdef BW_LABEL_TRACE
#include "NativeLandscapeTraceV1.h"
#include "LabelDrawTraceV1.inc"
#endif
namespace block64_fallback = bw_inland_block64_fallback_v1;
namespace block64_atlas = bw_inland_block64_atlas_v1;
namespace block64_fog = bw_inland_block64_fog_v2;

enum class InlandBlock64Seam : unsigned { Orthographic, EndScene };

namespace native_terrain_primary_v1 {
static void SubmitInlandBlock64AtSeam(IDirect3DDevice7* device, InlandBlock64Seam seam);
static void SubmitInlandBlock54AtSeam(IDirect3DDevice7* device, InlandBlock64Seam seam);
}

struct InlandBlock54Frame {
    block64_fallback::Donor* donor;
    DWORD record, selector, recipe;
    IDirectDrawSurface7* surface;
    const char* captureRefusal;
    bool ordinarySeen;
    bool attempted;
    bool orthographicSeen;
    bool reverseWinding;
    block64_fog::Snapshot fog;
};

struct InlandBlock64Frame {
    IDirect3DDevice7* device;
    LONG frame;
    block64_fallback::Donor* donor;
    bool ordinary64;
    bool attempted;
    bool orthographicSeen;
    bool ordinaryPayloadOffered;
    block64_fog::Snapshot fog;
    InlandBlock54Frame block54;
};
static thread_local InlandBlock64Frame InlandBlock64Scene = {};
static volatile LONG InlandBlock64StateFailed = 0;

static void CloseInlandBlock64Scene() {
    if (InlandBlock64Scene.donor || InlandBlock64Scene.block54.donor || InlandBlock64Scene.block54.surface) {
        ShadowOwnerGuard guard;
        block64_fallback::Release(InlandBlock64Scene.donor);
        block64_fallback::Release(InlandBlock64Scene.block54.donor);
        if (InlandBlock64Scene.block54.surface) InlandBlock64Scene.block54.surface->Release();
    }
    InlandBlock64Scene = {};
}

static bool IsInlandBlock64Scene(IDirect3DDevice7* device) {
    return InlandBlock64Scene.device && InlandBlock64Scene.device == device &&
        InlandBlock64Scene.frame == InterlockedCompareExchange(&Frames, 0, 0);
}

namespace rain_lines { static bool Pending(); static void Flush(IDirect3DDevice7* d); static void Discard(); }   // Weather.inc
namespace storm_cloud_vb { static bool Pending(); static void Flush(IDirect3DDevice7* d); }   // [weather] storm_cloud_vb batch (below)
static HRESULT STDMETHODCALLTYPE TraceEndInlandBlock64Scene(IDirect3DDevice7* device) {
    if (InlandBlock64Scene.device == device) {
        native_terrain_primary_v1::SubmitInlandBlock64AtSeam(device, InlandBlock64Seam::EndScene);
        native_terrain_primary_v1::SubmitInlandBlock54AtSeam(device, InlandBlock64Seam::EndScene);
        CloseInlandBlock64Scene();
    }
    if(rain_lines::Pending()) rain_lines::Flush(device);   // [weather] rain_lines batch
    ui_defer::Flush(device);   // UI last, after the world draws made at EndScene
    return reinterpret_cast<BeginFn>(OriginalTable[6])(device);
}

// runblack.exe builds the hardware projection (FUN_0082b2d0: far 5000, near from
// [0xE839E0]) only at start-up and on some window changes, but computes the near
// plane every frame from the camera height (FUN_005e2f30). A session that never
// rebuilds keeps near = 0: a singular projection that defeats world conversion and
// gives Remix no camera. Rebuild only the depth terms, as the game's builder would.
#ifdef BW_WORLD_ADAPTER
#include "HandProbe.inc"
// [objects] intro_eye_fit (10 Dec 2026): the New Game opening cutscene draws its family's 2001 eyeballs and eyelids
// (Data\Misc\Eyes, animated by the game: gaze and blinks) at fixed places on each head, made for the 2001 faces. The
// installed sculpts put their eyes elsewhere (the father's 2.2 cm lower and 5.8 cm further back, the boy's lower and
// closer together; the mother's match). Each entry moves one figure's eye draws, left and right, by an offset in that
// figure's head-bone space (x,y,z per side) onto the sculpt's own eyes:  <replacement file substring>:lx,ly,lz,rx,ry,rz
// entries separated by |. The head is the one the skinned replacement drew last (each head is drawn just before its
// eyes). Empty (old): the eyes stay where the game puts them. captures/2026-12-10-intro-eyes/
namespace intro_eyes {
struct Fit { std::wstring key; float off[6]; };
static std::vector<Fit> fits;
static int headFit = -1; static LONG headFrame = -1; static float head[12] = {};   // last intro head drawn: fit index, frame, bone->world 4x3
static float headLift = 0.f;   // [objects] ground_lift given to that head's figure (its eyes move with it)
static void Parse(const wchar_t* text) {
    fits.clear(); std::wstring all(text); size_t at = 0;
    while (at < all.size()) {
        size_t end = all.find(L'|', at); if (end == std::wstring::npos) end = all.size();
        const std::wstring item = all.substr(at, end - at); const size_t colon = item.find(L':');
        Fit f = {}; if (colon != std::wstring::npos && swscanf_s(item.c_str() + colon + 1, L"%f,%f,%f,%f,%f,%f", &f.off[0], &f.off[1], &f.off[2], &f.off[3], &f.off[4], &f.off[5]) == 6) { f.key = item.substr(0, colon); fits.push_back(f); }
        at = end + 1;
    }
}
static void NoteHead(const std::wstring& file, const float* boneWorld, LONG frame) {   // from the skinned replacement's pose
    if (fits.empty()) return;
    for (size_t i = 0; i < fits.size(); ++i) if (file.find(fits[i].key) != std::wstring::npos) { headFit = int(i); headFrame = frame; memcpy(head, boneWorld, sizeof(head)); headLift = 0.f; return; }
    headFit = -1;
}
}  // namespace intro_eyes
#include "ObjectsWhole.inc"
static std::uint64_t DumpTextureKey(IDirect3DDevice7* device) { return objects_whole::TextureKey(device); }
#include "ColourProbe.inc"
#include "Strands.inc"   // [objects] strand_fix (18 Dec 2026): the game's hair strands in world space
#endif
static volatile LONG ProjectionRepairs = 0;
static void RepairNearZeroProjection(IDirect3DDevice7* device) {
    D3DMATRIX p = {};
    if (FAILED(device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &p))) return;
    if (std::abs(p._34 - 1) > .001f || std::abs(p._44) > .001f || p._43 != 0.f || p._33 != 1.f) return;
    // Same near plane the game's CPU transform uses (rhw = near / W).
    const float nearPlane = *reinterpret_cast<volatile float*>(0x00e839e0);
    constexpr float FarPlane = 5000.f;
    if (!std::isfinite(nearPlane) || nearPlane <= 0.f || nearPlane >= FarPlane) return;
    p._33 = FarPlane / (FarPlane - nearPlane);
    p._43 = -p._33 * nearPlane;
    if (FAILED(TraceTransform(device, D3DTRANSFORMSTATE_PROJECTION, &p))) return;
    const LONG repairs = InterlockedIncrement(&ProjectionRepairs);
    if (repairs == 1 || repairs % 600 == 0) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"projection-near-repaired\",\"repairs\":%ld,\"near\":%.6g,\"frame\":%ld}\n", repairs, nearPlane, Frames);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
}
namespace fire_lights { static void Light(IDirect3DDevice7* device); }
namespace weather_flash { static void Light(IDirect3DDevice7* device); }   // [weather] flash_light (Weather.inc)
namespace soft_mist { static void Lights(IDirect3DDevice7* device); }
namespace lit_additive { static volatile LONG draws = 0; }   // [effects] lit_additive (draws changed; logged with the counters)
namespace lit_survey { static bool on = false; static void Note(IDirect3DDevice7* d, DWORD fvf, DWORD count, void* caller, void* slot, int kind, int route); }   // [effects] lit_survey
namespace burst_pool { static void Lights(IDirect3DDevice7* device); }
namespace interior_look { static void BeginFrame(); static void Lights(IDirect3DDevice7* device); static float FlameRange(const float p[3], float base);
    static void NoteText(DWORD fvf, const void* vertices, DWORD count, const WORD* indices, DWORD indexCount); }
void interior::BeginFrame(LONG frame) {
    DWORD game = 0, now = 0;
    if (SafeCopy(&game, reinterpret_cast<const void*>(0x00d0195c), 4) && game) SafeCopy(&now, reinterpret_cast<const void*>(static_cast<uintptr_t>(game) + 0x205a28), 4);
    bool off = false;
    const LONG camera = bw_capture::CameraFrameNow();
    for (int k = 0; k < offCount; ++k) off = off || (camera >= offFrom[k] && camera <= offTo[k]);
    const bool in = plain && now != 0 && !off;
    int useAlt = 0;
    for (int k = 0; k < altCount; ++k) if (camera >= altFrom[k] && camera <= altTo[k]) useAlt = 1;
    for (int k = 0; k < alt2Count; ++k) if (camera >= alt2From[k] && camera <= alt2To[k]) useAlt = 2;
    for (int k = 0; k < alt3Count; ++k) if (camera >= alt3From[k] && camera <= alt3To[k]) useAlt = 3;
    const Look* const want = useAlt == 3 ? &alt3 : useAlt == 2 ? &alt2 : useAlt == 1 ? &alt : &base;
    if (look != want && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"interior-look\",\"frame\":%ld,\"camera\":%ld,\"alt\":%d}\n", frame, camera, useAlt);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    look = want;
    if ((now != mode || in != inside) && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"interior\",\"frame\":%ld,\"mode\":%lu,\"was\":%lu,\"plain\":%d}\n", frame, now, mode, in ? 1 : 0);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    mode = now; inside = in;
    if (in) InterlockedIncrement(&frames);
}
namespace weather_tools { static void BeginFrame(LONG frame); }   // Weather.inc
namespace storm_shade { static void Lights(IDirect3DDevice7* device); }   // Weather.inc ([weather] storm_shade)
namespace cloud_shadow { static void Lights(IDirect3DDevice7* device); }   // Weather.inc ([weather] cloud_shadow)
// Pipeline shots (5 Dec 2026, capture\CaptureHook.cpp pipe): the capture hook tags the frame of a shot on the game's
// device: texture factor 0x5B000000|seq, then the old value back at once (no draw in between). The renderer
// (rtx.bwPipelineShots) arms the shot when the tag reaches it in the command stream and copies the next presented frame.
static IDirect3DDevice7* ShotDevice=nullptr;   // the device of the latest BeginScene (game thread)
extern "C" int BWShotTagNow(unsigned long tag) {
    IDirect3DDevice7* d=ShotDevice;
    DWORD previous=0;
    if(!d || FAILED(d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,&previous))) return 0;
    if(FAILED(d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,tag))) return 0;
    d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,previous);
    return 1;
}
namespace table_island { static void Tick(); }
// Prevent a lost resume after minimize. The window manager still controls
// visibility and activation. Never synthesize input or hide a focus change.
namespace presentation {
static HWND current = nullptr;
static LONG minimized = 0;
static bool lockCursor = false;
static bool inSizeMove = false;
static bool clipActive = false;
static void ReleaseClip() {
    if (clipActive) {
        ClipCursor(nullptr);
        clipActive = false;
    }
}
// 18 Dec 2026: a missing [ui] lock_cursor key now means off (the game's own behaviour). The remaster's
// render-bridge.ini sets lock_cursor=1 and the launcher always passes BW_LOCK_CURSOR, so players keep the lock.
static void Configure(const wchar_t* configuration) {
    const int fromIni = (int)GetPrivateProfileIntW(L"ui", L"lock_cursor", -1, configuration);
    lockCursor = fromIni > 0;
    const char* source = fromIni < 0 ? "default" : "ini";
    wchar_t envBuf[16] = {};
    const DWORD envLen = GetEnvironmentVariableW(L"BW_LOCK_CURSOR", envBuf, _countof(envBuf));
    if (envLen == 1 && envBuf[0] == L'0') { lockCursor = false; source = "env"; }
    else if (envLen == 1 && envBuf[0] == L'1') { lockCursor = true; source = "env"; }
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"cursor-lock\",\"on\":%d,\"source\":\"%s\",\"ini\":%d}\n", lockCursor ? 1 : 0, source, fromIni);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
    static bool atexitReg = false;
    if (!atexitReg) {
        std::atexit(ReleaseClip);
        atexitReg = true;
    }
}
static void ApplyClip(HWND window) {
    if (!lockCursor || !window || inSizeMove || !IsWindow(window) || IsIconic(window) ||
        GetForegroundWindow() != window) {
        ReleaseClip();
        return;
    }
    RECT rc{};
    if (!GetClientRect(window, &rc) || rc.right <= rc.left || rc.bottom <= rc.top) {
        ReleaseClip();
        return;
    }
    POINT tl{ rc.left, rc.top };
    POINT br{ rc.right, rc.bottom };
    if (!ClientToScreen(window, &tl) || !ClientToScreen(window, &br) ||
        br.x <= tl.x || br.y <= tl.y) {
        ReleaseClip();
        return;
    }
    RECT clip{ tl.x, tl.y, br.x, br.y };
    RECT cur{};
    if (clipActive && GetClipCursor(&cur) &&
        cur.left == clip.left && cur.top == clip.top &&
        cur.right == clip.right && cur.bottom == clip.bottom) {
        return;
    }
    if (ClipCursor(&clip)) clipActive = true;
}
static LRESULT CALLBACK WindowMessage(HWND window, UINT msg, WPARAM wp, LPARAM lp,
                                      UINT_PTR id, DWORD_PTR) {
    if (msg == WM_DESTROY) {
        ReleaseClip();
    }
    if (msg == WM_NCDESTROY) {
        ReleaseClip();
        RemoveWindowSubclass(window, WindowMessage, id);
        if (current == window) current = nullptr;
    }
    if (msg == WM_SIZE && wp == SIZE_MINIMIZED) {
        ReleaseClip();
        InterlockedIncrement(&minimized);
        return 0;
    }
    if (msg == WM_ENTERSIZEMOVE) {
        inSizeMove = true;
        ReleaseClip();
    }
    if (msg == WM_EXITSIZEMOVE) {
        inSizeMove = false;
    }
    if ((msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) ||
        (msg == WM_ACTIVATEAPP && !wp) ||
        msg == WM_KILLFOCUS) {
        ReleaseClip();
    }
    if (msg == WM_ACTIVATE && HIWORD(wp)) wp = MAKEWPARAM(LOWORD(wp), 0);
    const LRESULT res = DefSubclassProc(window, msg, wp, lp);
    if ((msg == WM_ACTIVATE && LOWORD(wp) != WA_INACTIVE) ||
        (msg == WM_ACTIVATEAPP && wp) ||
        msg == WM_SETFOCUS ||
        msg == WM_EXITSIZEMOVE ||
        msg == WM_WINDOWPOSCHANGED ||
        (msg == WM_SIZE && wp != SIZE_MINIMIZED)) {
        ApplyClip(window);
    }
    return res;
}
static BOOL CALLBACK FindGame(HWND window, LPARAM) {
    char name[64] = {};
    DWORD owner = 0;
    if (GetWindowThreadProcessId(window, &owner) != GetCurrentThreadId() ||
        owner != GetCurrentProcessId() || !GetClassNameA(window, name, sizeof(name)) ||
        lstrcmpA(name, "LIONHEAD") != 0) return TRUE;
    if (!SetWindowSubclass(window, WindowMessage, 1, 0)) return TRUE;
    current = window;
    return FALSE;
}
static void Report(const char* event, LONG frame, LONG count) {
    if (!LogFile) return;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"%s\",\"frame\":%ld,\"minimizes\":%ld}\n", event, frame, count);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
static void Observe(LONG frame) {
    if (!current && (frame <= 8 || (frame % 60) == 0)) {
        EnumThreadWindows(GetCurrentThreadId(), FindGame, 0);
        if (current) {
            Report("window-resume-ready", frame, 0);
            ApplyClip(current);
        }
    }
    if (current && lockCursor && (frame <= 16 || (frame % 15) == 0)) {
        ApplyClip(current);
    }
    static LONG reported = 0;
    if (minimized != reported && reported < 16) {
        reported = minimized;
        Report("window-resume", frame, reported);
    }
}
}
#include "MemoryReserve.inc"   // [memory] reserve_mb: address space kept back for a refused operator new
static HRESULT STDMETHODCALLTYPE TraceBegin(IDirect3DDevice7* device) {
    ShotDevice=device;
    device_state_cache::EnsureDevice(device);
    device_state_cache::Invalidate();
    perf_sections::PatchPresent(device);
    perf_sections::gameThread=GetCurrentThreadId();
    perf_sections::Section perfBegin(perf_sections::Begin);
    LONG frame=InterlockedIncrement(&Frames);
    memory_reserve::Tick(frame);
    presentation::Observe(frame);
    table_island::Tick();
    bw_capture::SceneTick();
    {   // [compare] (Compare.inc): the 2001 look this frame: the game's calls pass straight through
        static bool colourSet=false;
        const int changed=bw_compare::Frame(frame);
        if(bw_compare::Original()) { if(!BWTourGameColour) { InterlockedExchange(&BWTourGameColour,1); colourSet=true; } }
        else if(colourSet) { InterlockedExchange(&BWTourGameColour,0); colourSet=false; }
        if(changed==1) {
            // The bridge's own lights (sun / moon, fires, rings, storms, ...: slot 1..7 own_light, 8 and up the rest) are
            // switched off; their modules set and enable them again every frame they run.
            if(sky_time::ownLight>0) reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device,DWORD(sky_time::ownLight),FALSE);
            for(DWORD slot=8;slot<640;++slot) {
                BOOL on=FALSE;
                if(SUCCEEDED(device->GetLightEnable(slot,&on)) && on) reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device,slot,FALSE);
            }
        }
        if(bw_compare::Original()) {
            interior::BeginFrame(frame);
            if(!ui_defer::held.empty()) ui_defer::Drop(device);
            lod::Apply();
            sky_time::BeginFrame(frame);   // page snow painted by the game again ('colour game' frames)
            rain_lines::Discard();
            weather_tools::BeginFrame(frame);   // surface field off, climate writes paused ('colour game' frames)
            RepairNearZeroProjection(device);
            if (InlandBlock64Scene.device) CloseInlandBlock64Scene();
            UpdateDumpNow(frame);   // [dump] camera_frames in original frames too (diagnostic)
            return reinterpret_cast<BeginFn>(OriginalTable[5])(device);
        }
    }
    interior::BeginFrame(frame);
    interior_look::BeginFrame();
    foreground::active=false;
    foreground::Frame();
    foreground::BeginFit();
    ui_order::seen=false;
    ui_remaster::BeginFrame();
    if(!ui_defer::held.empty()) ui_defer::Drop(device);
    lod::Apply();
    UpdateDumpNow(frame);
    perf::Tick(frame);
    frame_trace::Tick(frame, bw_capture::CameraFrameNow());
    sky_time::BeginFrame(frame);
    sky_time::LogState(frame);
    rain_lines::Discard();   // [weather] rain_lines: a batch is never carried into the next frame
    weather_tools::BeginFrame(frame);   // [weather] storm_at, rain_over, log_every (Weather.inc)
    RepairNearZeroProjection(device);
    if(frame%600==0) { objects_whole::LogCounters(frame); forest_trees::LogCounters(frame); strand_fix::LogCounters(frame); }
    colour_probe::Log(device,frame);
    if(frame%1800==0) { AcquireSRWLockExclusive(&LogLock); bw_safe_read::Describe(LogFile,frame,bw_capture::CameraFrameNow()); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock); }
    if(frame%600==0) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile,"{\"event\":\"counters\",\"reflection_skipped\":%ld,\"sea_surface\":%ld,",reflection_pass::skipped,sea_surface::draws);
        fprintf(LogFile,"\"terrain_marked\":%ld,\"terrain_normals\":%ld,\"frames\":%ld,\"indexed\":%ld,\"primitive\":%ld,\"strided\":%ld,\"vertex_buffer\":%ld,\"adapted\":%ld,\"adapted_ui\":%ld,\"formats\":{",TerrainMarkedDraws,TerrainNormalDraws,frame,IndexedCalls,PrimitiveCalls,StridedCalls,VertexBufferCalls,AdaptedCalls,AdaptedUiCalls);
        bool separator=false;
        for(int i=0;i<4096;i++) if(Formats[i]) { fprintf(LogFile,"%s\"0x%x\":%ld",separator?",":"",i,Formats[i]); separator=true; }
        fprintf(LogFile,"},\"adapted_formats\":{"); separator=false;
        for(int i=0;i<4096;i++) if(AdaptedFormats[i]) { fprintf(LogFile,"%s\"0x%x\":%ld",separator?",":"",i,AdaptedFormats[i]); separator=true; }
        fprintf(LogFile,"}");
        WriteRefusalTallies(LogFile);
        fprintf(LogFile,",\"influence_ring\":%ld,\"lit_additive\":%ld}\n",influence_ring::draws,lit_additive::draws);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    if (InlandBlock64Scene.device) CloseInlandBlock64Scene();
    const HRESULT labelBeginResult=reinterpret_cast<BeginFn>(OriginalTable[5])(device);
    if(sky_time::ownLight>0 && sky_time::driveSun && SUCCEEDED(labelBeginResult)) {
        // [sky] own_light: the sun or moon as the bridge's own directional light, every frame
        // (LightEnable first, a no-op once enabled; SetLight on an enabled light marks Remix's lights dirty).
        float toward[3], colour[3];
        sky_time::Sun(toward,colour);
        D3DLIGHT7 own={};
        own.dltType=D3DLIGHT_DIRECTIONAL;
        own.dcvDiffuse={colour[0],colour[1],colour[2],1.f};
        own.dvDirection={-toward[0],-toward[1],-toward[2]};
        own.dvRange=D3DLIGHT_RANGE_MAX;
        if(interior::Inside()) {   // [interior] plain: no sun indoors (Remix drops a negative colour)
            own.dcvDiffuse={-1.e-4f,-1.e-4f,-1.e-4f,1.f};
        }
        if(sky_time::stateLight) {
            float state[4];
            sky_time::SkyState(state);
            if(interior::Inside()) state[3]=0.f;   // day: no dusk/night grade indoors
            own.dcvAmbient={state[0],state[1],state[2],state[3]};
            own.dcvSpecular={0.f,0.f,0.f,.3125f};   // the renderer's mark for the sky-state light
            if(interior::stateMark && interior::Inside()) {
                // [interior] sky_fill / exposure_ev / tonemap_shadows: the renderer's indoor overrides ride on this light.
                const interior::Look& l=*interior::look;
                own.dcvSpecular.r=l.skyFill>=0.f ? 2.f+l.skyFill : 1.f;
                if(std::isfinite(l.exposureEv)) own.dcvSpecular.g=(std::min)(1.f,(std::max)(1.e-4f,(l.exposureEv+16.f)/32.f));
                if(std::isfinite(l.tonemapShadows)) own.dcvSpecular.b=(std::min)(1.f,(std::max)(1.e-4f,(l.tonemapShadows+4.f)/8.f));
            }
        }
        reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device,DWORD(sky_time::ownLight),TRUE);
        if(SUCCEEDED(reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device,DWORD(sky_time::ownLight),&own))) InterlockedIncrement(&sky_time::ownLightSets);
    }
    if (SUCCEEDED(labelBeginResult)) { fire_lights::Light(device); interior_look::Lights(device); soft_mist::Lights(device); burst_pool::Lights(device); ring_light::Lights(device); storm_shade::Lights(device); cloud_shadow::Lights(device); weather_flash::Light(device); }
    if (labelBeginResult == S_OK && EnableInlandBlock64Fallback &&
        !InterlockedCompareExchange(&InlandBlock64StateFailed, 0, 0))
        InlandBlock64Scene = {device, frame, nullptr, false, false, false, false, {}, {}};
#ifdef BW_LABEL_TRACE
    label_trace_v1::Begin(device,frame,labelBeginResult);
#endif
    return labelBeginResult;
}
static HRESULT IndexedAtCaller(IDirect3DDevice7* device,D3DPRIMITIVETYPE type,DWORD fvf,void* vertices,DWORD count,WORD* indices,DWORD indexCount,DWORD flags,void* caller, const InlandTerrainDraw* inland=nullptr, IDirect3DTexture9* inlandDonor=nullptr, native_terrain_primary_v1::Context* primary=nullptr);
// [effects] blend_display (27 Nov 2026, engine "effects answers"): faint blended-over sprites composited as the game's raster
// did, in display space. The water miracle's cloud (soft puffs, SRCALPHA/INVSRCALPHA, no depth writes, a pale texture with
// mean alpha ~0.1-0.16 over its tile, vertex colour blue-grey by day, dark navy at night) went through Remix's stochastic alpha
// blend lit by the scene: invisible at midnight, where 2001 shows a soft dark-blue cloud. Draws that are blended over, write no
// depth, and whose texture over the draw's uv box has mean alpha <= blend_mean, max alpha > 0.02 and an alpha-weighted
// brightness >= blend_pale are drawn twice, both additive so the renderer takes them on its display-space route: the game's
// own draw (colour x alpha) with texture factor 0xFFFEFDF3, then a coverage pass (white x the same alpha: vertex colour only)
// with 0xFFFEFDF2. The renderer (rtx.bwBlendDisplay) darkens the picture by the coverage and adds the colour. Takes precedence
// over streak_additive (the rain cone qualifies for both). Not in 2001 raster frames. 0 = off (old).
// Only world sprites (depth-tested, ZFUNC not ALWAYS: the interface is left alone); the coverage pass sits a hair nearer the
// camera (an identical second draw is taken for the same Remix instance). blend_min_sky=S: only while the game's sky blend
// (0 day, 1 dusk, 2 night) is at least S (by day the path-traced puff already read like 2001; the one-shot bubbles'
// white glints and the day cloud burnt white through this route).
//   blend_log=1: each texture/box that qualifies or nearly does is logged once; blend_alt=A-B,... camera frames where it is off.
namespace blend_display {
// [effects] glow_over (glow_over namespace below): a forced draw with its own pass count, coverage and colour scale.
struct ForceParams { int passes = 1; float cover = 1.f, colour = 1.f; bool over = true, overAlways = false; int overPasses = -1; };   // overPasses: [effects] glow_over_mix (-1 = every pass)   // overAlways: [effects] shell_over
static bool enabled = false, log = false;
static float meanMax = 0.2f, paleMin = 0.7f, minSky = 0.f;
static volatile LONG draws = 0;
static LONG altFrom[16] = {}, altTo[16] = {}; static int altCount = 0;
static bool AltNow() {
    if (!altCount) return false;
    const LONG f = bw_capture::CameraFrameNow();
    for (int k = 0; k < altCount; ++k) if (f >= altFrom[k] && f <= altTo[k]) return true;
    return false;
}
static thread_local std::vector<unsigned char> coverage, colourCopy;
static thread_local std::vector<DWORD> savedDiffuse;
struct Scope {
    IDirect3DDevice7* device = nullptr; DWORD dest = 0, factor = 0;
    D3DPRIMITIVETYPE type = D3DPT_TRIANGLELIST; DWORD fvf = 0, count = 0, indexCount = 0, flags = 0; WORD* indices = nullptr; void* caller = nullptr;
    DWORD srcWas = 0; bool srcSet = false; int extraPasses = 1;
    DWORD stageWas[6] = {}; bool stageSet = false; unsigned char* gameVertices = nullptr; DWORD gameStride = 0;
    static inline int forcePasses = 1;   // [weather] storm_cloud_passes (Weather.inc)
    // [weather] over_mark=1 (Weather.inc): forced draws (storm clouds) mark their coverage pass 0xFFFEFDF1, so the renderer's
    // rtx.bwBlendDisplayOverMarked composites only them by their mean colour. Needs that renderer (an older one would add the
    // marked pass as light). 0 = 0xFFFEFDF2 (old).
    static inline bool overMark = false;
    bool forced = false, overOk = true, noCover = false, overAlways = false; int overPasses = -1;
    // pass: the coverage pass's index; [effects] glow_over_mix marks only the first overPasses of them 0xFFFEFDF1 (the renderer's
    // mean-colour share is the marked coverage over all coverage, so overPasses / passes of the colour is the mean, the rest the sum).
    DWORD CoverMark(int pass = 0) const {
        const bool over = forced && overOk && (overMark || overAlways) && (overPasses < 0 || pass < overPasses);
        return over ? 0xFFFEFDF1u : 0xFFFEFDF2u;
    }
    Scope(IDirect3DDevice7* d, D3DPRIMITIVETYPE t, DWORD f, void* vertices, DWORD n, WORD* idx, DWORD ni, DWORD fl, void* c, bool force = false, const ForceParams* fp = nullptr) {
        if (force) { if (!BWTourGameColour) Force(d, t, f, vertices, n, idx, ni, fl, c, fp); return; }   // [weather] storm_cloud_world: no texture or sky tests
        if ((!enabled && !log) || !d || !vertices || !n || !(f & D3DFVF_DIFFUSE) || influence_ring::converting || BWTourGameColour) return;
        // The sky blend read once per frame (a process-memory read per draw cost the game thread ~0.7 ms in the day tour).
        static LONG skyFrame = -1; static float sky = 0.f;
        if (Frames != skyFrame) { skyFrame = Frames; sky = minSky > 0.f ? sky_time::Blend() : 2.f; }
        const bool skyOk = sky >= minSky;
        if (!log && !skyOk) return;   // by day nothing to do (no per-draw texture statistics)
        DWORD blend = 0, src = 0, dst = 0, zw = 1, ze = 0, zf = D3DCMP_ALWAYS;
        if (FAILED(d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) || !blend ||
            FAILED(d->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src)) || src != D3DBLEND_SRCALPHA ||
            FAILED(d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst)) || dst != D3DBLEND_INVSRCALPHA ||
            FAILED(d->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zw)) || zw) return;
        // World sprites only: the interface (text, hints, the 2D overlay) is drawn with ZFUNC ALWAYS or no depth test.
        if (FAILED(d->GetRenderState(D3DRENDERSTATE_ZENABLE, &ze)) || !ze ||
            FAILED(d->GetRenderState(D3DRENDERSTATE_ZFUNC, &zf)) || zf == D3DCMP_ALWAYS) return;
        const DWORD stride = TlStride(f);
        if (!stride) return;
        int box[4];
        if (!streak_additive::UvBox(f, vertices, n, idx, ni, box)) return;
        IDirectDrawSurface7* texture = nullptr;
        if (FAILED(d->GetTexture(0, &texture)) || !texture) return;
        const streak_additive::Stats s = streak_additive::TextureStats(texture, box[0], box[1], box[2], box[3]);
        // blend_min_sky: only while the game's sky blend (0 day, 1 dusk, 2 night) is at least this (0 = always).
        const bool take = enabled && !AltNow() && skyOk && s.mean >= 0.f && s.mean <= meanMax && s.max > 0.02f && s.pale >= paleMin;
        if (log && LogFile && s.mean >= 0.f && s.mean <= 2.f * meanMax && s.pale >= .5f * paleMin) {
            static std::unordered_map<unsigned long long, int> seen;
            static SRWLOCK seenLock = SRWLOCK_INIT;
            AcquireSRWLockExclusive(&seenLock);
            const bool first = seen.size() < 512 && seen.emplace((unsigned long long)(uintptr_t)texture << 16 ^ (unsigned long long)((box[0] << 8) | box[1]) ^ (unsigned long long)take << 63, 1).second;
            ReleaseSRWLockExclusive(&seenLock);
            if (first) {
                DWORD c0 = 0; SafeCopy(&c0, static_cast<const unsigned char*>(vertices) + 16, 4);
                AcquireSRWLockExclusive(&LogLock);
                fprintf(LogFile, "{\"event\":\"blend-display\",\"frame\":%ld,\"camera\":%ld,\"texture\":\"%p\",\"uv_box\":[%d,%d,%d,%d],\"mean_alpha\":%.4f,\"max_alpha\":%.3f,\"pale\":%.3f,\"count\":%lu,\"diffuse0\":\"%08lx\",\"taken\":%d}\n",
                    Frames, bw_capture::CameraFrameNow(), static_cast<void*>(texture), box[0], box[1], box[2], box[3], s.mean, s.max, s.pale, n, c0, take ? 1 : 0);
                fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
            }
        }
        texture->Release();
        if (!take) return;
        coverage.resize(size_t(n) * stride);
        if (!SafeCopy(coverage.data(), vertices, coverage.size())) { coverage.clear(); return; }
        for (DWORD i = 0; i < n; ++i) {
            DWORD col = 0; memcpy(&col, coverage.data() + size_t(i) * stride + 16, 4);
            col |= 0x00ffffffu; memcpy(coverage.data() + size_t(i) * stride + 16, &col, 4);
            // A hair nearer the camera (as burst_specular's pass): Remix takes an identical second draw for the same instance.
            float xyzw[4]; memcpy(xyzw, coverage.data() + size_t(i) * stride, 16);
            const bool paired = std::abs(xyzw[2] + xyzw[3] - 1.f) < .002f;   // z = 1 - rhw (the game's CPU projection)
            xyzw[3] *= 1.003f;
            if (paired) xyzw[2] = 1.f - xyzw[3];
            memcpy(coverage.data() + size_t(i) * stride, xyzw, 16);
        }
        if (FAILED(d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &factor))) return;
        if (FAILED(d->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE))) return;
        d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEFDF3u);
        device = d; dest = dst; type = t; fvf = f; count = n; indices = idx; indexCount = ni; flags = fl; caller = c;
        InterlockedIncrement(&draws);
    }
    void Force(IDirect3DDevice7* d, D3DPRIMITIVETYPE t, DWORD f, void* vertices, DWORD n, WORD* idx, DWORD ni, DWORD fl, void* c, const ForceParams* fp = nullptr) {
        const DWORD stride = TlStride(f);
        if (!d || !vertices || !n || !stride || !(f & D3DFVF_DIFFUSE)) return;
        forced = true;
        DWORD dst = 0;
        coverage.resize(size_t(n) * stride);
        if (!SafeCopy(coverage.data(), vertices, coverage.size())) { coverage.clear(); return; }
        for (DWORD i = 0; i < n; ++i) {
            DWORD col = 0; memcpy(&col, coverage.data() + size_t(i) * stride + 16, 4);
            col |= 0x00ffffffu; memcpy(coverage.data() + size_t(i) * stride + 16, &col, 4);
            float xyzw[4]; memcpy(xyzw, coverage.data() + size_t(i) * stride, 16);
            const bool paired = std::abs(xyzw[2] + xyzw[3] - 1.f) < .002f;
            xyzw[3] *= 1.003f;
            if (paired) xyzw[2] = 1.f - xyzw[3];
            memcpy(coverage.data() + size_t(i) * stride, xyzw, 16);
        }
        if (FAILED(d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &factor)) || FAILED(d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst)) ||
            FAILED(d->GetRenderState(D3DRENDERSTATE_SRCBLEND, &srcWas))) return;
        // The marks travel in the texture factor, so a stage that reads the factor (the game's mist draws may) would read the
        // mark (near white, alpha 1) instead: the factor's part moves into the vertex colours for these draws (restored after).
        {
            const D3DTEXTURESTAGESTATETYPE sk[6] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2};
            for (int k = 0; k < 6; ++k) d->GetTextureStageState(0, sk[k], &stageWas[k]);
            auto isF = [](DWORD a) { return (a & D3DTA_SELECTMASK) == D3DTA_TFACTOR; };
            auto isD = [](DWORD a) { return (a & D3DTA_SELECTMASK) == D3DTA_DIFFUSE; };
            const bool colF = stageWas[0] != D3DTOP_DISABLE && (isF(stageWas[1]) || isF(stageWas[2]));
            const bool alpF = stageWas[3] != D3DTOP_DISABLE && (isF(stageWas[4]) || isF(stageWas[5]));
            static LONG told = 0;
            if (LogFile && told < 4) {
                ++told; DWORD c0 = 0; SafeCopy(&c0, static_cast<const unsigned char*>(vertices) + 16, 4);
                AcquireSRWLockExclusive(&LogLock);
                fprintf(LogFile, "{\"event\":\"blend-display-force\",\"stage\":[%lu,%lu,%lu,%lu,%lu,%lu],\"factor\":\"%08lx\",\"diffuse0\":\"%08lx\",\"src\":%lu,\"dst\":%lu}\n",
                    stageWas[0], stageWas[1], stageWas[2], stageWas[3], stageWas[4], stageWas[5], factor, c0, srcWas, dst);
                fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
            }
            if (colF || alpF) {
                const bool colBoth = colF && (isD(stageWas[1]) || isD(stageWas[2])), alpBoth = alpF && (isD(stageWas[4]) || isD(stageWas[5]));
                auto fold = [&](DWORD c) {
                    DWORD out = c;
                    if (colF) {
                        out &= 0xff000000u;
                        for (int s = 0; s < 24; s += 8) {
                            const DWORD f = (factor >> s) & 255, v = (c >> s) & 255;
                            out |= (colBoth ? (v * f + 127) / 255 : f) << s;
                        }
                    }
                    if (alpF) { const DWORD f = factor >> 24, v = c >> 24; out = (out & 0x00ffffffu) | ((alpBoth ? (v * f + 127) / 255 : f) << 24); }
                    return out;
                };
                gameVertices = static_cast<unsigned char*>(vertices); gameStride = stride; savedDiffuse.resize(n);
                for (DWORD i = 0; i < n; ++i) {
                    DWORD was = 0; memcpy(&was, gameVertices + size_t(i) * stride + 16, 4); savedDiffuse[i] = was;
                    const DWORD folded = fold(was); memcpy(gameVertices + size_t(i) * stride + 16, &folded, 4);
                    const DWORD cover = folded | 0x00ffffffu; memcpy(coverage.data() + size_t(i) * stride + 16, &cover, 4);
                }
                auto swap = [&](D3DTEXTURESTAGESTATETYPE op, D3DTEXTURESTAGESTATETYPE a1, D3DTEXTURESTAGESTATETYPE a2, DWORD o, DWORD x1, DWORD x2, bool both) {
                    if (both) { d->SetTextureStageState(0, op, isF(x1) ? D3DTOP_SELECTARG2 : D3DTOP_SELECTARG1); return; }   // diffuse x factor is now in the diffuse
                    (void)o;
                    if (isF(x1)) d->SetTextureStageState(0, a1, (x1 & ~D3DTA_SELECTMASK) | D3DTA_DIFFUSE);
                    if (isF(x2)) d->SetTextureStageState(0, a2, (x2 & ~D3DTA_SELECTMASK) | D3DTA_DIFFUSE);
                };
                if (colF) swap(D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, stageWas[0], stageWas[1], stageWas[2], colBoth);
                if (alpF) swap(D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2, stageWas[3], stageWas[4], stageWas[5], alpBoth);
                stageSet = true;
            }
        }
        if (fp) {   // [effects] glow_over: the coverage pass's alpha x cover, the colour pass's colour x colour (game colours restored after)
            overOk = fp->over; overAlways = fp->overAlways; overPasses = fp->overPasses; noCover = fp->cover <= 0.f;
            const float cv = (std::min)(1.f, (std::max)(0.f, fp->cover)), cl = (std::min)(1.f, (std::max)(0.f, fp->colour));
            for (DWORD i = 0; i < n; ++i) {
                DWORD cov = 0; memcpy(&cov, coverage.data() + size_t(i) * stride + 16, 4);
                cov = (cov & 0x00ffffffu) | (DWORD(float(cov >> 24) * cv + .5f) << 24); memcpy(coverage.data() + size_t(i) * stride + 16, &cov, 4);
            }
            if (cl < 1.f) {
                unsigned char* gv = static_cast<unsigned char*>(vertices);
                if (!gameVertices) {
                    gameVertices = gv; gameStride = stride; savedDiffuse.resize(n);
                    for (DWORD i = 0; i < n; ++i) memcpy(&savedDiffuse[i], gv + size_t(i) * stride + 16, 4);
                }
                for (DWORD i = 0; i < n; ++i) {
                    DWORD col = 0; memcpy(&col, gv + size_t(i) * stride + 16, 4);
                    DWORD out = col & 0xff000000u;
                    for (int sh = 0; sh < 24; sh += 8) out |= DWORD(float((col >> sh) & 255u) * cl + .5f) << sh;
                    memcpy(gv + size_t(i) * stride + 16, &out, 4);
                }
            }
        }
        d->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA); srcSet = true;
        d->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE);
        d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEFDF3u);
        extraPasses = fp ? (std::max)(1, (std::min)(8, fp->passes)) : forcePasses;
        if (extraPasses > 1) { colourCopy.resize(size_t(n) * stride); if (!SafeCopy(colourCopy.data(), vertices, colourCopy.size())) extraPasses = 1; }
        device = d; dest = dst; type = t; fvf = f; count = n; indices = idx; indexCount = ni; flags = fl; caller = c;
        InterlockedIncrement(&draws);
    }
    ~Scope() {
        if (!device) return;
        IDirect3DDevice7* d = device;
        DWORD op = 0, arg2 = 0;
        d->GetTextureStageState(0, D3DTSS_COLOROP, &op); d->GetTextureStageState(0, D3DTSS_COLORARG2, &arg2);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2); d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, CoverMark());
        objects_whole::route = 0;
        if (!noCover) IndexedAtCaller(d, type, fvf, coverage.data(), count, indices, indexCount, flags, caller);
        // [weather] storm_cloud_passes=N (forced draws only): the colour and coverage passes N times in all, each copy a
        // hair nearer the camera, so rtx.bwBlendDisplay's single-pass strength (0.6) can be brought back to the game's blend.
        const DWORD stride = TlStride(fvf);
        for (int k = 1; k < extraPasses && stride; ++k) {
            for (int c = 0; c < 2; ++c) {
                if (c && noCover) continue;   // [effects] glow_over_darken=0: colour passes only
                std::vector<unsigned char>& v = c ? coverage : colourCopy;
                if (v.size() < size_t(count) * stride) break;
                for (DWORD i = 0; i < count; ++i) {
                    float xyzw[4]; memcpy(xyzw, v.data() + size_t(i) * stride, 16);
                    const bool paired = std::abs(xyzw[2] + xyzw[3] - 1.f) < .002f;
                    xyzw[3] *= 1.006f; if (paired) xyzw[2] = 1.f - xyzw[3];
                    memcpy(v.data() + size_t(i) * stride, xyzw, 16);
                }
                if (c) { d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2); d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE); }
                else { d->SetTextureStageState(0, D3DTSS_COLOROP, op); d->SetTextureStageState(0, D3DTSS_COLORARG2, arg2); }
                d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, c ? CoverMark(k) : 0xFFFEFDF3u);
                objects_whole::route = 0;
                IndexedAtCaller(d, type, fvf, v.data(), count, indices, indexCount, flags, caller);
            }
        }
        d->SetTextureStageState(0, D3DTSS_COLOROP, op); d->SetTextureStageState(0, D3DTSS_COLORARG2, arg2);
        d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, factor);
        d->SetRenderState(D3DRENDERSTATE_DESTBLEND, dest);
        if (srcSet) d->SetRenderState(D3DRENDERSTATE_SRCBLEND, srcWas);
        if (stageSet) {
            const D3DTEXTURESTAGESTATETYPE sk[6] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2};
            for (int k = 0; k < 6; ++k) d->SetTextureStageState(0, sk[k], stageWas[k]);
        }
        if (gameVertices) for (size_t i = 0; i < savedDiffuse.size(); ++i) memcpy(gameVertices + i * gameStride + 16, &savedDiffuse[i], 4);
    }
};
} // namespace blend_display
// [effects] glow_over_parents=A,B,... (19 Dec 2026, chest-glow agent; hex return addresses of the game's renderers, at +0x30 from
// the DIP return slot as [objects] extra_parents; default empty = off, old): additive glow meshes those renderers draw (SRCALPHA /
// ONE, vertex colours, depth-tested, no depth writes) leave the renderer's display-space add (rtx.bwAdditiveDisplay). That add
// is the game's own colour x alpha, as in 2001, but our sunlit ground under it is about twice as bright in red and green as the
// 2001 frame buffer (Land 1 meadow 148,159,72 against 92,109,69 and 72,87,69 under the fan), so a broad coloured glow that
// shifted 2001's ground to its hue barely tints ours: the opened reward chest's blue fan (drawn by 0x85D755) read as a pale
// grey-blue sheet by day. By day these draws take blend_display's forced composite instead (rtx.bwBlendDisplay, display space):
// the picture under the glow x exp(-glow_over_darken x alpha) plus the glow's colour x alpha x glow_over_gain, so the glow keeps
// 2001's contrast against its surroundings where it is strong and leaves the ground alone where it fades (alpha 0: no change,
// no edge). Sent as the game's draw (colour pass, mark 0xFFFEFDF3) and a coverage pass (white x alpha, 0xFFFEFDF2), each
// repeated so that passes x glow_over_strength reaches the larger of gain and darken (glow_over_strength must equal
// rtx.bwBlendDisplay). The darkening fades out and the gain goes back to 1 between dusk and night (sky blend 1 -> 2); at full night
// the draw keeps the old path (night already matched 2001). Not in the 2001 raster frames ('colour game', compare).
// glow_over_darken=0 sends no coverage passes. Chosen (launches cg3-cg5): darken 1.2, gain 1.2 (two colour and two coverage passes):
// fan region 107,129,129 against the ring 145,155,74 (2001: 78,97,121 against 92,109,69), +0.6 ms mid distance, +2.1 ms close
// (gain 2 with darken 1: brighter, cyan-white strong parts, +6.9 ms close).
// glow_over_alt=A-B:D/G,... (diagnostic): camera frames A..B use darken D and gain G (D < 0: the old path in those frames), for
// every listed parent.
// Per-parent values (19 Dec 2026, shield agent, runs sp1..): an entry of glow_over_parents may be ADDRESS:D:G[:S], darken D, gain
// G and strength S for that renderer only (S, if given, should still equal rtx.bwBlendDisplay); a bare address takes
// glow_over_darken / _gain / _strength as before (the chest's 85D755 entry is unchanged). The defence sphere (magic 19, renderer
// 0x859526: grey additive pack-64 pieces, invisible by day on the display add) needs a different balance from the chest's blue fan:
// the fan's darken 1.2 turned the sphere into a dark smudge. Run sp1 (close pose, five states in 10-frame blocks, 2001 in the same
// run): bubble lift over today's picture at full life, mean / rim / core: 2001 37 / 26 / 49; 0:1 6-12; 0:1.6 17-25;
// 0:2.5 33-44 / 29-34 / 37-55; 0.25:2.5 17-37 (a darker core). Chosen 859526:0:2.5 (no coverage pass, so it never darkens; 5 colour
// passes). Run fxg (the fx stage): the sphere is the only draw of 0x859526 taken; nearer the camera it runs hot (lift 58-64, 2 % of
// the frame saturated at its brightest). Day only, like every glow_over entry.
// glow_over_mean=A,B,... (19 Dec 2026, runs sm1..; default empty = old): these listed renderers take the storm cloud's mean-colour
// composite (coverage marked 0xFFFEFDF1, rtx.bwBlendDisplayOverMarked) instead of the summed colour: the picture x keep plus the
// layers' alpha-weighted mean colour x (1 - keep), keep = exp(-darken x summed alpha). The result never passes the layers' own colour
// (gain / darken x texture x vertex colour) however many overlap. The defence sphere is 15 copies of one 26-vertex shell piece,
// each about as wide as the bubble, randomly turned per cast, so 4-10 overlap at a pixel and the summed colour swung from a faint
// rim to a third of the bubble near white between casts (installed run di2 against sp1 / di3). Needs darken > 0. Runs sm1/sm2 (box
// 960x540 rows 60-330, cols 380-800, four casts): the installed sum 0:1.6 reached 6-11.5 % of the box above 240 at full and fade;
// mean 1.2:3.6 up to 7.4 %; mean 1.6:4 at most 0.9 % at every moment. But the mean composite pulls each channel toward the pieces'
// pinkish colour instead of adding, so over our yellow-green ground the lift turns violet (1.6:4 at full 12,-4,22; the sum 33,25,23;
// 2001 58,48,41) and is weaker.
// glow_over_mix=A:M,... (19 Dec 2026, runs sx1..; user: "somewhere between" the summed and the mean look; default empty = old):
// renderer A takes the mean-colour composite for a share M (0..1) of its colour and the summed colour for the rest, by marking
// round(M x passes) of its coverage passes 0xFFFEFDF1 and the others 0xFFFEFDF2 (the renderer's share = marked / all coverage):
// picture x keep + lerp(summed colour, mean colour x (1 - keep), share). Needs darken > 0 (no coverage, no mean). glow_over_mean
// is M = 1. glow_over_alt=A-B:D/G/M sets M too in those frames (M < 0 or left out: the parent's own).
// glow_over_log=1 (diagnostic): one line per camera frame, listed parent and texture taken ("glow-over-hits"), for finding what
// else a listed renderer draws. glow_over_alt takes up to 160 windows (8192 characters).
namespace glow_over {
static DWORD parents[8] = {}; static int parentCount = 0;
static float darken = 1.2f, gain = 1.2f, strength = 0.6f;
static float pDarken[8] = {-1.f,-1.f,-1.f,-1.f,-1.f,-1.f,-1.f,-1.f}, pGain[8] = {-1.f,-1.f,-1.f,-1.f,-1.f,-1.f,-1.f,-1.f},
             pStrength[8] = {-1.f,-1.f,-1.f,-1.f,-1.f,-1.f,-1.f,-1.f};
static LONG altFrom[160] = {}, altTo[160] = {}; static float altDarken[160] = {}, altGain[160] = {}; static int altCount = 0;
static volatile LONG draws = 0;
static bool hitLog = false;
static DWORD meanParents[8] = {}; static int meanCount = 0;
static DWORD mixParents[8] = {}; static float mixValue[8] = {}; static int mixCount = 0;   // [effects] glow_over_mix
static float altMix[160] = {};
struct Hit { DWORD parent; uintptr_t surface; std::uint64_t key; DWORD draws, vertices; };
static Hit hits[32]; static int hitCount = 0; static LONG hitCamera = -1; static LONG hitLines = 0;
static void FlushHits() {
    if (hitCount && LogFile && hitLines < 40000) {
        AcquireSRWLockExclusive(&LogLock);
        for (int k = 0; k < hitCount; ++k, ++hitLines)
            fprintf(LogFile, "{\"event\":\"glow-over-hits\",\"camera\":%ld,\"parent\":\"%08lx\",\"tex_key\":\"%016llX\",\"draws\":%lu,\"vertices\":%lu}\n",
                hitCamera, hits[k].parent, static_cast<unsigned long long>(hits[k].key), hits[k].draws, hits[k].vertices);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    hitCount = 0;
}
static void NoteHit(IDirect3DDevice7* d, DWORD parent, DWORD count) {
    const LONG cam = bw_capture::CameraFrameNow();
    if (cam != hitCamera) { FlushHits(); hitCamera = cam; }
    IDirectDrawSurface7* t = nullptr;
    uintptr_t surface = 0;
    if (SUCCEEDED(d->GetTexture(0, &t)) && t) { surface = reinterpret_cast<uintptr_t>(t); t->Release(); }
    for (int k = 0; k < hitCount; ++k) if (hits[k].parent == parent && hits[k].surface == surface) { ++hits[k].draws; hits[k].vertices += count; return; }
    if (hitCount >= 32) return;
    static std::unordered_map<uintptr_t, std::uint64_t> keyCache;
    std::uint64_t key = 0;
    if (surface) { auto it = keyCache.find(surface); if (it != keyCache.end()) key = it->second; else { key = DumpTextureKey(d); if (keyCache.size() < 4096) keyCache[surface] = key; } }
    hits[hitCount++] = {parent, surface, key, 1, count};
}
static void Now(float& d, float& g, float& m) {
    if (altCount) {
        const LONG f = bw_capture::CameraFrameNow();
        for (int k = 0; k < altCount; ++k) if (f >= altFrom[k] && f <= altTo[k]) { d = altDarken[k]; g = altGain[k]; if (altMix[k] >= 0.f) m = altMix[k]; return; }
    }
}
static bool Params(IDirect3DDevice7* d, void* caller, const void* returnSlot, DWORD fvf, DWORD count, blend_display::ForceParams& out) {
    if (!parentCount || !d || BWTourGameColour || interior::Inside() || caller != reinterpret_cast<void*>(0x0082f919) || !returnSlot ||
        !(fvf & D3DFVF_DIFFUSE) || (fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW || !count) return false;
    DWORD parent = 0;
    if (!StackReadDword(returnSlot, 0x30u, parent)) return false;
    int slot = -1;
    for (int k = 0; k < parentCount && slot < 0; ++k) if (parents[k] == parent) slot = k;
    if (slot < 0) return false;
    DWORD blend = 0, src = 0, dst = 0, zw = 1, ze = 0, zf = D3DCMP_ALWAYS;
    if (FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) || !blend ||
        FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_SRCBLEND, &src)) || src != D3DBLEND_SRCALPHA ||
        FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_DESTBLEND, &dst)) || dst != D3DBLEND_ONE ||
        FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_ZWRITEENABLE, &zw)) || zw ||
        FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_ZENABLE, &ze)) || !ze ||
        FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_ZFUNC, &zf)) || zf == D3DCMP_ALWAYS) return false;
    float dk = pDarken[slot] >= 0.f ? pDarken[slot] : darken, gn = pGain[slot] >= 0.f ? pGain[slot] : gain;
    const float st = pStrength[slot] > 0.f ? pStrength[slot] : strength;
    float mix = -1.f;
    for (int k = 0; k < mixCount; ++k) if (mixParents[k] == parent) mix = mixValue[k];
    Now(dk, gn, mix);
    if (dk < 0.f || st <= 0.f) return false;
    static LONG skyFrame = -1; static float sky = 0.f;
    if (Frames != skyFrame) { skyFrame = Frames; sky = sky_time::Blend(); }
    const float day = 1.f - (std::min)(1.f, (std::max)(0.f, sky - 1.f));
    if (day <= 0.f) return false;   // full night: the old path (the plain display-space add)
    dk *= day; gn = 1.f + ((std::max)(0.f, gn) - 1.f) * day;
    const int p = (std::max)(1, (std::min)(8, int(std::ceil((std::max)(dk, gn) / st - 1e-3f))));
    out.passes = p; out.cover = dk / (float(p) * st); out.colour = gn / (float(p) * st); out.over = false;
    for (int k = 0; k < meanCount; ++k) if (meanParents[k] == parent) { out.over = true; out.overAlways = true; }   // [effects] glow_over_mean
    if (mix >= 0.f) {   // [effects] glow_over_mix
        out.over = mix > 0.f; out.overAlways = mix > 0.f;
        out.overPasses = mix >= 1.f ? -1 : (std::max)(0, (std::min)(p, int(std::lround(mix * float(p)))));
    }
    if (hitLog) NoteHit(d, parent, count);
    if (LogFile && InterlockedIncrement(&draws) <= 6) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"glow-over\",\"frame\":%ld,\"camera\":%ld,\"parent\":\"%08lx\",\"count\":%lu,\"sky\":%.3f,\"darken\":%.3f,\"gain\":%.3f,\"passes\":%d,\"cover\":%.3f,\"colour\":%.3f}\n",
            Frames, bw_capture::CameraFrameNow(), parent, count, sky, dk, gn, p, out.cover, out.colour);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    return true;
}
} // namespace glow_over
// [effects] shell_over_keys=K1,K2,... (19 Dec 2026, shield agent; hex Remix texture keys, as [effects] occupancy keys its icon
// atlas; default empty = off, old): the solid-shield miracle's striped dome (SPELL_AT_POS magic type 20; drawn by the
// ground-fitted unlit object renderer 0x859530, return 0x859D85) is a glass shell the game draws twice per frame with pack 64
// (key 369DB1BDAD0BE86C): an alpha pass (SRCALPHA / INVSRCALPHA, alpha test, z-write, texture x the game's unlit object colour)
// and an additive pass (SRCALPHA / ONE) of the same model. The texture's lattice is dark green and nearly opaque (alpha > 0.6,
// rgb ~0.20,0.24,0.19), its cells bright amber and nearly clear (alpha < 0.2): 2001 shows a dark lattice with amber-tinted
// cells. On the whole route the alpha pass became a lit surface (neutral colour, sun and sky light on a 0.13 albedo, low-alpha
// cells cut out opaque): a pale mint shell with solid gold cells by day, blue-steel at night. Blended-over (SRCALPHA /
// INVSRCALPHA, depth-tested, z-write on: not the faint rain cone in the same pack) world draws whose stage-0 texture key is listed leave the whole route and take blend_display's
// forced composite instead (rtx.bwBlendDisplay, display space, mean-colour 'over' mark 0xFFFEFDF1 whatever [weather] over_mark
// says): picture x exp(-shell_over_strength x alpha) + the game's colour x (1 - that), unlit, as the 2001 blend did (exp is the
// renderer's coverage law: strength 3 gives the lattice ~0.95 and the cells ~0.26 opacity, 2001 ~1 and ~0.1). The additive pass
// keeps the display-space add. Not in 2001 raster frames. Needs rtx.bwBlendDisplayOverMarked (renderer since c24a8dbb).
// Runs sh1..sh3 (19 Dec): near view by day, lattice luma 129 today -> 89 (2001 57), at night 51 -> 25 (2001 12); cells 232 -> 203
// by day (2001 202); ground and houses outside the dome within 1 level; +0.3..1.6 ms median while the dome is up. The rest of
// the gap is our brighter picture behind and round the dome (dome / surroundings luma 1.07, 2001 1.04).
// shell_over_strength=S (default 3): the composite's total strength (passes x glow_over_strength = S; 3 = five passes).
// shell_over_alternate=N (diagnostic): camera frames with (frame / N) odd keep the old path (same-run before/after).
// shell_over_log=1 (diagnostic): one line per (texture key, renderer, blend, vertex count) of blended draws of 100+ vertices.
namespace shell_over {
static std::uint64_t keys[8] = {}; static int keyCount = 0;
static float total = 3.f;
static LONG alternate = 0;
static bool log = false;
static volatile LONG draws = 0;
static std::uint64_t KeyOf(IDirect3DDevice7* d) {
    // The key hashes the whole texture: cached per surface (the game's packs are loaded once).
    IDirectDrawSurface7* s = nullptr;
    if (FAILED(d->GetTexture(0, &s)) || !s) return 0;
    static std::unordered_map<uintptr_t, std::uint64_t> cache; static SRWLOCK lock = SRWLOCK_INIT;
    const uintptr_t k = reinterpret_cast<uintptr_t>(s);
    s->Release();
    AcquireSRWLockShared(&lock);
    auto it = cache.find(k); const bool hit = it != cache.end(); const std::uint64_t v = hit ? it->second : 0;
    ReleaseSRWLockShared(&lock);
    if (hit) return v;
    const std::uint64_t key = DumpTextureKey(d);
    AcquireSRWLockExclusive(&lock); if (cache.size() < 4096) cache[k] = key; ReleaseSRWLockExclusive(&lock);
    return key;
}
static bool Params(IDirect3DDevice7* d, void* caller, const void* returnSlot, DWORD fvf, DWORD count, blend_display::ForceParams& out) {
    if ((!keyCount && !log) || !d || BWTourGameColour || interior::Inside() || caller != reinterpret_cast<void*>(0x0082f919) || !returnSlot ||
        !(fvf & D3DFVF_DIFFUSE) || (fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW || !count) return false;
    DWORD blend = 0, src = 0, dst = 0, ze = 0, zf = D3DCMP_ALWAYS;
    if (FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) || !blend ||
        FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_SRCBLEND, &src)) || src != D3DBLEND_SRCALPHA ||
        FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_DESTBLEND, &dst)) ||
        FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_ZENABLE, &ze)) || !ze ||
        FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_ZFUNC, &zf)) || zf == D3DCMP_ALWAYS) return false;
    if (dst != D3DBLEND_INVSRCALPHA && !(log && dst == D3DBLEND_ONE && count >= 100)) return false;
    if (!keyCount && count < 100) return false;
    const std::uint64_t key = KeyOf(d);
    bool listed = false;
    for (int k = 0; k < keyCount && !listed; ++k) listed = keys[k] == key;
    const bool alt = alternate > 0 && (bw_capture::CameraFrameNow() / alternate) % 2 == 1;
    DWORD zwOn = 0; device_state_cache::GetRenderState(d, D3DRENDERSTATE_ZWRITEENABLE, &zwOn);
    const bool take = listed && dst == D3DBLEND_INVSRCALPHA && zwOn && total > 0.f && glow_over::strength > 0.f && !alt;   // z-write: not the rain cone's faint streaks (same pack)
    if (log && LogFile && count >= 100) {
        DWORD parent = 0, zw = 0, at = 0; StackReadDword(returnSlot, 0x30u, parent);
        d->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zw); d->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &at);
        static std::unordered_map<std::uint64_t, int> seen; static SRWLOCK seenLock = SRWLOCK_INIT;
        const std::uint64_t id = key ^ (std::uint64_t(parent) << 20) ^ (std::uint64_t(count) << 1) ^ std::uint64_t(dst == D3DBLEND_ONE) ^ (std::uint64_t(take) << 63);
        AcquireSRWLockExclusive(&seenLock); const bool first = seen.size() < 256 && seen.emplace(id, 1).second; ReleaseSRWLockExclusive(&seenLock);
        if (first) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"shell-over\",\"frame\":%ld,\"camera\":%ld,\"key\":\"%016llX\",\"parent\":\"%08lx\",\"dst\":%lu,\"zwrite\":%lu,\"alpha_test\":%lu,\"count\":%lu,\"taken\":%d}\n",
                Frames, bw_capture::CameraFrameNow(), static_cast<unsigned long long>(key), parent, dst, zw, at, count, take ? 1 : 0);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
    }
    if (!take) return false;
    const int p = (std::max)(1, (std::min)(8, int(std::ceil(total / glow_over::strength - 1e-3f))));
    const float scale = total / (float(p) * glow_over::strength);
    out.passes = p; out.cover = scale; out.colour = (std::min)(1.f, scale); out.over = true; out.overAlways = true;
    InterlockedIncrement(&draws);
    return true;
}
} // namespace shell_over

// House occupancy is a row of alpha-tested person icons in world space.
// Preserve depth testing and the original yellow/green vertex colours through
// the renderer's display-space blend. The same atlas also holds other icons.
namespace occupancy {
static bool enabled = false;
struct Scope {
    IDirect3DDevice7* device = nullptr;
    Scope(IDirect3DDevice7* d, void* caller, D3DPRIMITIVETYPE type, DWORD fvf, const void* v, DWORD count, DWORD indices) {
        if (!enabled || !blend_display::enabled || BWTourGameColour || !d || !v ||
            caller != reinterpret_cast<void*>(0x0082f919) || type != D3DPT_TRIANGLELIST ||
            fvf != 0x1c4 || count != 4 || indices != 6) return;
        const auto* quad = static_cast<const TLVertex*>(v);
        const DWORD colour = quad[0].diffuse;
        if (colour != 0xfff8d235 && colour != 0xff5c822f) return;
        for (int i = 1; i < 4; ++i) if (quad[i].diffuse != colour || quad[i].rhw != quad[0].rhw) return;
        if (DumpTextureKey(d) != 0x765D50B003D11CB4ull) return;
        DWORD write = 0, test = 0, dst = 0;
        if (FAILED(d->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &write)) || !write ||
            FAILED(d->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &test)) || !test ||
            FAILED(d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst)) || dst != D3DBLEND_INVSRCALPHA ||
            FAILED(d->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, FALSE))) return;
        device = d;
        // Consume this one-shot route just as IndexedAtCaller does. Restoring
        // it would leak the icon route into the next draw or coverage pass.
        objects_whole::route = 0;
        if (DumpNow && LogFile) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"occupancy\",\"frame\":%ld,\"colour\":\"%08lx\"}\n", Frames, colour);
            ReleaseSRWLockExclusive(&LogLock);
        }
    }
    ~Scope() { if (device) device->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE); }
};
} // namespace occupancy
#include "Weather.inc"   // [weather] storm_at / rain_over / log_every / rain_lines
#include "ShadowRoleBridge.inc"
#include "NativeTerrainScope.inc"
#include "NativeTerrainPrimaryScope.inc"
#ifdef BW_LABEL_TRACE
#include "IslandTerrain.inc"
#include "TerrainMark.inc"
#include "TerrainMesh.inc"
#endif
// [objects] foreground_fit (see namespace foreground).
namespace foreground {
static bool FitNow() {
    bool on = fit;
    if (fitAltCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < fitAltCount; ++k) if (camera >= fitAltFrom[k] && camera <= fitAltTo[k]) { on = !on; break; }
    }
    return on;
}
// At BeginScene: start from last frame's scale (a little higher, so it climbs back to [objects] foreground_scale
// when nothing needs it lower), so every part of a model is moved alike from the first draw of the frame.
static void BeginFit() {
    const float last = frameScale > 0.f ? frameScale : scale;
    frameScale = (std::min)(scale, last * 1.25f);
    const float lastDepth = depthScale > 0.f ? depthScale : scale;
    depthScale = (std::min)(scale, lastDepth * 1.25f);
}
// The scale for this draw: the frame's, lowered until the sampled vertices (positions at stride, through the row-major
// D3D world matrix when given) moved toward the eye lie above the sea plane and the drawn ground by the margin.
static float FitScale(const float eye[3], const unsigned char* positions, size_t count, size_t stride, const float* world) {
    if (!FitNow()) return scale;
    if (frameScale <= 0.f) frameScale = scale;
    float s = frameScale;
    if (!positions || !count) return s;
    auto floorAt = [](float x, float z) {
        float f = sea_surface::level;
#ifdef BW_LABEL_TRACE
        const float g = terrain_mesh::DrawnHeight(x, z);
        if (std::isfinite(g)) f = (std::max)(f, g);
#endif
        return f;
    };
    if (!(eye[1] > floorAt(eye[0], eye[2]) + fitMargin)) return s;   // the camera itself is not above them
    const size_t step = count > 64 ? count / 64 : 1;
    for (int pass = 0; pass < 4; ++pass) {
        float fitNeed = s;
        for (size_t i = 0; i < count; i += step) {
            const float* q = reinterpret_cast<const float*>(positions + i * stride);
            float p[3];
            if (world) for (int j = 0; j < 3; ++j) p[j] = q[0] * world[j] + q[1] * world[4 + j] + q[2] * world[8 + j] + world[12 + j];
            else for (int j = 0; j < 3; ++j) p[j] = q[j];
            if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]) || p[1] >= eye[1]) continue;
            const float m[3] = {eye[0] + (p[0] - eye[0]) * s, eye[1] + (p[1] - eye[1]) * s, eye[2] + (p[2] - eye[2]) * s};
            const float f = floorAt(m[0], m[2]) + fitMargin;
            if (m[1] >= f) continue;
            fitNeed = (std::min)(fitNeed, (eye[1] - f) / (eye[1] - p[1]));   // the vertex's scale that meets that floor height
        }
        if (fitNeed >= s) break;
        s = (std::max)(fitMin, fitNeed);
        if (s <= fitMin) break;
    }
    if (s < frameScale) { frameScale = s; InterlockedIncrement(&fitLowered); }
    if (s < fitLowest) fitLowest = s;
    return s;
}
// [objects] foreground_buried: s capped so that the farthest sampled vertex (through the row-major world matrix when given)
// moved toward the eye lies within depthMax of it.
static float DepthCap(float s, const float eye[3], const unsigned char* positions, size_t count, size_t stride, const float* world) {
    bool on = depthMax > 0.f;
    if (depthAltCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < depthAltCount; ++k) if (camera >= depthAltFrom[k] && camera <= depthAltTo[k]) { on = !on; break; }
    }
    if (!on || !(depthMax > 0.f)) return s;
    if (depthScale <= 0.f) depthScale = scale;
    float far2 = 0.f;
    if (positions && count) {
        const size_t step = count > 256 ? count / 256 : 1;
        for (size_t i = 0; i < count; i += step) {
            const float* q = reinterpret_cast<const float*>(positions + i * stride);
            float p[3];
            if (world) for (int j = 0; j < 3; ++j) p[j] = q[0] * world[j] + q[1] * world[4 + j] + q[2] * world[8 + j] + world[12 + j];
            else for (int j = 0; j < 3; ++j) p[j] = q[j];
            const float d2 = (p[0] - eye[0]) * (p[0] - eye[0]) + (p[1] - eye[1]) * (p[1] - eye[1]) + (p[2] - eye[2]) * (p[2] - eye[2]);
            if (std::isfinite(d2) && d2 > far2) far2 = d2;
        }
    }
    if (far2 > 0.f) {
        const float depthNeed = depthMax / std::sqrt(far2);
        if (depthNeed < depthScale) { depthScale = (std::max)(.01f * scale, depthNeed); InterlockedIncrement(&depthLowered); }
    }
    return (std::min)(s, depthScale);
}
} // namespace foreground
bw_live_metadata::GenerationBackendQuery bw_generation_device7_v1::weightedTerrainBackend() noexcept {
    using namespace native_terrain_primary_v1;
    return ready && registerWeights && beginWeighted ? query : nullptr;
}
// [interior] census=1 (27 Nov 2026, diagnostic): indoors, the first 96 distinct blended draws (hook, caller,
// blend factors, vertex alpha range, texture, vertex count) are logged as interior-blend.
namespace interior_census {
static bool on = false;
static void Note(IDirect3DDevice7* d, const char* hook, void* caller, DWORD fvf, const void* vertices, DWORD count, const WORD* indices, DWORD indexCount) {
    if (!on || !interior::Inside() || !LogFile) return;
    DWORD blend = 0, src = 0, dst = 0;
    d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend);
    if (!blend) return;
    d->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src); d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst);
    const DWORD stride = TlStride(fvf);
    DWORD lo = 255, hi = 0;
    if (stride && vertices && (fvf & D3DFVF_DIFFUSE)) {
        const DWORD n = indices ? indexCount : count;
        for (DWORD k = 0; k < n; ++k) {
            const DWORD i = indices ? indices[k] : k; if (i >= count) continue;
            DWORD c = 0; if (!SafeCopy(&c, static_cast<const unsigned char*>(vertices) + size_t(i) * stride + 16, 4)) break;
            lo = (std::min)(lo, c >> 24); hi = (std::max)(hi, c >> 24);
        }
    }
    IDirectDrawSurface7* t = nullptr; d->GetTexture(0, &t); if (t) t->Release();
    static std::vector<std::uint64_t> seen;
    const std::uint64_t key = (std::uint64_t(reinterpret_cast<uintptr_t>(caller)) << 32) ^ (std::uint64_t(src) << 24) ^ (std::uint64_t(dst) << 16) ^ (std::uint64_t(lo) << 8) ^ hi ^ (std::uint64_t(reinterpret_cast<uintptr_t>(t)) << 7);
    if (seen.size() >= 96 || std::find(seen.begin(), seen.end(), key) != seen.end()) return;
    seen.push_back(key);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"interior-blend\",\"frame\":%ld,\"hook\":\"%s\",\"caller\":\"%p\",\"fvf\":\"%lx\",\"src\":%lu,\"dst\":%lu,\"alpha\":[%lu,%lu],\"texture\":\"%p\",\"vertices\":%lu}\n",
        Frames, hook, caller, fvf, src, dst, lo, hi, static_cast<void*>(t), count);
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
}
}
// [colour] black_factor=1 (20 Nov 2026): a textured draw whose vertex colours are all black (RGB 0) and whose stage 0
// multiplies its texture by the vertex colour takes that black from the texture factor instead (stage 0 colour argument
// DIFFUSE -> TFACTOR, factor 0xFF000000; alpha unchanged). Remix treats vertex colour as baked lighting
// (rtx.vertexColorIsBakedLighting: each colour divided by its largest component), so black became white: the game's
// drop-shadow copies of world text (the temple scrolls' titles: a black copy a few pixels off the coloured one) were drawn
// as a second, light copy and the titles read doubled. Rasterised the result is the same as the game's. 0 = as before.
// [colour] pair_colour=1 (20 Nov 2026): the draw right after such a black draw, with the same texture and vertex count and one
// colour on every vertex (the coloured copy of the shadowed text), takes that colour from the texture factor too: the same
// normalisation made the titles' yellow (C8C832) a pale cream ((1, 1, 0.25) mixed 0.6 toward white). 0 = as before.
namespace black_factor {
static bool on = false, pairColour = false, titleNoHistory = false;
static LONG sequence = 0, blackSequence = -10;   // draws seen by Scope (render thread); the last black one
static IDirectDrawSurface7* blackTexture = nullptr; static DWORD blackCount = 0;
static volatile LONG pairs = 0;
static volatile LONG draws = 0;
// [colour] black_factor_off=A-B,C-D (diagnostic): the old colour in these camera frames, for same-run comparisons.
static LONG offFrom[8] = {}, offTo[8] = {};
static int offCount = 0;
static void Configure(const wchar_t* configuration) {
    on = GetPrivateProfileIntW(L"colour", L"black_factor", 0, configuration) != 0;
    pairColour = GetPrivateProfileIntW(L"colour", L"pair_colour", 0, configuration) != 0;
    titleNoHistory = GetPrivateProfileIntW(L"colour", L"title_no_history", 0, configuration) != 0;
    wchar_t text[128] = {};
    GetPrivateProfileStringW(L"colour", L"black_factor_off", L"", text, 128, configuration);
    offCount = 0;
    for (wchar_t* q = text; *q && offCount < 8;) {
        wchar_t* end = nullptr; const long a = wcstol(q, &end, 10);
        if (end == q || *end != L'-') break;
        const long b = wcstol(end + 1, &end, 10);
        offFrom[offCount] = a; offTo[offCount] = b; ++offCount;
        q = end; while (*q == L',' || *q == L' ') ++q;
    }
}
static bool Active() {
    if (!on) return false;
    if (!offCount) return true;
    const LONG camera = bw_capture::CameraFrameNow();
    for (int k = 0; k < offCount; ++k) if (camera >= offFrom[k] && camera <= offTo[k]) return false;
    return true;
}
static std::vector<std::uint64_t> seen;   // callers x textures logged once each (at most 64)
struct Scope {
    IDirect3DDevice7* d = nullptr; DWORD factor = 0, which = 0, arg = 0; bool changedArg = false, prevShadowPush = false;
    Scope(IDirect3DDevice7* device, void* caller, DWORD fvf, const void* vertices, DWORD count, const WORD* indices, DWORD indexCount) {
        prevShadowPush = shadowPush;
        const LONG seq = ++sequence;
        if (!Active() || !device || !vertices || !count || !(fvf & D3DFVF_DIFFUSE) || (fvf & D3DFVF_RESERVED1)) return;
        const DWORD pos = fvf & D3DFVF_POSITION_MASK;
        if (pos != D3DFVF_XYZRHW && pos != D3DFVF_XYZ) return;
        const DWORD colourAt = pos == D3DFVF_XYZRHW ? 16u : 12u + ((fvf & D3DFVF_NORMAL) ? 12u : 0u);
        const DWORD step = ui_defer::FvfSize(fvf);
        if (!step) return;
        const bool maybePair = pairColour && seq == blackSequence + 1 && count == blackCount;
        const unsigned char* base = static_cast<const unsigned char*>(vertices);
        const DWORD firstIdx = (indices && indexCount) ? indices[0] : 0u;
        DWORD first = 0;
        if (firstIdx >= count || !SafeCopy(&first, base + size_t(firstIdx) * step + colourAt, 4)) return;
        first &= 0x00ffffffu;
        if (first != 0 && !maybePair) return;
        DWORD op = 0, a1 = 0, a2 = 0;
        if (FAILED(device->GetTextureStageState(0, D3DTSS_COLOROP, &op)) || (op != D3DTOP_MODULATE && op != D3DTOP_MODULATE2X && op != D3DTOP_MODULATE4X) ||
            FAILED(device->GetTextureStageState(0, D3DTSS_COLORARG1, &a1)) || FAILED(device->GetTextureStageState(0, D3DTSS_COLORARG2, &a2))) return;
        const DWORD m1 = a1 & D3DTA_SELECTMASK, m2 = a2 & D3DTA_SELECTMASK;
        DWORD stage = 0;
        if (m1 == D3DTA_TEXTURE && m2 == D3DTA_DIFFUSE && !(a2 & ~D3DTA_SELECTMASK)) stage = D3DTSS_COLORARG2;
        else if (m2 == D3DTA_TEXTURE && m1 == D3DTA_DIFFUSE && !(a1 & ~D3DTA_SELECTMASK)) stage = D3DTSS_COLORARG1;
        if (!stage) return;
        IDirectDrawSurface7* texture = nullptr;
        if (FAILED(device->GetTexture(0, &texture)) || !texture) return;
        texture->Release();
        if (first != 0 && texture != blackTexture) return;
        // One colour (RGB) on every used vertex, or none.
        bool uniform = true;
        auto same = [&](DWORD i) {
            DWORD c = 0;
            if (i >= count || !SafeCopy(&c, base + size_t(i) * step + colourAt, 4)) return false;
            return (c & 0x00ffffffu) == first;
        };
        if (indices && indexCount) { for (DWORD k = 1; k < indexCount && uniform; ++k) uniform = same(indices[k]); }
        else { for (DWORD i = 1; i < count && uniform; ++i) uniform = same(i); }
        if (!uniform) return;
        DWORD colour = 0;
        if (first == 0) { blackSequence = seq; blackTexture = texture; blackCount = count; }
        else if (maybePair && texture == blackTexture) {
            colour = first; InterlockedIncrement(&pairs);
            if (pos == D3DFVF_XYZRHW && interior::Inside()) interior_look::NoteText(fvf, vertices, count, indices, indexCount);   // [interior] backlit_text
        }
        else return;
        if (FAILED(device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &factor))) return;
        d = device; which = stage; arg = stage == D3DTSS_COLORARG2 ? a2 : a1;
        bool applyNoHistory = (titleNoHistory && interior::Inside());
        if (!applyNoHistory && ui_remaster::worldTextNoHistory && !interior::Inside()) {
            const bool quadBatch = count >= 4 && (count % 4) == 0 && (!indices || indexCount == (count / 4) * 6);
            DWORD ab = 0, at = 0;
            if (quadBatch &&
                ((SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &ab)) && ab) ||
                 (SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &at)) && at))) {
                applyNoHistory = true;
            }
        }
        if (applyNoHistory) {
            // [colour] title_no_history=1 / [ui] world_text_no_history=1: mark moving title & floating world-text
            // draws with 0xFFFEFDF0 for renderer rtx.bwAnimatedHistory (no-history / particle-layer anti-ghosting).
            // Leave COLORARG at D3DTA_DIFFUSE so both Draw 1 (black shadow) and Draw 2 (yellow foreground)
            // use raw vertex diffuse (renderer isVertexColorBakedLighting = false).
            d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEFDF0u);
        } else {
            d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFF000000u | colour);
            d->SetTextureStageState(0, D3DTEXTURESTAGESTATETYPE(which), D3DTA_TFACTOR);
            changedArg = true;
        }
        if (first == 0) shadowPush = true;
        const LONG n = InterlockedIncrement(&draws);
        const std::uint64_t key = (std::uint64_t(reinterpret_cast<uintptr_t>(caller)) << 32) | std::uint64_t(reinterpret_cast<uintptr_t>(texture));
        if (LogFile && seen.size() < 64 && std::find(seen.begin(), seen.end(), key) == seen.end()) {
            seen.push_back(key);
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"black-factor\",\"frame\":%ld,\"camera\":%ld,\"draws\":%ld,\"caller\":\"%p\",\"texture\":\"%p\",\"fvf\":\"%lx\",\"count\":%lu,\"inside\":%d}\n",
                Frames, bw_capture::CameraFrameNow(), n, caller, static_cast<void*>(texture), fvf, count, interior::Inside() ? 1 : 0);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
    }
    ~Scope() { shadowPush = prevShadowPush; if (d) { if (changedArg) d->SetTextureStageState(0, D3DTEXTURESTAGESTATETYPE(which), arg); d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, factor); } }
};
}
// [objects] miracle_shell_fix=1 (default 0): world miracle bubble shell draws (tex_key 0x94561CCBB8D5E107,
// ALPHABLEND=1, LIGHTING=1, FVF=0x112 without vertex diffuse colour) carry translucency in mat.diffuse
// (e.g. alpha 0.582) and leave ZWRITEENABLE=TRUE. Remix ignores fixed-function material diffuse alpha
// without vertex colour, blowing out the bubble shell and Z-occluding inner Fire/Water/Heal icons.
// Bake mat.diffuse (preserving mat.diffuse.a) into D3DFVF_DIFFUSE and disable ZWRITEENABLE for the draw.
namespace miracle_shell_fix {
static bool enabled = false;
static volatile LONG draws = 0;
static volatile LONG loggedFirst = 0;
static constexpr std::uint64_t ShellTexKey = 0x94561CCBB8D5E107ull;
static bool Matches(IDirect3DDevice7* device, IDirect3DVertexBuffer7* buffer) {
    if (!enabled || !device || !buffer || interior::Inside()) return false;
    DWORD blend = 0, lighting = 0;
    if (FAILED(device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) || !blend) return false;
    if (FAILED(device->GetRenderState(D3DRENDERSTATE_LIGHTING, &lighting)) || !lighting) return false;
    D3DVERTEXBUFFERDESC vd = {}; vd.dwSize = sizeof(vd);
    if (FAILED(buffer->GetVertexBufferDesc(&vd)) || vd.dwFVF != (D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1)) return false;
    return DumpTextureKey(device) == ShellTexKey;
}
static bool Draw(IDirect3DDevice7* device, D3DPRIMITIVETYPE type, IDirect3DVertexBuffer7* buffer,
                 DWORD start, DWORD count, WORD* indices, DWORD indexCount, DWORD flags, HRESULT* result) {
    if (!enabled || !device || !buffer || !count) return false;
    D3DVERTEXBUFFERDESC vd = {}; vd.dwSize = sizeof(vd);
    if (FAILED(buffer->GetVertexBufferDesc(&vd)) || vd.dwFVF != (D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1)) return false;
    if (start + count > vd.dwNumVertices) return false;
    D3DMATERIAL7 mat = {};
    if (FAILED(device->GetMaterial(&mat))) return false;
    auto toByte = [](float v) -> DWORD {
        if (!std::isfinite(v)) return 0u;
        return DWORD((std::min)(255.f, (std::max)(0.f, v * 255.f + 0.5f)));
    };
    const float r = (std::min)(1.f, (std::max)(0.f, mat.diffuse.r + mat.emissive.r));
    const float g = (std::min)(1.f, (std::max)(0.f, mat.diffuse.g + mat.emissive.g));
    const float b = (std::min)(1.f, (std::max)(0.f, mat.diffuse.b + mat.emissive.b));
    const float a = (std::min)(1.f, (std::max)(0.f, mat.diffuse.a));
    const DWORD bakedColor = (toByte(a) << 24) | (toByte(r) << 16) | (toByte(g) << 8) | toByte(b);
    constexpr DWORD inStride = 32;    // XYZ(12) + NORMAL(12) + TEX1(8)
    constexpr DWORD outStride = 36;   // XYZ(12) + NORMAL(12) + DIFFUSE(4) + TEX1(8)
    void* data = nullptr; DWORD size = 0;
    if (FAILED(buffer->Lock(DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, &data, &size)) || !data) return false;
    if (size && size < (start + count) * inStride) { buffer->Unlock(); return false; }
    static thread_local std::vector<unsigned char> out;
    out.resize(size_t(count) * outStride);
    const unsigned char* src = static_cast<const unsigned char*>(data) + size_t(start) * inStride;
    for (DWORD i = 0; i < count; ++i) {
        unsigned char* o = out.data() + size_t(i) * outStride;
        const unsigned char* s = src + size_t(i) * inStride;
        memcpy(o, s, 24);
        memcpy(o + 24, &bakedColor, 4);
        memcpy(o + 28, s + 24, 8);
    }
    buffer->Unlock();
    DWORD lightingWas = TRUE, zwriteWas = TRUE;
    device->GetRenderState(D3DRENDERSTATE_LIGHTING, &lightingWas);
    device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zwriteWas);
    device->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    device->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, FALSE);
    *result = reinterpret_cast<IndexedFn>(OriginalTable[26])(
        device, type, vd.dwFVF | D3DFVF_DIFFUSE, out.data(), count, indices, indexCount, flags);
    device->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, zwriteWas);
    device->SetRenderState(D3DRENDERSTATE_LIGHTING, lightingWas);
    const LONG n = InterlockedIncrement(&draws);
    if (LogFile && !InterlockedExchange(&loggedFirst, 1)) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"miracle-shell-fix\",\"frame\":%ld,\"draws\":%ld,\"tex_key\":\"94561CCBB8D5E107\",\"fvf\":%lu,\"count\":%lu,\"indices\":%lu,\"mat_diffuse\":[%.3f,%.3f,%.3f,%.3f],\"baked\":\"%08lx\",\"zwrite_was\":%lu}\n",
            Frames, n, vd.dwFVF, count, indexCount, mat.diffuse.r, mat.diffuse.g, mat.diffuse.b, mat.diffuse.a, bakedColor, zwriteWas);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
    return true;
}
} // namespace miracle_shell_fix
// [ui] hud_3d_preview_fix=1 (default 0): FUN_0068b7e0 sets [0x00fa9398]=1 (uint32) and float screen offsets
// [0x00fa939c]=offX, [0x00fa93a0]=offY, moves the camera to (0,0,10), and draws 3D HUD previews (Worship site,
// Town centre, toolbar miracle/building icons). Software-TnL draws (FUN_0082f810 / FUN_0082f920) add (offX,offY)
// to XYZRHW vertices; HW-TnL VB draws (0x008847D3) never applied (offX,offY) and Remix ignored the temp camera,
// causing previews to vanish to (0,0,10) or appear at dead screen centre. Project VB draws into XYZRHW + (offX,offY)
// and route both VB and XYZRHW preview draws into ui_defer::Hold so they render above their HUD symbols after injectRTX().
namespace hud_3d_preview {
static bool enabled = false;
static volatile LONG heldVb = 0;
static volatile LONG heldRhw = 0;
static volatile LONG loggedFirstVb = 0;
static volatile LONG loggedFirstRhw = 0;
static bool Active() {
    if (!enabled) return false;
    return *reinterpret_cast<const volatile uint32_t*>(0x00fa9398u) != 0u;
}
static bool ReadOffset(float& offX, float& offY, const D3DVIEWPORT7& vp) {
    const float ox = *reinterpret_cast<const volatile float*>(0x00fa939cu);
    const float oy = *reinterpret_cast<const volatile float*>(0x00fa93a0u);
    if (!std::isfinite(ox) || !std::isfinite(oy)) return false;
    float sx = 1.f, sy = 1.f;
    const int32_t scrW = *reinterpret_cast<const volatile int32_t*>(0x00e839e4u);
    const int32_t scrH = *reinterpret_cast<const volatile int32_t*>(0x00e839e8u);
    if (scrW > 0 && scrH > 0) {
        sx = float(vp.dwWidth) / float(scrW);
        sy = float(vp.dwHeight) / float(scrH);
    }
    offX = ox * sx;
    offY = oy * sy;
    return true;
}
static float CompressDepth(float z) {
    const float c = std::isfinite(z) ? (std::max)(0.f, (std::min)(1.f, z)) : 0.5f;
    return 0.0001f + c * 0.0009f;
}
// [ui] hud_preview_ortho: the held preview as XYZ (screen x, y, depth) under an orthographic projection with identity
// world and view, as the hook submits its other interface draws (ConvertedDraw overlay), not as pre-transformed XYZRHW.
static void MakeOrtho(ui_defer::Held& h, const D3DVIEWPORT7& vp) {
    const DWORD stride = ui_defer::FvfSize(h.fvf);
    if ((h.fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW || !stride || h.v.size() < size_t(stride) * h.count) return;
    const DWORD outFvf = (h.fvf & ~D3DFVF_POSITION_MASK) | D3DFVF_XYZ;
    const DWORD outStride = stride - 4;
    std::vector<unsigned char> o(size_t(outStride) * h.count);
    for (DWORD i = 0; i < h.count; ++i) {
        const unsigned char* src = h.v.data() + size_t(i) * stride;
        unsigned char* dst = o.data() + size_t(i) * outStride;
        memcpy(dst, src, 12);
        memcpy(dst + 12, src + 16, stride - 16);
    }
    h.v.swap(o); h.fvf = outFvf;
    D3DMATRIX identity = {}; identity._11 = identity._22 = identity._33 = identity._44 = 1.f;
    D3DMATRIX ortho;
    DirectX::XMStoreFloat4x4(reinterpret_cast<DirectX::XMFLOAT4X4*>(&ortho),
        DirectX::XMMatrixOrthographicOffCenterLH(float(vp.dwX), float(vp.dwX + vp.dwWidth), float(vp.dwY + vp.dwHeight), float(vp.dwY), 0.f, 1.f));
    h.state.m[0] = identity; h.state.m[1] = identity; h.state.m[2] = ortho;
    h.state.mOk[0] = h.state.mOk[1] = h.state.mOk[2] = true;
}
static bool TryHoldRhw(IDirect3DDevice7* device, D3DPRIMITIVETYPE type, DWORD fvf, const void* vertices,
                       DWORD count, const WORD* indices, DWORD indexCount, DWORD flags, void* caller, HRESULT* result) {
    if (!Active() || !device || !vertices || !count) return false;
    if ((fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW) return false;
    const DWORD stride = ui_defer::FvfSize(fvf);
    if (!stride) return false;
    static thread_local std::vector<unsigned char> copy;
    copy.resize(size_t(count) * stride);
    memcpy(copy.data(), vertices, copy.size());
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (DWORD i = 0; i < count; ++i) {
        float* p = reinterpret_cast<float*>(copy.data() + size_t(i) * stride);
        p[2] = CompressDepth(p[2]);
        if (std::isfinite(p[0]) && std::isfinite(p[1])) {
            x0 = (std::min)(x0, p[0]); x1 = (std::max)(x1, p[0]);
            y0 = (std::min)(y0, p[1]); y1 = (std::max)(y1, p[1]);
        }
    }
    if (ui_defer::Hold(device, type, fvf, copy.data(), count, indices, indexCount, flags, reinterpret_cast<uintptr_t>(caller))) {
        if (!ui_defer::held.empty()) {
            auto& h = ui_defer::held.back();
            h.hud3dPreview = true;
            ui_remaster::SetHeldRS(h.state, D3DRENDERSTATE_LIGHTING, FALSE);
            ui_remaster::SetHeldRS(h.state, D3DRENDERSTATE_FOGENABLE, FALSE);
            ui_remaster::SetHeldRS(h.state, D3DRENDERSTATE_ZENABLE, D3DZB_FALSE);
            ui_remaster::SetHeldRS(h.state, D3DRENDERSTATE_ZWRITEENABLE, FALSE);
            D3DVIEWPORT7 hvp = {};
            if (ui_remaster::HudPreviewOrthoNow() && SUCCEEDED(device->GetViewport(&hvp)) && hvp.dwWidth && hvp.dwHeight) MakeOrtho(h, hvp);
        }
        const LONG total = InterlockedIncrement(&ui_defer::hud3dPreviewsHeld);
        const LONG rhwN = InterlockedIncrement(&heldRhw);
        if (LogFile && !InterlockedExchange(&loggedFirstRhw, 1)) {
            const float ox = *reinterpret_cast<const volatile float*>(0x00fa939cu);
            const float oy = *reinterpret_cast<const volatile float*>(0x00fa93a0u);
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"hud-3d-preview-fix\",\"frame\":%ld,\"path\":\"rhw\",\"caller\":\"%p\",\"hud_3d_previews_held\":%ld,\"vb\":%ld,\"rhw\":%ld,\"off\":[%.1f,%.1f],\"box\":[%.1f,%.1f,%.1f,%.1f],\"count\":%lu,\"indices\":%lu}\n",
                Frames, caller, total, heldVb, rhwN, ox, oy, x0, y0, x1, y1, count, indexCount);
            fflush(LogFile);
            ReleaseSRWLockExclusive(&LogLock);
        }
        *result = D3D_OK;
        return true;
    }
    D3DVIEWPORT7 vp = {};
    if (ui_remaster::toolbarAutohide && SUCCEEDED(device->GetViewport(&vp)) && vp.dwHeight > 0) {
        const float cy = 0.5f * (y0 + y1);
        if (cy >= float(vp.dwHeight) * 0.84f && ui_remaster::toolbar_hide::UpdateAlpha(float(vp.dwWidth), float(vp.dwHeight)) <= 0.01f) {
            *result = D3D_OK;
            return true;
        }
    }
    if (indices && indexCount)
        *result = reinterpret_cast<IndexedFn>(OriginalTable[26])(device, type, fvf, copy.data(), count, const_cast<WORD*>(indices), indexCount, flags);
    else
        *result = reinterpret_cast<PrimitiveFn>(OriginalTable[25])(device, type, fvf, copy.data(), count, flags);
    return true;
}
static bool TryHoldVb(IDirect3DDevice7* device, D3DPRIMITIVETYPE type, IDirect3DVertexBuffer7* buffer,
                      DWORD start, DWORD count, const WORD* indices, DWORD indexCount, DWORD flags,
                      void* caller, HRESULT* result) {
    if (!Active() || !device || !buffer || !count) return false;
    D3DVERTEXBUFFERDESC vd = {}; vd.dwSize = sizeof(vd);
    if (FAILED(buffer->GetVertexBufferDesc(&vd))) return false;
    if ((vd.dwFVF & D3DFVF_POSITION_MASK) != D3DFVF_XYZ || start + count > vd.dwNumVertices) return false;
    D3DMATRIX world = {}, view = {}, proj = {};
    D3DVIEWPORT7 vp = {};
    if (FAILED(device->GetTransform(D3DTRANSFORMSTATE_WORLD, &world)) ||
        FAILED(device->GetTransform(D3DTRANSFORMSTATE_VIEW, &view)) ||
        FAILED(device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &proj)) ||
        FAILED(device->GetViewport(&vp)) || !vp.dwWidth || !vp.dwHeight) return false;
    float offX = 0.f, offY = 0.f;
    if (!ReadOffset(offX, offY, vp)) return false;
    const DWORD inFvf = vd.dwFVF;
    const DWORD inStride = ui_defer::FvfSize(inFvf);
    if (!inStride) return false;
    DWORD fieldOff = 12;   // D3DFVF_XYZ
    const bool hasNormal = (inFvf & D3DFVF_NORMAL) != 0;
    const DWORD normalOff = hasNormal ? fieldOff : 0; if (hasNormal) fieldOff += 12;
    if (inFvf & D3DFVF_RESERVED1) fieldOff += 4;
    const bool hasDiffuse = (inFvf & D3DFVF_DIFFUSE) != 0;
    const DWORD diffuseOff = hasDiffuse ? fieldOff : 0; if (hasDiffuse) fieldOff += 4;
    const bool hasSpecular = (inFvf & D3DFVF_SPECULAR) != 0;
    const DWORD specularOff = hasSpecular ? fieldOff : 0; if (hasSpecular) fieldOff += 4;
    const DWORD texOff = fieldOff;
    const DWORD texBytes = inStride >= texOff ? (inStride - texOff) : 0;
    const DWORD outFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | (inFvf & D3DFVF_SPECULAR) | (inFvf & (D3DFVF_TEXCOUNT_MASK | 0xFFFF0000u));
    const DWORD outStride = ui_defer::FvfSize(outFvf);
    if (!outStride) return false;
    void* data = nullptr; DWORD size = 0;
    if (FAILED(buffer->Lock(DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, &data, &size)) || !data) return false;
    if (size && size < (start + count) * inStride) { buffer->Unlock(); return false; }
    DWORD lighting = 0, ambientRs = 0, colorVertex = TRUE, diffSrc = D3DMCS_COLOR1, ambSrc = D3DMCS_MATERIAL, emisSrc = D3DMCS_MATERIAL;
    device->GetRenderState(D3DRENDERSTATE_LIGHTING, &lighting);
    D3DMATERIAL7 mat = {};
    D3DLIGHT7 lights[8] = {};
    int lightCount = 0;
    const int lightMode = ui_remaster::HudPreviewLightNow();   // [ui] hud_preview_light
    if (lighting) {
        device->GetMaterial(&mat);
        device->GetRenderState(D3DRENDERSTATE_AMBIENT, &ambientRs);
        device->GetRenderState(D3DRENDERSTATE_COLORVERTEX, &colorVertex);
        device->GetRenderState(D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, &diffSrc);
        device->GetRenderState(D3DRENDERSTATE_AMBIENTMATERIALSOURCE, &ambSrc);
        device->GetRenderState(D3DRENDERSTATE_EMISSIVEMATERIALSOURCE, &emisSrc);
        for (DWORD li = 0; li < 8 && lightMode == 0; ++li) {
            if (sky_time::ownLight > 0 && int(li) == sky_time::ownLight) continue;
            BOOL en = FALSE; D3DLIGHT7 l = {};
            if (FAILED(device->GetLightEnable(li, &en)) || !en || FAILED(device->GetLight(li, &l))) continue;
            if (l.dcvDiffuse.r < 0.f || l.dcvDiffuse.g < 0.f || l.dcvDiffuse.b < 0.f) continue;
            lights[lightCount++] = l;
        }
    }
    using namespace DirectX;
    const XMMATRIX mWVP = XMMatrixMultiply(
        XMMatrixMultiply(XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(&world)),
                         XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(&view))),
        XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(&proj)));
    static thread_local std::vector<unsigned char> outVerts;
    outVerts.resize(size_t(count) * outStride);
    const unsigned char* srcBase = static_cast<const unsigned char*>(data) + size_t(start) * inStride;
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    bool anyInFront = false;
    DWORD outLo[4] = { 255, 255, 255, 255 }, outHi[4] = { 0, 0, 0, 0 };   // B, G, R, A
    auto toByte = [](float v) -> DWORD {
        if (!std::isfinite(v)) return 0u;
        return DWORD((std::min)(255.f, (std::max)(0.f, v * 255.f + 0.5f)));
    };
    for (DWORD i = 0; i < count; ++i) {
        const unsigned char* s = srcBase + size_t(i) * inStride;
        unsigned char* o = outVerts.data() + size_t(i) * outStride;
        const float* p = reinterpret_cast<const float*>(s);
        const XMVECTOR clip = XMVector4Transform(XMVectorSet(p[0], p[1], p[2], 1.f), mWVP);
        float cw = XMVectorGetW(clip);
        if (cw > 1e-4f) anyInFront = true;
        else cw = 1e-4f;
        const float invW = 1.f / cw;
        const float ndcX = XMVectorGetX(clip) * invW;
        const float ndcY = XMVectorGetY(clip) * invW;
        const float ndcZ = XMVectorGetZ(clip) * invW;
        const float sx = float(vp.dwX) + (ndcX * 0.5f + 0.5f) * float(vp.dwWidth) + offX;
        const float sy = float(vp.dwY) + (0.5f - ndcY * 0.5f) * float(vp.dwHeight) + offY;
        const float sz = CompressDepth(ndcZ);
        const float xyzw[4] = { sx, sy, sz, invW };
        memcpy(o, xyzw, 16);
        if (std::isfinite(sx) && std::isfinite(sy)) {
            x0 = (std::min)(x0, sx); x1 = (std::max)(x1, sx);
            y0 = (std::min)(y0, sy); y1 = (std::max)(y1, sy);
        }
        DWORD vcol = 0xFFFFFFFFu;
        if (hasDiffuse) memcpy(&vcol, s + diffuseOff, 4);
        DWORD outDiffuse = vcol;
        if (lighting) {
            auto pickColor = [&](DWORD srcMode, const D3DCOLORVALUE& matCol) -> D3DCOLORVALUE {
                if (colorVertex && hasDiffuse && srcMode == D3DMCS_COLOR1) {
                    return { float((vcol >> 16) & 0xff) / 255.f, float((vcol >> 8) & 0xff) / 255.f,
                             float(vcol & 0xff) / 255.f, float((vcol >> 24) & 0xff) / 255.f };
                }
                return matCol;
            };
            const D3DCOLORVALUE dCol = pickColor(diffSrc, mat.diffuse);
            const D3DCOLORVALUE aCol = pickColor(ambSrc, mat.ambient);
            const D3DCOLORVALUE eCol = pickColor(emisSrc, mat.emissive);
            const DWORD amb = lightMode == 0 ? ambientRs : 0u;   // [ui] hud_preview_light=1: no scene ambient
            float c[3] = {
                eCol.r + float((amb >> 16) & 0xff) / 255.f * aCol.r,
                eCol.g + float((amb >> 8) & 0xff) / 255.f * aCol.g,
                eCol.b + float(amb & 0xff) / 255.f * aCol.b
            };
            const float P[3] = {
                p[0] * world._11 + p[1] * world._21 + p[2] * world._31 + world._41,
                p[0] * world._12 + p[1] * world._22 + p[2] * world._32 + world._42,
                p[0] * world._13 + p[1] * world._23 + p[2] * world._33 + world._43
            };
            float N[3] = { 0.f, 0.f, -1.f };
            if (hasNormal) {
                const float* n = reinterpret_cast<const float*>(s + normalOff);
                N[0] = n[0] * world._11 + n[1] * world._21 + n[2] * world._31;
                N[1] = n[0] * world._12 + n[1] * world._22 + n[2] * world._32;
                N[2] = n[0] * world._13 + n[1] * world._23 + n[2] * world._33;
                const float nl = std::sqrt(N[0] * N[0] + N[1] * N[1] + N[2] * N[2]);
                if (nl > 1e-6f) { N[0] /= nl; N[1] /= nl; N[2] /= nl; }
            }
            if (lightCount > 0) {
                for (int k = 0; k < lightCount; ++k) {
                    const D3DLIGHT7& l = lights[k];
                    float L[3], att = 1.f, spot = 1.f;
                    if (l.dltType == D3DLIGHT_DIRECTIONAL) {
                        L[0] = -l.dvDirection.x; L[1] = -l.dvDirection.y; L[2] = -l.dvDirection.z;
                    } else {
                        L[0] = l.dvPosition.x - P[0]; L[1] = l.dvPosition.y - P[1]; L[2] = l.dvPosition.z - P[2];
                        const float dist = std::sqrt(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
                        if (l.dvRange > 0.f && dist > l.dvRange) continue;
                        const float attDen = l.dvAttenuation0 + l.dvAttenuation1 * dist + l.dvAttenuation2 * dist * dist;
                        att = attDen > 1e-6f ? 1.f / attDen : 1.f;
                        if (l.dltType == D3DLIGHT_SPOT && dist > 1e-6f) {
                            const float dl = std::sqrt(l.dvDirection.x * l.dvDirection.x + l.dvDirection.y * l.dvDirection.y + l.dvDirection.z * l.dvDirection.z);
                            const float rho = dl > 1e-6f ? -(L[0] * l.dvDirection.x + L[1] * l.dvDirection.y + L[2] * l.dvDirection.z) / (dist * dl) : 1.f;
                            const float cp = std::cos(l.dvPhi * .5f), ct = std::cos(l.dvTheta * .5f);
                            spot = rho <= cp ? 0.f : rho >= ct ? 1.f : std::pow((std::max)(0.f, (rho - cp) / (std::max)(1e-6f, ct - cp)), l.dvFalloff > 0.f ? l.dvFalloff : 1.f);
                        }
                    }
                    const float ll = std::sqrt(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
                    const float ndl = hasNormal ? (ll > 1e-6f ? (std::max)(0.f, (N[0] * L[0] + N[1] * L[1] + N[2] * L[2]) / ll) : 0.f) : 1.f;
                    const float lf = att * spot;
                    c[0] += lf * (l.dcvAmbient.r * aCol.r + ndl * l.dcvDiffuse.r * dCol.r);
                    c[1] += lf * (l.dcvAmbient.g * aCol.g + ndl * l.dcvDiffuse.g * dCol.g);
                    c[2] += lf * (l.dcvAmbient.b * aCol.b + ndl * l.dcvDiffuse.b * dCol.b);
                }
            } else {
                const float ndl = hasNormal ? (std::max)(0.f, N[1] * 0.6f - N[2] * 0.8f) : 1.f;
                const float shade = 0.45f + 0.55f * ndl;
                c[0] += dCol.r * shade; c[1] += dCol.g * shade; c[2] += dCol.b * shade;
                if (lightMode == 1) { c[0] += aCol.r; c[1] += aCol.g; c[2] += aCol.b; }   // [ui] hud_preview_light=1: white interface ambient
            }
            outDiffuse = (toByte(dCol.a) << 24) | (toByte(c[0]) << 16) | (toByte(c[1]) << 8) | toByte(c[2]);
        }
        for (int ch = 0; ch < 4; ++ch) {   // [ui] hud_preview_log
            const DWORD v = (outDiffuse >> (ch * 8)) & 0xff;
            outLo[ch] = (std::min)(outLo[ch], v); outHi[ch] = (std::max)(outHi[ch], v);
        }
        memcpy(o + 16, &outDiffuse, 4);
        DWORD dstOff = 20;
        if (hasSpecular) { memcpy(o + dstOff, s + specularOff, 4); dstOff += 4; }
        if (texBytes) memcpy(o + dstOff, s + texOff, texBytes);
    }
    buffer->Unlock();
    if (ui_remaster::hudPreviewLog && LogFile) {   // [ui] hud_preview_log (diagnostic)
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"hud-preview-draw\",\"camera\":%ld,\"count\":%lu,\"fvf\":\"%lx\",\"lighting\":%lu,\"light_mode\":%d,\"colorvertex\":%lu,\"src\":[%lu,%lu,%lu],"
            "\"mat_d\":[%.2f,%.2f,%.2f,%.2f],\"mat_a\":[%.2f,%.2f,%.2f],\"mat_e\":[%.2f,%.2f,%.2f],\"ambient\":\"%08lx\",\"lights\":%d,\"l0_d\":[%.2f,%.2f,%.2f],\"l0_a\":[%.2f,%.2f,%.2f],"
            "\"out_lo\":[%lu,%lu,%lu,%lu],\"out_hi\":[%lu,%lu,%lu,%lu],\"box\":[%.1f,%.1f,%.1f,%.1f],\"in_front\":%d,\"off\":[%.1f,%.1f]}\n",
            bw_capture::CameraFrameNow(), count, inFvf, lighting, lightMode, colorVertex, diffSrc, ambSrc, emisSrc,
            mat.diffuse.r, mat.diffuse.g, mat.diffuse.b, mat.diffuse.a, mat.ambient.r, mat.ambient.g, mat.ambient.b, mat.emissive.r, mat.emissive.g, mat.emissive.b,
            ambientRs, lightCount, lightCount ? lights[0].dcvDiffuse.r : 0.f, lightCount ? lights[0].dcvDiffuse.g : 0.f, lightCount ? lights[0].dcvDiffuse.b : 0.f,
            lightCount ? lights[0].dcvAmbient.r : 0.f, lightCount ? lights[0].dcvAmbient.g : 0.f, lightCount ? lights[0].dcvAmbient.b : 0.f,
            outLo[2], outLo[1], outLo[0], outLo[3], outHi[2], outHi[1], outHi[0], outHi[3], x0, y0, x1, y1, anyInFront ? 1 : 0, offX, offY);
        ReleaseSRWLockExclusive(&LogLock);
    }
    if (!anyInFront) { *result = D3D_OK; return true; }
    static thread_local std::vector<WORD> sortedIdx;
    const WORD* holdIdx = indices;
    if (type == D3DPT_TRIANGLELIST && indices && indexCount >= 6 && (indexCount % 3) == 0 && indexCount <= 12288) {
        const DWORD triCount = indexCount / 3;
        static thread_local std::vector<std::pair<float, DWORD>> order;
        order.resize(triCount);
        for (DWORD t = 0; t < triCount; ++t) {
            const WORD i0 = indices[t * 3 + 0], i1 = indices[t * 3 + 1], i2 = indices[t * 3 + 2];
            float zSum = 0.f;
            if (i0 < count) zSum += reinterpret_cast<const float*>(outVerts.data() + size_t(i0) * outStride)[2];
            if (i1 < count) zSum += reinterpret_cast<const float*>(outVerts.data() + size_t(i1) * outStride)[2];
            if (i2 < count) zSum += reinterpret_cast<const float*>(outVerts.data() + size_t(i2) * outStride)[2];
            order[t] = { zSum, t };
        }
        std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        sortedIdx.resize(indexCount);
        for (DWORD t = 0; t < triCount; ++t) {
            const DWORD srcT = order[t].second;
            sortedIdx[t * 3 + 0] = indices[srcT * 3 + 0];
            sortedIdx[t * 3 + 1] = indices[srcT * 3 + 1];
            sortedIdx[t * 3 + 2] = indices[srcT * 3 + 2];
        }
        holdIdx = sortedIdx.data();
    }
    if (ui_defer::Hold(device, type, outFvf, outVerts.data(), count, holdIdx, indexCount, flags, reinterpret_cast<uintptr_t>(caller))) {
        if (!ui_defer::held.empty()) {
            auto& h = ui_defer::held.back();
            h.hud3dPreview = true;
            ui_remaster::SetHeldRS(h.state, D3DRENDERSTATE_LIGHTING, FALSE);
            ui_remaster::SetHeldRS(h.state, D3DRENDERSTATE_FOGENABLE, FALSE);
            ui_remaster::SetHeldRS(h.state, D3DRENDERSTATE_ZENABLE, D3DZB_FALSE);
            ui_remaster::SetHeldRS(h.state, D3DRENDERSTATE_ZWRITEENABLE, FALSE);
            if (ui_remaster::HudPreviewOrthoNow()) MakeOrtho(h, vp);
        }
        const LONG total = InterlockedIncrement(&ui_defer::hud3dPreviewsHeld);
        const LONG vbN = InterlockedIncrement(&heldVb);
        if (LogFile && !InterlockedExchange(&loggedFirstVb, 1)) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"hud-3d-preview-fix\",\"frame\":%ld,\"path\":\"vb\",\"caller\":\"%p\",\"hud_3d_previews_held\":%ld,\"vb\":%ld,\"rhw\":%ld,\"off\":[%.1f,%.1f],\"box\":[%.1f,%.1f,%.1f,%.1f],\"count\":%lu,\"indices\":%lu}\n",
                Frames, caller, total, vbN, heldRhw, offX, offY, x0, y0, x1, y1, count, indexCount);
            fflush(LogFile);
            ReleaseSRWLockExclusive(&LogLock);
        }
        *result = D3D_OK;
        return true;
    }
    if (ui_remaster::toolbarAutohide) {
        const float cy = 0.5f * (y0 + y1);
        if (cy >= float(vp.dwHeight) * 0.84f && ui_remaster::toolbar_hide::UpdateAlpha(float(vp.dwWidth), float(vp.dwHeight)) <= 0.01f) {
            *result = D3D_OK;
            return true;
        }
    }
    DWORD lightingWas = TRUE, fogWas = FALSE;
    device->GetRenderState(D3DRENDERSTATE_LIGHTING, &lightingWas);
    device->GetRenderState(D3DRENDERSTATE_FOGENABLE, &fogWas);
    device->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    device->SetRenderState(D3DRENDERSTATE_FOGENABLE, FALSE);
    if (indices && indexCount)
        *result = reinterpret_cast<IndexedFn>(OriginalTable[26])(device, type, outFvf, outVerts.data(), count, const_cast<WORD*>(indices), indexCount, flags);
    else
        *result = reinterpret_cast<PrimitiveFn>(OriginalTable[25])(device, type, outFvf, outVerts.data(), count, flags);
    device->SetRenderState(D3DRENDERSTATE_FOGENABLE, fogWas);
    device->SetRenderState(D3DRENDERSTATE_LIGHTING, lightingWas);
    return true;
}
} // namespace hud_3d_preview
#include "LeashLog.inc"   // [leash] log_frames (18 Dec 2026, diagnostic)
static HRESULT STDMETHODCALLTYPE TracePrimitive(IDirect3DDevice7* device,D3DPRIMITIVETYPE type,DWORD fvf,void* vertices,DWORD count,DWORD flags) {
    leash_log::Draw(device,_ReturnAddress(),_AddressOfReturnAddress(),"primitive",fvf,vertices,count,nullptr,0);
    if(lit_survey::on && !bw_compare::Original()) lit_survey::Note(device,fvf,count,_ReturnAddress(),_AddressOfReturnAddress(),0,0);   // [effects] lit_survey
    if(bw_compare::Original()) {   // [dump] / [diag] hide_original also in original frames (diagnostic)
        if(DumpNow) { DumpPrimType=DWORD(type); DumpDraw(device,_ReturnAddress(),_AddressOfReturnAddress(),fvf,vertices,count,nullptr,0,0,"original-primitive"); }
        if(diag_hide::OriginalOn(_ReturnAddress(),_AddressOfReturnAddress())) return S_OK;
        return reinterpret_cast<PrimitiveFn>(OriginalTable[25])(device,type,fvf,vertices,count,flags);
    }
    if(rain_lines::Pending()) rain_lines::Flush(device);   // [weather] rain_lines batch
    perf_sections::Section perfHook(perf_sections::Hook);
    void* caller=_ReturnAddress();
    ShadowRoleNestedScope nestedShadowRole;
    native_terrain_owned_v1::NestedScope nestedTerrainRole;
    native_terrain_primary_v1::NestedScope nestedPrimaryRole;
    DumpPrimType=DWORD(type);
    DumpDraw(device,caller,_AddressOfReturnAddress(),fvf,vertices,count,nullptr,0,0,"primitive");
    { HRESULT hudRes = D3D_OK; if (hud_3d_preview::TryHoldRhw(device, type, fvf, vertices, count, nullptr, 0, flags, caller, &hudRes)) return hudRes; }
    black_factor::Scope blackFactor(device,caller,fvf,vertices,count,nullptr,0);   // [colour] black_factor
    interior_census::Note(device,"primitive",caller,fvf,vertices,count,nullptr,0);
    auto role=BeginRoleDraw(device,"primitive",type,fvf,count,0,flags,caller,vertices);
    InterlockedIncrement(&PrimitiveCalls); Sample(device,"primitive",type,fvf,vertices,count,0,caller);
#ifdef BW_WORLD_ADAPTER
    ConvertedDraw converted;
    ConversionCaller=caller;
    bool prepared;
    const bool hudButtonSprite = EnableOrthographicUi && ui_remaster::IsHudButtonSprite(device, fvf, _AddressOfReturnAddress(), caller);   // [ui] hud_button_ui
    if (hudButtonSprite) InterlockedIncrement(&ui_remaster::hudButtonDraws);
    { perf_sections::Section perfConvert(perf_sections::Convert); prepared=converted.Prepare(device,type,fvf,vertices,count,nullptr,0,hudButtonSprite); }
    if(prepared) {
        const DWORD dispatchedFvf=converted.OutputFvf(fvf);
        return DispatchRoleDraw(role,device,dispatchedFvf,converted.vertices.data(),converted.orthographicChoice?"ui":"world",[&]() {
            if(converted.orthographicChoice && ui_defer::Hold(device,type,dispatchedFvf,converted.vertices.data(),count,nullptr,0,flags,reinterpret_cast<uintptr_t>(caller))) {
                if (hudButtonSprite && !ui_defer::held.empty()) ui_defer::held.back().hudButton = true;
                return S_OK;
            }
            return reinterpret_cast<PrimitiveFn>(OriginalTable[25])(device,type,dispatchedFvf,converted.vertices.data(),count,flags);
        });
    }
#endif
    if((fvf&D3DFVF_POSITION_MASK)==D3DFVF_XYZRHW && !ui_defer::Active()) ui_order::seen=true;
    return DispatchRoleDraw(role,device,fvf,vertices,"passthrough",[&]() {
        if((fvf&D3DFVF_POSITION_MASK)==D3DFVF_XYZRHW && ui_defer::Hold(device,type,fvf,vertices,count,nullptr,0,flags,reinterpret_cast<uintptr_t>(caller))) return S_OK;
        return reinterpret_cast<PrimitiveFn>(OriginalTable[25])(device,type,fvf,vertices,count,flags);
    });
}
static HRESULT IndexedAtCaller(IDirect3DDevice7* device,D3DPRIMITIVETYPE type,DWORD fvf,void* vertices,DWORD count,WORD* indices,DWORD indexCount,DWORD flags,void* caller, const InlandTerrainDraw* inland, IDirect3DTexture9* inlandDonor, native_terrain_primary_v1::Context* primary) {
#ifdef BW_LABEL_TRACE
    const auto labelToken=label_trace_v1::Before(device,type,fvf,vertices,count,indices,indexCount,flags,caller);
#endif
#ifdef BW_LABEL_TRACE
    if (terrain_mesh::pending && caller == reinterpret_cast<void*>(0x0082f919) && !inland && !primary) {
        const unsigned submission = terrain_mesh::pending;
        terrain_mesh::pending = 0;
        bool meshDrawn;
        { perf_sections::Section perfMesh(perf_sections::Terrain); meshDrawn = terrain_mesh::Draw(device, submission, fvf, vertices, count, indices, indexCount); }
        if (DumpNow && LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"dump-mesh\",\"seq\":%ld,\"drawn\":%d,\"shore_indices\":%zu,\"why\":\"%s\",\"submission\":%u}\n", DumpSequence, meshDrawn ? 1 : 0, terrain_mesh::shoreIndices.size(), terrain_mesh::why, submission); ReleaseSRWLockExclusive(&LogLock); }
        if (!meshDrawn && diag_hide::On(1)) { label_trace_v1::After(labelToken, "world", S_OK); return S_OK; }
        if (meshDrawn) {
            // [mesh] inland_only=1: the shore cells' own triangles go on through
            // the pre-mesh path below.
            if (terrain_mesh::shoreIndices.empty() || diag_hide::On(2)) {
                label_trace_v1::After(labelToken, "world", S_OK);
                return S_OK;
            }
            indices = terrain_mesh::shoreIndices.data();
            indexCount = DWORD(terrain_mesh::shoreIndices.size());
            // [mesh] shore_fill=1: the game's vertices plus the filled cells'.
            if (terrain_mesh::shoreVertexCount) { vertices = terrain_mesh::shoreVertices.data(); count = terrain_mesh::shoreVertexCount; }
            terrain_mesh_pending_shore = true;
        }
    }
#endif
    struct ShoreFlagReset { ~ShoreFlagReset() { terrain_mesh_pending_shore = false; } } shoreFlagReset;
    perf_sections::Section perfRole(perf_sections::Role);
    auto role=BeginRoleDraw(device,"indexed",type,fvf,count,indexCount,flags,caller,vertices,indices);
    InterlockedIncrement(&IndexedCalls); Sample(device,"indexed",type,fvf,vertices,count,indexCount,caller,indices);
    perf_sections::Mark(perf_sections::MarkRoleBegin);
#ifdef BW_WORLD_ADAPTER
    // Inherited adapter condition; the original hook caller is passed unchanged.
    DWORD depthFunction=0,depthWrite=1;
    bool explicitOverlay=EnableOrthographicUi && caller==reinterpret_cast<void*>(0x0082a81b) &&
        SUCCEEDED(device_state_cache::GetRenderState(device,D3DRENDERSTATE_ZFUNC,&depthFunction)) &&
        SUCCEEDED(device_state_cache::GetRenderState(device,D3DRENDERSTATE_ZWRITEENABLE,&depthWrite)) &&
        depthFunction==D3DCMP_ALWAYS && !depthWrite;
    const ui_remaster::LabelMatch labelMatch = (!inland && !primary && !explicitOverlay)
        ? ui_remaster::label_rec::Classify(device, caller, type, fvf, vertices, count, indices, indexCount)
        : ui_remaster::LabelMatch{};
    if (labelMatch.groupId != 0) explicitOverlay = true;
    // [ui] hud_button_ui: a HUD button's 2D sprite is a screen overlay (held with the interface), not a world quad.
    const bool hudButtonSprite = EnableOrthographicUi && !explicitOverlay && !inland && !primary &&
        ui_remaster::IsHudButtonSprite(device, fvf, _AddressOfReturnAddress(), caller);
    if (hudButtonSprite) { explicitOverlay = true; InterlockedIncrement(&ui_remaster::hudButtonDraws); }
    perf_sections::Mark(perf_sections::MarkOverlay);
    // [objects] whole=1: a primitive-renderer draw submitted as the whole model (ObjectsWhole.inc).
    const int objectRouteSeen = objects_whole::route;
    if (objects_whole::route) {
        const int objectKind = objects_whole::route;
        objects_whole::route = 0;
        HRESULT objectResult = S_OK;
        bool objectDrawn=false;
        if (!inland && !primary) { perf_sections::Section perfObjects(perf_sections::Objects); objectDrawn=objects_whole::Draw(objectKind,device,type,fvf,vertices,count,indices,indexCount,flags,objectResult); }
        if (objectDrawn) {
#ifdef BW_LABEL_TRACE
            label_trace_v1::After(labelToken,"world",objectResult);
#endif
            return objectResult;
        }
    }
    perf_sections::Mark(perf_sections::MarkObjectsRoute);
    objects_whole::WatchOldPath(caller,count,objectRouteSeen);   // [objects] key_watch (diagnostic)
    ConvertedDraw converted;
    ConversionCaller=caller;
    converted.sea=SeaDrawActive;
    bool prepared;
    { perf_sections::Section perfConvert(perf_sections::Convert); prepared=converted.Prepare(device,type,fvf,vertices,count,indices,indexCount,explicitOverlay,inland); }
    if(prepared) {
        if(converted.sea) InterlockedIncrement(&sea_surface::draws);
        if(converted.orthographicChoice && !ui_defer::Active()) ui_order::seen=true;
        if (explicitOverlay && converted.orthographicChoice) {
            native_terrain_primary_v1::SubmitInlandBlock64AtSeam(device, InlandBlock64Seam::Orthographic);
            native_terrain_primary_v1::SubmitInlandBlock54AtSeam(device, InlandBlock64Seam::Orthographic);
        }
        const DWORD dispatchedFvf=converted.OutputFvf(fvf);
        const bool deferredAtlas = primary && primary->deferredAtlas;
        const bool block64Tail = inland && inland->tile->block == block64_atlas::Block &&
            converted.vertexCount == count + bw_canonical_inland_payload_v2::TailVertexCount;
        if (block64Tail) {
            if (deferredAtlas && !converted.orthographicChoice) {
                native_terrain_primary_v1::SubmitInlandTargetPacket(*primary, device, dispatchedFvf, 63u);
                native_terrain_primary_v1::SubmitInlandTargetPacket(*primary, device, dispatchedFvf, 62u);
            }
            if (!deferredAtlas || native_terrain_primary_v1::BeginInlandAtlas(*primary)) {
                InlandBlock64Scene.ordinaryPayloadOffered = true;
                RecordOrdinaryBlock64Payload(inland->pageMode, indexCount, nullptr);
            } else {
                converted.vertexCount = count;
                RecordOrdinaryBlock64Payload(inland->pageMode, indexCount, "atlas-scope-refused");
            }
        } else if (deferredAtlas && inland && inland->tile->block == 54u &&
                   converted.vertexCount == count + bw_canonical_inland_payload_v2::TailVertexCount &&
                   !native_terrain_primary_v1::BeginInlandAtlas(*primary)) {
            converted.vertexCount = count;
            RecordInlandPayload(*inland->tile, count, "atlas-scope-refused");
        } else if (deferredAtlas && !converted.orthographicChoice &&
                   primary->metadata.blockIndex == 53u) {
            // Block 53 has no standalone carrier. Preserve the native draw
            // unless the complete source tail was validated and sealed.
            const bool sealed = converted.vertexCount == count + bw_canonical_inland_payload_v2::TailVertexCount;
            const bool tagged = sealed && native_terrain_primary_v1::BeginInlandAtlas(*primary);
            if (!tagged) converted.vertexCount = count;
            using Event = native_terrain_primary_v1::Block63Event;
            native_terrain_primary_v1::LogBlock63Packet(tagged ? Event::OriginalTagged : Event::OriginalRefused,
                tagged ? "ordinary-atlas-tagged" : (sealed ? "ordinary-atlas-scope-refused" : "ordinary-atlas-tail-refused"), 53u);
        } else if (deferredAtlas && !converted.orthographicChoice &&
                   (primary->metadata.blockIndex == 63u || primary->metadata.blockIndex == 62u)) {
            // Ownership also identifies an unchanged original for dedupe when
            // the exact scalar tail is unavailable. Original indices never change.
            const bool tagged = native_terrain_primary_v1::BeginInlandAtlas(*primary);
            if (!tagged) converted.vertexCount = count;
            using Event = native_terrain_primary_v1::Block63Event;
            native_terrain_primary_v1::LogBlock63Packet(tagged ? Event::OriginalTagged : Event::OriginalRefused,
                tagged ? "ordinary-atlas-tagged" : "ordinary-atlas-scope-refused", primary->metadata.blockIndex);
        }
        perf_sections::Mark(perf_sections::MarkInland);
        const HRESULT labelResult=DispatchRoleDraw(role,device,dispatchedFvf,converted.vertices.data(),converted.orthographicChoice?"ui":"world",[&]() {
            if(converted.orthographicChoice && !converted.indicesFiltered &&
               ui_defer::Hold(device,type,dispatchedFvf,converted.vertices.data(),converted.vertexCount,indices,indexCount,flags,reinterpret_cast<uintptr_t>(caller))) {
                if (labelMatch.groupId != 0 && !ui_defer::held.empty()) ui_remaster::FinalizeHeldLabel(ui_defer::held.back(), labelMatch);
                if (hudButtonSprite && !ui_defer::held.empty()) ui_defer::held.back().hudButton = true;
                return S_OK;
            }
            if(converted.indicesFiltered) {
                if(converted.keptIndices.empty()) return S_OK;
                return reinterpret_cast<IndexedFn>(OriginalTable[26])(device,type,dispatchedFvf,converted.vertices.data(),converted.vertexCount,
                    converted.keptIndices.data(),DWORD(converted.keptIndices.size()),flags);
            }
            return reinterpret_cast<IndexedFn>(OriginalTable[26])(device,type,dispatchedFvf,converted.vertices.data(),converted.vertexCount,indices,indexCount,flags);
        });
        perf_sections::Mark(perf_sections::MarkDispatch);
#ifdef BW_LABEL_TRACE
        label_trace_v1::After(labelToken,converted.orthographicChoice?"ui":"world",labelResult);
#endif
        if (labelResult == S_OK && !converted.orthographicChoice && primary && primary->admitted &&
            IsInlandBlock64Scene(device)) {
            if (deferredAtlas && primary->metadata.blockIndex == block64_atlas::Block)
                native_terrain_primary_v1::CaptureInlandBlock54Donor(*primary);
        }
        if (labelResult == S_OK && !converted.orthographicChoice && inlandDonor &&
            IsInlandBlock64Scene(device) &&
            !InlandBlock64Scene.ordinary64 && !InlandBlock64Scene.attempted && !InlandBlock64Scene.donor) {
            ShadowOwnerGuard guard;
            InlandBlock64Scene.donor = block64_fallback::Capture(inlandDonor);
            if (InlandBlock64Scene.donor)
                InlandBlock64Scene.fog = native_terrain_primary_v1::CaptureInlandBlock64Fog();
        }
        perf_sections::Mark(perf_sections::MarkTail);
        return labelResult;
    }
#endif
    if (inland && inland->tile->block == block64_atlas::Block)
        RecordOrdinaryBlock64Payload(inland->pageMode, indexCount, "world-conversion-refused");
    if((fvf&D3DFVF_POSITION_MASK)==D3DFVF_XYZRHW && !ui_defer::Active()) ui_order::seen=true;   // a screen-space draw Remix takes as UI
    const HRESULT labelResult=DispatchRoleDraw(role,device,fvf,vertices,"passthrough",[&]() {
        if((fvf&D3DFVF_POSITION_MASK)==D3DFVF_XYZRHW && ui_defer::Hold(device,type,fvf,vertices,count,indices,indexCount,flags,reinterpret_cast<uintptr_t>(caller))) {
            if (labelMatch.groupId != 0 && !ui_defer::held.empty()) ui_remaster::FinalizeHeldLabel(ui_defer::held.back(), labelMatch);
            return S_OK;
        }
        return reinterpret_cast<IndexedFn>(OriginalTable[26])(device,type,fvf,vertices,count,indices,indexCount,flags);
    });
#ifdef BW_LABEL_TRACE
    label_trace_v1::After(labelToken,"passthrough",labelResult);
#endif
    return labelResult;
}
// The seabed mesh ([sea] seabed_mesh=1, with seabed_depth > 0). The game
// does not draw ground that lies wholly under its opaque sea, so a
// see-through sea showed nothing under most of the water. This mesh is the
// whole land's height field on a coarser grid ([sea] seabed_step world
// units), lowered like the drawn ground (terrain_heights::SeabedAt) and kept
// [sea] seabed_below under both the sea and the game's own ground, built once
// per land and drawn with each sea draw as a marked landscape draw (the
// renderer's general terrain material) with no texture and a sand vertex
// colour ([sea] seabed_colour, 0xRRGGBB) as the game colour.
namespace seabed_mesh {
static bool enabled = false;
static float step = 20.f, below = .3f;
static DWORD& colour = seabed_mesh_colour;
// [sea] seabed_fine=F (2, 4 or 8; default 1 = as before): base cells (10
// units) whose shallowest corner lies above -seabed_fine_depth are split F x F,
// with heights from a Catmull-Rom surface through the lowered ground and
// normals from its slope, so the shallows are smooth instead of 10-unit
// facets. Where a split cell meets an unsplit one, the shared edge keeps the
// unsplit cell's straight edge, so the mesh has no cracks.
static int fine = 1;
static float fineDepth = 15.f;
// [sea] seabed_smooth=N: N passes of a 3x3 binomial blur over the lowered
// ground before the Catmull-Rom surface (0 = none). The game's altitudes are
// whole bytes (0.67-unit steps), which a smoothly lit seabed showed as ribs
// along every shore.
static int smoothPasses = 0;
// [sea] seabed_min_depth=D (8 Dec 2026; world units, 0 = off, old): the smoothed sea floor at every water node
// (ground drawn at sea level: altitude below 4, or no block) lies at least D under the sea. The blur mixes the
// land's own heights into the floor, so water beside tall ground (a channel between cliffs, a pool at a cliff
// foot) came out above the sea and was held at -seabed_below: a flat floor 0.05 under the water, which the
// renderer's clear shallows showed as a pale dry sand shelf with straight edges where the clamp ended (Land 3's
// cliff channels; 2001 draws its opaque sea there). Land nodes and the slope up to them keep the blur.
// seabed_min_depth_at=F-T:D,... (diagnostic): over capture camera frames F..T the value is D (same-run comparisons).
static float minDepth = 0.f, minDepthSet = 0.f;
static bool clampedNormals = false;   // [sea] seabed_clamped_normals=1 (default 0): normals from clamped height
static LONG minDepthFrom[16] = {}, minDepthTo[16] = {}; static float minDepthValue[16] = {}; static int minDepthCount = 0;
static LONG smoothVersion = 0;
static std::vector<float> smoothed;   // lowered ground, blurred (Side x Side), when smoothPasses > 0
struct Vertex { float x, y, z, nx, ny, nz; DWORD diffuse; float u, v; };
static const DWORD Fvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1;
// [sea] horizon=R: the ring between the square of half-size r round (cx, cz) and the
// square of half-size R, at height y, as the 8 outer cells of a 3x3 grid whose inner
// corners are the square's own corners (no T-junction with what is drawn inside).
// period > 0: world-planar UVs (x, z) / period, else 0.
static void DrawHorizonRing(IDirect3DDevice7* d, float cx, float cz, float r, float y, DWORD diffuse, float period) {
    const float R = sea_surface::horizon;
    if (!(R > r)) return;
    const LONG camera = bw_capture::CameraFrameNow();
    for (int k = 0; k < sea_surface::horizonOffCount; ++k)
        if (camera >= sea_surface::horizonOffFrom[k] && camera <= sea_surface::horizonOffTo[k]) return;
    const float e[4] = {-R, -r, r, R};
    Vertex v[16];
    for (int j = 0; j < 4; ++j) for (int i = 0; i < 4; ++i) {
        const float x = cx + e[i], z = cz + e[j];
        v[j * 4 + i] = {x, y, z, 0, 1, 0, diffuse, period > 0 ? x / period : 0.f, period > 0 ? z / period : 0.f};
    }
    WORD ix[48]; int n = 0;
    for (int j = 0; j < 3; ++j) for (int i = 0; i < 3; ++i) {
        if (i == 1 && j == 1) continue;
        const WORD a = WORD(j * 4 + i), b = WORD(a + 1), c = WORD(a + 4), dd = WORD(c + 1);
        const WORD q[6] = {a, c, b, b, c, dd};
        for (WORD w : q) ix[n++] = w;
    }
    reinterpret_cast<IndexedFn>(OriginalTable[26])(d, D3DPT_TRIANGLELIST, Fvf, v, 16, ix, DWORD(n), 0);
}
static std::vector<std::vector<Vertex>> vertices;
static std::vector<std::vector<WORD>> indices;
static LONG builtCount = -2, builtVersion = 0, seabedBuildSeq = 0;
// [sea] static_buffers=1 (18 Nov 2026): the seabed and sea-grid chunks, which only
// change with the sea-floor version, are held in vertex buffers made once and drawn
// with DrawIndexedPrimitiveVB, instead of copying every vertex through the wrapper
// and the Remix bridge each frame. 0 = user-memory draws (old).
static bool staticBuffers = false;
struct ChunkBuffers {
    std::vector<IDirect3DVertexBuffer7*> buffers;
    IDirect3DDevice7* ownerDevice = nullptr;
    const void* source = nullptr; size_t chunks = 0; LONG version = -3;
    void Release() { for (auto* b : buffers) if (b) b->Release(); buffers.clear(); ownerDevice = nullptr; source = nullptr; chunks = 0; version = -3; }
};
static ChunkBuffers seabedBuffers, seaBuffers;
// [sea] merge=1 (22 Nov 2026): the seabed's and the sea grid's chunks (607 + 260 on Land 1, every one
// a draw each frame, ~8 us of Remix's submission thread apiece, which is the frame limiter:
// docs/PERF_THREADING_ANALYSIS_20261121.md) are joined, in build order, into as few meshes as the
// 16-bit indices allow (<= 65,535 vertices each): a handful of draws, the same geometry. 0 = one
// draw per chunk (old).
static bool merge = false;
static void Merge(std::vector<std::vector<Vertex>>& v, std::vector<std::vector<WORD>>& ix) {
    std::vector<std::vector<Vertex>> mv; std::vector<std::vector<WORD>> mi;
    for (size_t k = 0; k < v.size(); ++k) {
        if (v[k].empty() || ix[k].empty()) continue;
        if (mv.empty() || mv.back().size() + v[k].size() > 65535) { mv.emplace_back(); mi.emplace_back(); }
        const WORD base = WORD(mv.back().size());
        mv.back().insert(mv.back().end(), v[k].begin(), v[k].end());
        for (WORD i : ix[k]) mi.back().push_back(WORD(base + i));
    }
    v.swap(mv); ix.swap(mi);
}
static volatile LONG bufferFailures = 0;
static void LogVbFailure(const char* stage, size_t chunk, size_t verts, HRESULT hr) {
    if (!LogFile) return;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"sea-static-vb-fail\",\"frame\":%ld,\"stage\":\"%s\",\"chunk\":%zu,\"verts\":%zu,\"hr\":\"0x%08lx\",\"failures\":%ld}\n",
        Frames, stage, chunk, verts, static_cast<unsigned long>(hr), bufferFailures);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
// Makes (once per version) and draws one buffer per chunk; false = draw from user memory instead.
static bool DrawChunks(IDirect3DDevice7* d, ChunkBuffers& cb, const std::vector<std::vector<Vertex>>& v, const std::vector<std::vector<WORD>>& ix, LONG version) {
    if (!staticBuffers || bufferFailures > 4) return false;
    if (cb.ownerDevice != d || cb.version != version || cb.chunks != v.size() || cb.source != v.data()) {
        cb.Release();
        IDirect3D7* d3d = nullptr;
        HRESULT hr = d->GetDirect3D(&d3d);
        if (FAILED(hr) || !d3d) { InterlockedIncrement(&bufferFailures); LogVbFailure("GetDirect3D", 0, 0, hr); return false; }
        size_t totalVerts = 0;
        for (size_t k = 0; k < v.size(); ++k) {
            IDirect3DVertexBuffer7* b = nullptr;
            D3DVERTEXBUFFERDESC desc = {}; desc.dwSize = sizeof(desc); desc.dwCaps = D3DVBCAPS_WRITEONLY; desc.dwFVF = Fvf;
            desc.dwNumVertices = DWORD((std::max)(v[k].size(), size_t(1)));
            void* data = nullptr; DWORD size = 0;
            hr = d3d->CreateVertexBuffer(&desc, &b, 0);
            if (FAILED(hr) || !b) {
                if (b) b->Release();
                d3d->Release(); cb.Release(); InterlockedIncrement(&bufferFailures); LogVbFailure("CreateVertexBuffer", k, v[k].size(), hr); return false;
            }
            hr = b->Lock(DDLOCK_WAIT | DDLOCK_WRITEONLY, &data, &size);
            if (FAILED(hr) || !data) {
                b->Release(); d3d->Release(); cb.Release(); InterlockedIncrement(&bufferFailures); LogVbFailure("Lock", k, v[k].size(), hr); return false;
            }
            memcpy(data, v[k].data(), v[k].size() * sizeof(Vertex));
            b->Unlock();
            totalVerts += v[k].size();
            cb.buffers.push_back(b);
        }
        d3d->Release();
        cb.ownerDevice = d; cb.version = version; cb.chunks = v.size(); cb.source = v.data();
        if (LogFile) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"sea-static-vb\",\"frame\":%ld,\"chunks\":%zu,\"vertices\":%zu,\"version\":%ld}\n",
                Frames, v.size(), totalVerts, version);
            fflush(LogFile);
            ReleaseSRWLockExclusive(&LogLock);
        }
    }
    for (size_t k = 0; k < v.size(); ++k) {
        if (!v[k].empty() && !ix[k].empty()) {
            const HRESULT hr = reinterpret_cast<IndexedVbFn>(OriginalTable[32])(d, D3DPT_TRIANGLELIST, cb.buffers[k], 0, DWORD(v[k].size()),
                const_cast<WORD*>(ix[k].data()), DWORD(ix[k].size()), 0);
            if (FAILED(hr)) {
                cb.Release();
                InterlockedIncrement(&bufferFailures);
                LogVbFailure("DrawIndexedPrimitiveVB", k, v[k].size(), hr);
                return false;
            }
        }
    }
    return true;
}
static DWORD builtFirst = 0;
static volatile LONG draws = 0;
// Lowered ground at a grid point (missing blocks are open sea at altitude 0).
static float RawGroundAt(int gx, int gz) {
    using namespace terrain_heights;
    gx = (std::max)(0, (std::min)(Side - 1, gx)); gz = (std::max)(0, (std::min)(Side - 1, gz));
    const float raw = At(gx, gz);
    return (std::isfinite(raw) ? raw : 0.f) - SeabedAt(gx, gz);
}
static float GroundAt(int gx, int gz) {
    using namespace terrain_heights;
    if (smoothed.empty()) return RawGroundAt(gx, gz);
    gx = (std::max)(0, (std::min)(Side - 1, gx)); gz = (std::max)(0, (std::min)(Side - 1, gz));
    return smoothed[size_t(gz) * Side + gx];
}
static void BuildSmoothed() {
    using namespace terrain_heights;
    smoothed.clear();
    if (smoothPasses <= 0 && !(minDepth > 0)) return;
    std::vector<float> a(size_t(Side) * Side), b(a.size());
    for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x) a[size_t(z) * Side + x] = RawGroundAt(x, z);
    auto at = [&](const std::vector<float>& v, int x, int z) {
        x = (std::max)(0, (std::min)(Side - 1, x)); z = (std::max)(0, (std::min)(Side - 1, z));
        return v[size_t(z) * Side + x];
    };
    for (int pass = 0; pass < (std::min)(smoothPasses, 8); ++pass) {
        for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x)
            b[size_t(z) * Side + x] = .25f * at(a, x - 1, z) + .5f * at(a, x, z) + .25f * at(a, x + 1, z);
        for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x)
            a[size_t(z) * Side + x] = .25f * at(b, x, z - 1) + .5f * at(b, x, z) + .25f * at(b, x, z + 1);
    }
    if (minDepth > 0) {
        for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x) {
            const float h = At(x, z);
            if (!std::isfinite(h) || h < seabedShore) { float& v = a[size_t(z) * Side + x]; v = (std::min)(v, -minDepth); }
        }
    }
    smoothed.swap(a);
}
// seabed_min_depth_at: the value for this capture camera frame; on a change the floor and the sea grid are rebuilt.
static void MinDepthTick() {
    if (!minDepthCount) return;
    const LONG camera = bw_capture::CameraFrameNow();
    float now = minDepthSet;
    for (int k = 0; k < minDepthCount; ++k) if (camera >= minDepthFrom[k] && camera <= minDepthTo[k]) now = minDepthValue[k];
    if (now == minDepth) return;
    minDepth = now; ++smoothVersion;   // Build and BuildSeaGrid compare it with the version they were built at
    if (LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"seabed-min-depth\",\"frame\":%ld,\"camera\":%ld,\"seabed_min_depth\":%.2f}\n", Frames, camera, minDepth); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock); }
}
// The smoothed field once per sea-floor version; the terrain mesh reads it too
// (terrain_mesh::H below altitude 4), possibly before the seabed mesh is built.
static void EnsureSmoothed() {
    static LONG count = -3, version = -1; static DWORD first = 0;
    if (count == terrain_heights::seabedCount && first == terrain_heights::seabedFirst && version == smoothVersion) return;
    BuildSmoothed();
    count = terrain_heights::seabedCount; first = terrain_heights::seabedFirst; version = smoothVersion;
}
// Catmull-Rom surface through GroundAt, in grid coordinates (exact at grid points).
static float Smooth(float fx, float fz) {
    const int x0 = int(std::floor(fx)), z0 = int(std::floor(fz));
    const float tx = fx - x0, tz = fz - z0;
    if (tx == 0.f && tz == 0.f) return GroundAt(x0, z0);
    auto w = [](float t, float k[4]) {
        const float t2 = t * t, t3 = t2 * t;
        k[0] = -.5f * t3 + t2 - .5f * t; k[1] = 1.5f * t3 - 2.5f * t2 + 1.f;
        k[2] = -1.5f * t3 + 2.f * t2 + .5f * t; k[3] = .5f * t3 - .5f * t2;
    };
    float wx[4], wz[4];
    w(tx, wx); w(tz, wz);
    float sum = 0;
    for (int j = 0; j < 4; ++j) for (int i = 0; i < 4; ++i) sum += wx[i] * wz[j] * GroundAt(x0 - 1 + i, z0 - 1 + j);
    return sum;
}
// Whether the seabed mesh has base cell (i, j) on the 10-unit grid, by the
// same rule as Build (terrain_mesh shore_fill leaves such cells to it).
static bool CoversCell(int i, int j) {
    using namespace terrain_heights;
    if (!enabled || !(seabedDepth > 0)) return false;
    if (seabedCount < 0) return true;   // not built yet: leave the cell (no fill on a floor that is not there)
    const int F = fine == 2 || fine == 4 || fine == 8 ? fine : 1;
    if (F == 1 && int(std::lround(step / Cell)) > 1) return false;   // coarse seabed cells: not cell-exact
    if (i < 0 || j < 0 || i + 1 >= Side || j + 1 >= Side) return true;
    auto raw = [&](int x, int z) { const float h = At(x, z); return std::isfinite(h) ? h : 0.f; };
    if (terrain_mesh::enabled && !terrain_mesh::inlandOnly) return true;
    return (std::min)((std::min)(raw(i, j), raw(i + 1, j)), (std::min)(raw(i, j + 1), raw(i + 1, j + 1))) < seabedShore;
}
static void Build() {
    using namespace terrain_heights;
    MinDepthTick();
    static LONG builtFieldVersion = 0;   // [mesh] shore_land_max_at: the vertex alpha carries the shore field
    if (builtCount == seabedCount && builtFirst == seabedFirst && builtVersion == smoothVersion && builtFieldVersion == terrain_mesh::fieldVersion) return;
    builtFieldVersion = terrain_mesh::fieldVersion;
    vertices.clear(); indices.clear();
    if (terrain_mesh::enabled) terrain_mesh::FillFlags();
    EnsureSmoothed();
    const int F = fine == 2 || fine == 4 || fine == 8 ? fine : 1;
    const int stride = F > 1 ? 1 : (std::max)(1, int(std::lround(step / Cell)));
    const int n = (Side - 1) / stride + 1;
    auto ground = [&](int i, int j, float& y) {
        const int gx = i * stride, gz = j * stride;
        if (gx < 0 || gz < 0 || gx >= Side || gz >= Side) return false;
        y = (std::min)(GroundAt(gx, gz) - below, -below);
        return true;
    };
    auto raw = [&](int i, int j) { const float h = At(i * stride, j * stride); return std::isfinite(h) ? h : 0.f; };
    // Subdivision of each base cell: 0 = not drawn, else 1 or F.
    std::vector<unsigned char> sub(size_t(n) * n, 0);
    for (int j = 0; j + 1 < n; ++j) for (int i = 0; i + 1 < n; ++i) {
        float y00, y10, y01, y11;
        if (!ground(i, j, y00) || !ground(i + 1, j, y10) || !ground(i, j + 1, y01) || !ground(i + 1, j + 1, y11)) continue;
        // Only cells that may hold water: some corner of the game's ground
        // below the shore height. Dry land keeps the game's own ground alone.
        // With the terrain mesh on, its ground is under the renderer's shallows
        // cut wherever a corner is below altitude 4 (terrain_mesh::H), so the
        // seabed must be there too, or the deep floor shows through as dark specks.
        if (terrain_mesh::enabled && !terrain_mesh::inlandOnly
                ? (std::min)((std::min)(terrain_mesh::Alt(i * stride, j * stride), terrain_mesh::Alt((i + 1) * stride, j * stride)),
                    (std::min)(terrain_mesh::Alt(i * stride, (j + 1) * stride), terrain_mesh::Alt((i + 1) * stride, (j + 1) * stride))) >= 4
                : (std::min)((std::min)(raw(i, j), raw(i + 1, j)), (std::min)(raw(i, j + 1), raw(i + 1, j + 1))) >= seabedShore) continue;
        const float top = (std::max)((std::max)(y00, y10), (std::max)(y01, y11));
        // Wholly at the full depth: the sea's deep floor (floor_depth) is there.
        if (sea_surface::floorDepth > 0 && top < -(seabedDepth - .5f)) continue;
        sub[size_t(j) * n + i] = (unsigned char)(F > 1 && top > -fineDepth ? F : 1);
    }
    auto subAt = [&](int i, int j) -> int { return i < 0 || j < 0 || i + 1 >= n || j + 1 >= n ? 0 : sub[size_t(j) * n + i]; };
    // Height of fine vertex (X, Z) (F fine units per base cell) of split cell
    // (i, j). Only split cells have vertices off the base corners. On an edge
    // shared with an unsplit cell the height is linear between the corners.
    auto height = [&](int i, int j, int X, int Z) {
        const int lx = X - i * F, lz = Z - j * F;
        const float gs = float(stride);
        const bool edgeX = lx == 0 || lx == F, edgeZ = lz == 0 || lz == F;
        float h;
        if (edgeX && !edgeZ && subAt(i + (lx == 0 ? -1 : 1), j) == 1) {
            const float a = GroundAt((i + lx / F) * stride, j * stride), b = GroundAt((i + lx / F) * stride, (j + 1) * stride);
            h = a + (b - a) * float(lz) / F;
        } else if (edgeZ && !edgeX && subAt(i, j + (lz == 0 ? -1 : 1)) == 1) {
            const float a = GroundAt(i * stride, (j + lz / F) * stride), b = GroundAt((i + 1) * stride, (j + lz / F) * stride);
            h = a + (b - a) * float(lx) / F;
        } else h = Smooth((float(i) + float(lx) / F) * gs, (float(j) + float(lz) / F) * gs);
        return (std::min)(h - below, -below);
    };
    const int tile = (std::max)(4, 32 / F);
    for (int tj = 0; tj < n - 1; tj += tile) for (int ti = 0; ti < n - 1; ti += tile) {
        std::vector<Vertex> v; std::vector<WORD> ix;
        const int side = tile * F + 1;
        std::vector<int> map(size_t(side) * side, -1);
        auto vertex = [&](int i, int j, int X, int Z) -> int {
            int& slot = map[size_t(Z - tj * F) * side + (X - ti * F)];
            if (slot >= 0) return slot;
            const float y = height(i, j, X, Z);
            const float gx = float(X) / F * stride, gz = float(Z) / F * stride;
            // Normal from the smooth surface (or clamped smooth surface when [sea] seabed_clamped_normals=1).
            const float e = .25f;
            auto sampleH = [&](float fx, float fz) {
                const float sh = Smooth(fx, fz);
                return clampedNormals ? (std::min)(sh - below, -below) : sh;
            };
            const float sx = (sampleH(gx + e, gz) - sampleH(gx - e, gz)) / (2 * e * Cell);
            const float sz = (sampleH(gx, gz + e) - sampleH(gx, gz - e)) / (2 * e * Cell);
            const float len = std::sqrt(sx * sx + 1 + sz * sz);
            const float x = gx * Cell, z = gz * Cell;
            v.push_back({x, y, z, -sx / len, 1 / len, -sz / len, terrain_mesh::FieldOn() ? (colour & 0x00ffffffu) | (DWORD(terrain_mesh::FieldAlpha(x, z, false)) << 24) : colour, x / 10.f, z / 10.f});
            return slot = int(v.size() - 1);
        };
        for (int j = tj; j < (std::min)(tj + tile, n - 1); ++j) for (int i = ti; i < (std::min)(ti + tile, n - 1); ++i) {
            const int s = subAt(i, j);
            if (!s) continue;
            const int r = F / s;   // fine units per sub-cell
            for (int b = 0; b < s; ++b) for (int a = 0; a < s; ++a) {
                const int X = i * F + a * r, Z = j * F + b * r;
                const int p00 = vertex(i, j, X, Z), p10 = vertex(i, j, X + r, Z), p01 = vertex(i, j, X, Z + r), p11 = vertex(i, j, X + r, Z + r);
                // Clockwise seen from above (the game's landscape winding).
                ix.insert(ix.end(), {WORD(p00), WORD(p01), WORD(p10), WORD(p10), WORD(p01), WORD(p11)});
            }
        }
        if (!ix.empty()) { vertices.push_back(std::move(v)); indices.push_back(std::move(ix)); }
    }
    if (merge) Merge(vertices, indices);
    builtCount = seabedCount; builtFirst = seabedFirst; builtVersion = smoothVersion; ++seabedBuildSeq;
    if (LogFile) {
        size_t nv = 0, nt = 0;
        for (size_t k = 0; k < vertices.size(); ++k) { nv += vertices[k].size(); nt += indices[k].size() / 3; }
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"seabed-mesh\",\"frame\":%ld,\"chunks\":%zu,\"vertices\":%zu,\"triangles\":%zu,\"step\":%.1f,\"fine\":%d,\"clamped_normals\":%d}\n",
            Frames, vertices.size(), nv, nt, step, F, clampedNormals ? 1 : 0);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
}
static void Draw(IDirect3DDevice7* d) {
    if (!enabled || !(terrain_heights::seabedDepth > 0) || terrain_heights::seabedCount < 0 || diag_hide::On(8)) return;
    Build();
    if (vertices.empty() && !(sea_surface::floorDepth > 0)) return;
    const CpuCamera cpu = CpuCamera::Read();
    if (!cpu.valid) return;
    D3DMATRIX world, view, projection;
    DWORD lighting = 0, factor = 0, blend = 0, test = 0, zwrite = 0, zfunc = 0, colorOp = 0, colorArg = 0, alphaOp = 0, alphaArg = 0, cull = 0;
    IDirectDrawSurface7* texture = nullptr;
    if (FAILED(d->GetTransform(D3DTRANSFORMSTATE_WORLD, &world)) || FAILED(d->GetTransform(D3DTRANSFORMSTATE_VIEW, &view)) ||
        FAILED(d->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &projection))) return;
    d->GetRenderState(D3DRENDERSTATE_LIGHTING, &lighting); d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &factor);
    d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend); d->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &test);
    d->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zwrite); d->GetRenderState(D3DRENDERSTATE_ZFUNC, &zfunc);
    d->GetRenderState(D3DRENDERSTATE_CULLMODE, &cull);
    d->GetTextureStageState(0, D3DTSS_COLOROP, &colorOp); d->GetTextureStageState(0, D3DTSS_COLORARG1, &colorArg);
    d->GetTextureStageState(0, D3DTSS_ALPHAOP, &alphaOp); d->GetTextureStageState(0, D3DTSS_ALPHAARG1, &alphaArg);
    d->GetTexture(0, &texture);
    D3DMATRIX identity = {}; identity._11 = identity._22 = identity._33 = identity._44 = 1;
    D3DMATRIX cpuView = cpu.View(), cpuProjection = cpu.Projection();
    d->SetTransform(D3DTRANSFORMSTATE_WORLD, &identity);
    d->SetTransform(D3DTRANSFORMSTATE_VIEW, &cpuView);
    reinterpret_cast<TransformFn>(OriginalTable[11])(d, D3DTRANSFORMSTATE_PROJECTION, &cpuProjection);
    d->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, sea_surface::GroundMark());
    d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
    d->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    d->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
    d->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    d->SetTexture(0, nullptr);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    if (!DrawChunks(d, seabedBuffers, vertices, indices, seabedBuildSeq))
    for (size_t k = 0; k < vertices.size(); ++k)
        reinterpret_cast<IndexedFn>(OriginalTable[26])(d, D3DPT_TRIANGLELIST, Fvf, vertices[k].data(), DWORD(vertices[k].size()),
            indices[k].data(), DWORD(indices[k].size()), 0);
    // The deep floor ([sea] floor_depth): one plane round the camera, so every
    // ray through the water meets ground (a copy of the game's sea strip only
    // covered the screen rows the game drew, and rays bent by refraction near
    // the camera left it).
    if (sea_surface::floorDepth > 0) {
        const float r = 40000.f, y = sea_surface::level - sea_surface::floorDepth;
        const float cx = -(cpu.t[0] * cpu.inv[0] + cpu.t[1] * cpu.inv[3] + cpu.t[2] * cpu.inv[6]);
        const float cz = -(cpu.t[0] * cpu.inv[2] + cpu.t[1] * cpu.inv[5] + cpu.t[2] * cpu.inv[8]);
        Vertex q[4] = {
            {cx - r, y, cz - r, 0, 1, 0, colour, 0, 0}, {cx + r, y, cz - r, 0, 1, 0, colour, 1, 0},
            {cx - r, y, cz + r, 0, 1, 0, colour, 0, 1}, {cx + r, y, cz + r, 0, 1, 0, colour, 1, 1} };
        WORD qi[6] = {0, 2, 1, 1, 2, 3};
        reinterpret_cast<IndexedFn>(OriginalTable[26])(d, D3DPT_TRIANGLELIST, Fvf, q, 4, qi, 6, 0);
        DrawHorizonRing(d, cx, cz, r, y, colour, 0.f);
    }
    InterlockedIncrement(&draws);
    d->SetTexture(0, texture);
    if (texture) texture->Release();
    d->SetTextureStageState(0, D3DTSS_COLOROP, colorOp); d->SetTextureStageState(0, D3DTSS_COLORARG1, colorArg);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, alphaOp); d->SetTextureStageState(0, D3DTSS_ALPHAARG1, alphaArg);
    d->SetRenderState(D3DRENDERSTATE_CULLMODE, cull);
    d->SetRenderState(D3DRENDERSTATE_ZFUNC, zfunc); d->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, zwrite);
    d->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, test); d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, blend);
    d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, factor); d->SetRenderState(D3DRENDERSTATE_LIGHTING, lighting);
    d->SetTransform(D3DTRANSFORMSTATE_WORLD, &world); d->SetTransform(D3DTRANSFORMSTATE_VIEW, &view);
    reinterpret_cast<TransformFn>(OriginalTable[11])(d, D3DTRANSFORMSTATE_PROJECTION, &projection);
}
// [sea] depth_colour=1: the island part of the sea plane, built once per
// sea-floor version (see sea_surface::depthColour).
static std::vector<std::vector<Vertex>> seaVertices;
static std::vector<std::vector<WORD>> seaIndices;
static LONG seaCount = -2, seaVersion = 0, seaBuildSeq = 0;
static DWORD seaFirst = 0;
// [sea] lake_depth=D (22 Nov 2026): water not connected to the open sea (grid points under the
// sea plane enclosed by land: the Land 1 lake at about 2170,3110, altitude down to 1) is given at
// least this depth in the depth colour, so the renderer shades it as deep water instead of clear
// shallows over the seabed's sand (the lake read muddy brown). 0 = depth as everywhere (old).
static float lakeDepth = 0.f;
// [sea] depth_blur=N (22 Nov 2026): the water depth carried in the sea grid's vertex colour is
// blurred N times (3x3 binomial, after clamping to 0..32) before it is written. The grid's
// triangles interpolate it linearly, and its slope changed at every 10-unit cell edge and
// diagonal; the renderer's calm-shallows wave model follows it, so at night, lit only by the
// moon's glints, the water showed a fine diagonal cross-hatch. 0 = unblurred (old).
static int depthBlur = 0;
static std::vector<float> depthField;
static void BuildDepthField(float y) {
    using namespace terrain_heights;
    depthField.assign(size_t(Side) * Side, 0.f);
    for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x)
        depthField[size_t(z) * Side + x] = (std::min)(32.f, (std::max)(0.f, y - GroundAt(x, z)));
    std::vector<float> b(depthField.size());
    auto at = [&](const std::vector<float>& v, int x, int z) {
        x = (std::max)(0, (std::min)(Side - 1, x)); z = (std::max)(0, (std::min)(Side - 1, z));
        return v[size_t(z) * Side + x];
    };
    for (int pass = 0; pass < (std::min)(depthBlur, 16); ++pass) {
        for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x)
            b[size_t(z) * Side + x] = .25f * at(depthField, x - 1, z) + .5f * at(depthField, x, z) + .25f * at(depthField, x + 1, z);
        for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x)
            depthField[size_t(z) * Side + x] = .25f * at(b, x, z - 1) + .5f * at(b, x, z) + .25f * at(b, x, z + 1);
    }
}
static std::vector<unsigned char> lake;   // Side x Side: 1 = enclosed water
static void BuildLakes(float y) {
    using namespace terrain_heights;
    lake.assign(size_t(Side) * Side, 0);
    if (!(lakeDepth > 0)) return;
    std::vector<unsigned char> sea(size_t(Side) * Side, 0);
    std::vector<int> stack;
    auto wet = [&](int x, int z) { return GroundAt(x, z) < y; };
    for (int k = 0; k < Side; ++k) for (int e = 0; e < 4; ++e) {
        const int x = e == 0 ? k : e == 1 ? k : e == 2 ? 0 : Side - 1, z = e == 0 ? 0 : e == 1 ? Side - 1 : k;
        if (wet(x, z) && !sea[size_t(z) * Side + x]) { sea[size_t(z) * Side + x] = 1; stack.push_back(z * Side + x); }
    }
    while (!stack.empty()) {
        const int p = stack.back(); stack.pop_back();
        const int x = p % Side, z = p / Side;
        const int nb[4][2] = {{x + 1, z}, {x - 1, z}, {x, z + 1}, {x, z - 1}};
        for (auto& q : nb) {
            if (q[0] < 0 || q[1] < 0 || q[0] >= Side || q[1] >= Side) continue;
            const size_t i = size_t(q[1]) * Side + q[0];
            if (!sea[i] && wet(q[0], q[1])) { sea[i] = 1; stack.push_back(q[1] * Side + q[0]); }
        }
    }
    size_t n = 0;
    for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x) {
        const size_t i = size_t(z) * Side + x;
        if (wet(x, z) && !sea[i]) { lake[i] = 1; ++n; }
    }
    // The rim (dry points next to a lake point) too, so the colour does not ramp across the lake's edge cells.
    std::vector<unsigned char> grown = lake;
    for (int z = 1; z + 1 < Side; ++z) for (int x = 1; x + 1 < Side; ++x)
        if (lake[size_t(z) * Side + x]) for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) grown[size_t(z + dz) * Side + x + dx] = 1;
    lake.swap(grown);
    if (LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"lakes\",\"frame\":%ld,\"points\":%zu}\n", Frames, n); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock); }
}
static void BuildSeaGrid(float period) {
    using namespace terrain_heights;
    MinDepthTick();
    if (seaCount == seabedCount && seaFirst == seabedFirst && seaVersion == smoothVersion) return;
    EnsureSmoothed();
    seaVertices.clear(); seaIndices.clear();
    const int chunk = 32, cells = Side - 1;
    const float y = sea_surface::level;
    BuildLakes(y);
    if (depthBlur > 0) BuildDepthField(y); else depthField.clear();
    auto vertex = [&](int gx, int gz, float depth) {
        if (!lake.empty() && gx >= 0 && gz >= 0 && gx < Side && gz < Side && lake[size_t(gz) * Side + gx]) depth = (std::max)(depth, lakeDepth);
        const float x = gx * Cell, z = gz * Cell;
        const float t = (std::min)(1.f, (std::max)(0.f, depth / 32.f));
        const DWORD red = DWORD(t * 255.f + .5f);
        return Vertex{x, y, z, 0, 1, 0, 0xff00ffffu | (red << 16), x / period, z / period};
    };
    for (int cz = 0; cz < cells; cz += chunk) for (int cx = 0; cx < cells; cx += chunk) {
        const int n = (std::min)(chunk, cells - cx), m = (std::min)(chunk, cells - cz);
        std::vector<float> depth(size_t(n + 1) * (m + 1));
        bool shallow = false;
        for (int j = 0; j <= m; ++j) for (int i = 0; i <= n; ++i) {
            const float d = depthField.empty() ? y - GroundAt(cx + i, cz + j) : depthField[size_t(cz + j) * Side + cx + i];
            depth[size_t(j) * (n + 1) + i] = d;
            if (d < 32.f) shallow = true;
        }
        std::vector<Vertex> v; std::vector<WORD> ix;
        if (!shallow) {
            v = {vertex(cx, cz, 32.f), vertex(cx + n, cz, 32.f), vertex(cx, cz + m, 32.f), vertex(cx + n, cz + m, 32.f)};
            ix = {0, 2, 1, 1, 2, 3};
        } else {
            for (int j = 0; j <= m; ++j) for (int i = 0; i <= n; ++i) v.push_back(vertex(cx + i, cz + j, depth[size_t(j) * (n + 1) + i]));
            for (int j = 0; j < m; ++j) for (int i = 0; i < n; ++i) {
                const WORD a = WORD(j * (n + 1) + i), b = WORD(a + 1), c = WORD(a + n + 1), d = WORD(c + 1);
                ix.insert(ix.end(), {a, c, b, b, c, d});
            }
        }
        seaVertices.push_back(std::move(v)); seaIndices.push_back(std::move(ix));
    }
    if (merge) Merge(seaVertices, seaIndices);
    seaCount = seabedCount; seaFirst = seabedFirst; seaVersion = smoothVersion; ++seaBuildSeq;
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"sea-grid\",\"frame\":%ld,\"chunks\":%zu,\"merge\":%d}\n", Frames, seaVertices.size(), merge ? 1 : 0);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
// The sea as one plane ([sea] plane=1), drawn in place of the game's strip
// with the sea's own state (texture, mark, no blending: see SeaScope). The
// centre follows the camera in 500-unit steps so the geometry rarely changes.
static bool DrawSeaPlane(IDirect3DDevice7* d) {
    if (diag_hide::On(16)) return true;
    const CpuCamera cpu = CpuCamera::Read();
    if (!cpu.valid) return false;
    D3DMATRIX world, view, projection;
    DWORD lighting = 0, zwrite = 0, zfunc = 0, cull = 0;
    if (FAILED(d->GetTransform(D3DTRANSFORMSTATE_WORLD, &world)) || FAILED(d->GetTransform(D3DTRANSFORMSTATE_VIEW, &view)) ||
        FAILED(d->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &projection))) return false;
    d->GetRenderState(D3DRENDERSTATE_LIGHTING, &lighting);
    d->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zwrite); d->GetRenderState(D3DRENDERSTATE_ZFUNC, &zfunc);
    d->GetRenderState(D3DRENDERSTATE_CULLMODE, &cull);
    D3DMATRIX identity = {}; identity._11 = identity._22 = identity._33 = identity._44 = 1;
    D3DMATRIX cpuView = cpu.View(), cpuProjection = cpu.Projection();
    d->SetTransform(D3DTRANSFORMSTATE_WORLD, &identity);
    d->SetTransform(D3DTRANSFORMSTATE_VIEW, &cpuView);
    reinterpret_cast<TransformFn>(OriginalTable[11])(d, D3DTRANSFORMSTATE_PROJECTION, &cpuProjection);
    d->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    d->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    d->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
    d->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    const float ox = -(cpu.t[0] * cpu.inv[0] + cpu.t[1] * cpu.inv[3] + cpu.t[2] * cpu.inv[6]);
    const float oy = -(cpu.t[0] * cpu.inv[1] + cpu.t[1] * cpu.inv[4] + cpu.t[2] * cpu.inv[7]);
    const float oz = -(cpu.t[0] * cpu.inv[2] + cpu.t[1] * cpu.inv[5] + cpu.t[2] * cpu.inv[8]);
    const float cx = 500.f * std::round(ox / 500.f), cz = 500.f * std::round(oz / 500.f);
    const float r = CpuCamera::SeaRadius, y = sea_surface::level, up = oy >= y ? 1.f : -1.f;
    const float period = sea_surface::uvPeriod > 0 ? sea_surface::uvPeriod : 60.f;
    Vertex q[4] = {
        {cx - r, y, cz - r, 0, up, 0, 0xffffffffu, (cx - r) / period, (cz - r) / period},
        {cx + r, y, cz - r, 0, up, 0, 0xffffffffu, (cx + r) / period, (cz - r) / period},
        {cx - r, y, cz + r, 0, up, 0, 0xffffffffu, (cx - r) / period, (cz + r) / period},
        {cx + r, y, cz + r, 0, up, 0, 0xffffffffu, (cx + r) / period, (cz + r) / period} };
    WORD qi[6] = {0, 2, 1, 1, 2, 3};
    HRESULT hr = S_OK;
    using namespace terrain_heights;
    if (sea_surface::depthColour && up > 0 && seabedCount >= 0) {
        BuildSeaGrid(period);
        if (!DrawChunks(d, seaBuffers, seaVertices, seaIndices, seaBuildSeq))
        for (size_t k = 0; k < seaVertices.size(); ++k)
            reinterpret_cast<IndexedFn>(OriginalTable[26])(d, D3DPT_TRIANGLELIST, Fvf, seaVertices[k].data(), DWORD(seaVertices[k].size()),
                seaIndices[k].data(), DWORD(seaIndices[k].size()), 0);
        // The rest of the plane round the island: up to four strips.
        const float E = (Side - 1) * Cell, x0 = cx - r, x1 = cx + r, z0 = cz - r, z1 = cz + r;
        auto strip = [&](float a0, float a1, float b0, float b1) {
            if (!(a1 > a0) || !(b1 > b0)) return;
            Vertex s[4] = {
                {a0, y, b0, 0, 1, 0, 0xffffffffu, a0 / period, b0 / period}, {a1, y, b0, 0, 1, 0, 0xffffffffu, a1 / period, b0 / period},
                {a0, y, b1, 0, 1, 0, 0xffffffffu, a0 / period, b1 / period}, {a1, y, b1, 0, 1, 0, 0xffffffffu, a1 / period, b1 / period} };
            hr = reinterpret_cast<IndexedFn>(OriginalTable[26])(d, D3DPT_TRIANGLELIST, Fvf, s, 4, qi, 6, 0);
        };
        strip(x0, x1, z0, (std::min)(0.f, z1));
        strip(x0, x1, (std::max)(E, z0), z1);
        strip(x0, (std::min)(0.f, x1), (std::max)(0.f, z0), (std::min)(E, z1));
        strip((std::max)(E, x0), x1, (std::max)(0.f, z0), (std::min)(E, z1));
    } else
        hr = reinterpret_cast<IndexedFn>(OriginalTable[26])(d, D3DPT_TRIANGLELIST, Fvf, q, 4, qi, 6, 0);
    if (up > 0) DrawHorizonRing(d, cx, cz, r, y, 0xffffffffu, period);
    d->SetRenderState(D3DRENDERSTATE_CULLMODE, cull);
    d->SetRenderState(D3DRENDERSTATE_ZFUNC, zfunc); d->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, zwrite);
    d->SetRenderState(D3DRENDERSTATE_LIGHTING, lighting);
    d->SetTransform(D3DTRANSFORMSTATE_WORLD, &world); d->SetTransform(D3DTRANSFORMSTATE_VIEW, &view);
    reinterpret_cast<TransformFn>(OriginalTable[11])(d, D3DTRANSFORMSTATE_PROJECTION, &projection);
    return SUCCEEDED(hr);
}
} // namespace seabed_mesh
// [sea] always=1 (22 Nov 2026): the game draws its sea strip only when it finds sea rows on
// screen; looking down into a hollow (the Land 1 lake, below altitude 4 inside the island) it
// draws none, so the bridge's sea plane and seabed, which hang off that draw, were missing and the
// lake showed as its dry sand bed ("muddy brown lake"). When a frame reaches the end of the world
// (the depth-reset quad) without a sea draw, the plane and seabed are drawn there with the last
// sea draw's texture and the sea's states. 0 = only with the game's sea draw (old).
namespace sea_always {
static bool enabled = false;
static IDirectDrawSurface7* texture = nullptr;
static LONG lastFrame = 0;
static volatile LONG drawn = 0;
static void Remember(IDirect3DDevice7* d) {
    lastFrame = Frames;
    if (!enabled) return;
    IDirectDrawSurface7* t = nullptr;
    if (SUCCEEDED(d->GetTexture(0, &t)) && t) {
        if (texture != t) { if (texture) texture->Release(); texture = t; } else t->Release();
    }
}
static void EndOfWorld(IDirect3DDevice7* d) {
    if (!enabled || !sea_surface::plane || lastFrame == Frames || !texture || interior::Inside()) return;
    lastFrame = Frames;
    DWORD factor = 0, blend = 0, test = 0;
    IDirectDrawSurface7* was = nullptr;
    d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &factor); d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend);
    d->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &test); d->GetTexture(0, &was);
    seabed_mesh::Draw(d);
    d->SetTexture(0, texture);
    if (sea_surface::mark) d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, sea_surface::Mark);
    d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE); d->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
    if (seabed_mesh::DrawSeaPlane(d)) InterlockedIncrement(&drawn);
    d->SetTexture(0, was); if (was) was->Release();
    d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, factor); d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, blend);
    d->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, test);
}
} // namespace sea_always
// [perf] phases=1 (SkyTime.inc): period 0 as configured, 1 without the seabed
// mesh (the sea's deep floor then comes from the game's sea draw, as before
// the seabed mesh), 2 without the terrain mesh, 3 objects on the old path,
// 4 skinned submeshes on the old path; -1 restores the configuration.
static void PerfPhase(int phase) {
    static bool saved = false, seabed = false, mesh = false, objects = false, skinned = false, primary = false, shadowRole = false;
    if (!saved) { seabed = seabed_mesh::enabled; mesh = terrain_mesh::enabled; objects = objects_whole::enabled; skinned = objects_whole::skinnedWhole;
        primary = native_terrain_primary_v1::enabled; shadowRole = ShadowRoleEnabled; saved = true; }
    // 5: the old per-block primary terrain route ([diagnostics] terrain_primary_material) off;
    // 6: that and the shadow-role scope ([diagnostics] shadow_role) off.
    native_terrain_primary_v1::enabled = (phase == 5 || phase == 6) ? false : primary;
    // 8: the shadow-role scope alone off.
    ShadowRoleEnabled = (phase == 6 || phase == 8) ? false : shadowRole;
    // 7: the skinned-mesh additions ([objects] skinned_normals, skinned_smooth, skinned_opaque, ground_lift) off.
    static bool sNormals = false, sSmooth = false, sOpaque = false, sLift = false, sTlUv = false, skinSaved = false;
    if (!skinSaved) { sNormals = objects_whole::skinnedNormals; sSmooth = objects_whole::skinnedSmooth; sOpaque = objects_whole::skinnedOpaque; sLift = objects_whole::groundLift; sTlUv = objects_whole::skinnedTlUv; skinSaved = true; }
    objects_whole::skinnedTlUv = phase == 7 ? false : sTlUv;
    objects_whole::hideSkinned = phase == 9;   // 9: skinned draws hidden (which draws are skinned)
    static bool sHand = false, handSaved = false;
    if (!handSaved) { sHand = objects_whole::hand; handSaved = true; }
    objects_whole::hand = phase == 10 ? false : sHand;   // 10: the Hand on its old path ([objects] hand=0) and the influence ring as drawn ([effects] off)
    static float sRingLift = 0.f; static bool sRingAdd = false, ringSaved = false;
    if (!ringSaved) { sRingLift = influence_ring::lift; sRingAdd = influence_ring::additive; ringSaved = true; }
    influence_ring::lift = phase == 10 ? 0.f : sRingLift;
    influence_ring::additive = phase == 10 ? false : phase == 18 ? true : sRingAdd;   // 18: as on 19 Nov (additive, untextured)
    influence_ring::hide = phase == 11;   // 11: the influence ring not drawn
    static bool sRingUntex = false, ringUntexSaved = false;
    if (!ringUntexSaved) { sRingUntex = influence_ring::untextured; ringUntexSaved = true; }
    influence_ring::untextured = phase == 10 ? false : phase == 18 ? true : sRingUntex;
#ifdef BW_LABEL_TRACE
    static bool sShoreSmooth = false, shoreSaved = false;
    if (!shoreSaved) { sShoreSmooth = terrain_mesh::shoreSmooth; shoreSaved = true; }
    const bool shoreSmoothNow = phase == 12 ? false : sShoreSmooth;   // 12: shore cells planar ([mesh] shore_smooth=0)
    if (shoreSmoothNow != terrain_mesh::shoreSmooth) { terrain_mesh::shoreSmooth = shoreSmoothNow; ++terrain_mesh::settingsVersion; }
#endif
    // 13: big forests as their shells ([forest] trees off); 14: tree far cards camera-facing ([objects] billboard_static=0);
    // 15: no shore fill ([mesh] shore_fill=0); 16: sun at least 35 degrees up ([sky] min_elevation=35);
    // 17: clouds alpha blended as the game ([sky] cloud_blend=0); 18: the ring as on 19 Nov (ring_alpha/colour/soft_texture/mark off).
    static bool extraSaved = false, sBillboard = false, sShoreFill = false, sSoft = false, sMark = false, sColourSet = false; static int sCloudBlend = 0;
    static float sMinElevation = 0.f, sRingAlpha = 1.f;
    if (!extraSaved) { sBillboard = objects_whole::billboardStatic; sMinElevation = sky_time::minElevation; sCloudBlend = sky_time::cloudBlend;
        sRingAlpha = influence_ring::alphaScale; sSoft = influence_ring::softTexture; sMark = influence_ring::mark; sColourSet = influence_ring::colourSet;
#ifdef BW_LABEL_TRACE
        sShoreFill = terrain_mesh::shoreFill;
#endif
        extraSaved = true; }
    (void)sShoreFill;
    forest_trees::hideOnly = phase == 13 || phase == 19;   // 19: forests as shells and far cards camera-facing (the 19 Nov objects)
    // 22: [forest] thin_start off (distance thinning of the forest trees, 21 Nov 2026).
    static float sThinStart = -1.f; if (sThinStart < 0.f) sThinStart = forest_trees::thinStart;
    forest_trees::thinStart = phase == 22 ? 0.f : sThinStart;
    // 23: [forest] placement=0 and kinds=0 (the 20 Nov grid and donors list); the forests are rebuilt on a change.
    static int sPlacement = -1; static bool sKinds = false;
    if (sPlacement < 0) { sPlacement = forest_trees::placement; sKinds = forest_trees::kinds; }
    const int placementNow = phase == 23 ? 0 : sPlacement; const bool kindsNow = phase == 23 ? false : sKinds;
    if (placementNow != forest_trees::placement || kindsNow != forest_trees::kinds) {
        forest_trees::placement = placementNow; forest_trees::kinds = kindsNow; forest_trees::cache.clear(); }
    objects_whole::billboardStatic = phase == 14 || phase == 19 ? false : sBillboard;
#ifdef BW_LABEL_TRACE
    static bool sNearOnly = false, nearSaved = false;
    if (!nearSaved) { sNearOnly = terrain_mesh::shoreFillNearOnly; nearSaved = true; }
    const bool shoreFillNow = phase == 15 ? false : sShoreFill;
    const bool nearOnlyNow = phase == 20 ? true : phase == 21 ? false : sNearOnly;   // 20: [mesh] shore_fill=2 (near cells only); 21: shore_fill=1
    if (shoreFillNow != terrain_mesh::shoreFill || nearOnlyNow != terrain_mesh::shoreFillNearOnly) {
        terrain_mesh::shoreFill = shoreFillNow; terrain_mesh::shoreFillNearOnly = nearOnlyNow; ++terrain_mesh::settingsVersion; }
    // 24: [mesh] shore_lift=0 (21 Nov 2026).
    static float sShoreLift = -1.f; if (sShoreLift < 0.f) sShoreLift = terrain_mesh::shoreLift;
    const float liftNow = phase == 24 ? 0.f : sShoreLift;
    if (liftNow != terrain_mesh::shoreLift) { terrain_mesh::shoreLift = liftNow; ++terrain_mesh::settingsVersion; }
#endif
    sky_time::minElevation = phase == 16 ? (std::max)(35.f, sMinElevation) : sMinElevation;
    sky_time::cloudBlend = phase == 17 ? 0 : sCloudBlend;
    influence_ring::alphaScale = phase == 18 ? 1.f : sRingAlpha;
    influence_ring::softTexture = phase == 18 ? false : sSoft;
    influence_ring::mark = phase == 18 ? false : sMark;
    influence_ring::colourSet = phase == 18 ? false : sColourSet;
    static float sRingHeight = 1.f; static bool heightSaved = false;
    if (!heightSaved) { sRingHeight = influence_ring::height; heightSaved = true; }
    influence_ring::height = phase == 18 ? 1.f : sRingHeight;
    objects_whole::skinnedNormals = phase == 7 ? false : sNormals;
    objects_whole::skinnedSmooth = phase == 7 ? false : sSmooth;
    objects_whole::skinnedOpaque = phase == 7 ? false : sOpaque;
    objects_whole::groundLift = phase == 7 ? false : sLift;
    objects_whole::skinnedWhole = phase == 4 ? false : skinned;   // phase 4: skinned submeshes on the old path
    // 26: [objects] skinned_mirror=0; 27: [objects] foreground_scale=0; 28: [objects] hand_fade=0 and hand_clear=0 (22 Nov 2026).
    static bool sMirror = false, sFade = false, newSaved = false; static float sForeground = 0.f, sClear = 0.f;
    if (!newSaved) { sMirror = objects_whole::skinnedMirror; sFade = objects_whole::handFade; sForeground = foreground::scale; sClear = objects_whole::handClear; newSaved = true; }
    objects_whole::skinnedMirror = phase == 26 ? false : sMirror;
    foreground::scale = phase == 27 ? 0.f : sForeground;
    objects_whole::handFade = phase == 28 ? false : sFade;
    objects_whole::handClear = phase == 28 ? 0.f : sClear;
    lod::off = phase == 29;   // 29: the game's own detail bands ([lod] ignored)
    objects_whole::skinned_replace::PerfPhase(phase);   // 34: replacements off; 35: no worker threads, no pose cache (23 Nov 2026)
    // 30: [sea] merge=0 (one draw per seabed / sea-grid chunk); the meshes are rebuilt on a change.
    static int sMerge = -1; if (sMerge < 0) sMerge = seabed_mesh::merge ? 1 : 0;
    const bool mergeNow = phase == 30 ? false : sMerge != 0;
    if (mergeNow != seabed_mesh::merge) { seabed_mesh::merge = mergeNow; seabed_mesh::builtCount = -2; seabed_mesh::seaCount = -2; }
    // 32: [sea] depth_colour=0 (the plane as one quad, no depth grid).
    static int sDepthColour = -1; if (sDepthColour < 0) sDepthColour = sea_surface::depthColour ? 1 : 0;
    sea_surface::depthColour = phase == 32 ? false : sDepthColour != 0;
    // 33: [sea] depth_blur=0.
    static int sBlur = -1; if (sBlur < 0) sBlur = seabed_mesh::depthBlur;
    const int blurNow = phase == 33 ? 0 : sBlur;
    if (blurNow != seabed_mesh::depthBlur) { seabed_mesh::depthBlur = blurNow; seabed_mesh::seaCount = -2; }
    // 31: [sea] lake_depth=0.
    static float sLake = -1.f; if (sLake < 0.f) sLake = seabed_mesh::lakeDepth;
    const float lakeNow = phase == 31 ? 0.f : sLake;
    if (lakeNow != seabed_mesh::lakeDepth) { seabed_mesh::lakeDepth = lakeNow; seabed_mesh::seaCount = -2; }
    seabed_mesh::enabled = phase == 1 ? false : seabed;
    objects_whole::enabled = phase == 3 ? false : objects;   // phase 3: objects on the old path
#ifdef BW_LABEL_TRACE
    terrain_mesh::enabled = phase == 2 ? false : mesh;
#endif
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"perf-phase\",\"frame\":%ld,\"phase\":%d,\"seabed_mesh\":%d,\"terrain_mesh\":%d,\"objects_whole\":%d}\n",
            Frames, phase, seabed_mesh::enabled ? 1 : 0, mesh && phase != 2 ? 1 : 0, objects_whole::enabled ? 1 : 0);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
}
// [sky] fire_lights (SkyTime.inc): flames collected during a frame, lit at the next BeginScene.
namespace fire_lights {
struct Point { float p[3]; int n; float e; };   // e: the flame sprites' size x brightness this frame ([sky] fire_flicker)
static std::vector<Point> current, previous;
static int active = 0;
// [sky] fire_flicker: each flame's slow mean of e, kept by position (rounded to fire_merge cells).
struct Mean { float e; LONG frame; };
static std::unordered_map<long long, Mean> means;
static volatile LONG collected = 0, lit = 0;
static bool TextureColour(IDirect3DDevice7* device, float out[3]);
static volatile LONG skipped = 0;
// The RTTI class name of a game object (MSVC: vtable[-1] = locator, +0xC = type descriptor, +8 = ".?AV<name>@@"); false if not one.
static bool ClassName(DWORD obj, char* out, size_t n) {
    out[0] = 0;
    DWORD vt = 0, col = 0, td = 0;
    if (!bw_safe_read::PlausibleObject(obj) || !SafeCopy(&vt, reinterpret_cast<const void*>(static_cast<uintptr_t>(obj)), 4) || vt < 0x008a0000u || vt >= 0x00c80000u) return false;
    if (!SafeCopy(&col, reinterpret_cast<const void*>(static_cast<uintptr_t>(vt) - 4), 4) || col < 0x008a0000u || col >= 0x00c80000u) return false;
    if (!SafeCopy(&td, reinterpret_cast<const void*>(static_cast<uintptr_t>(col) + 12), 4) || td < 0x008a0000u || td >= 0x00e00000u) return false;
    if (!SafeCopy(out, reinterpret_cast<const void*>(static_cast<uintptr_t>(td) + 8), n - 1) || out[0] != '.') { out[0] = 0; return false; }
    out[n - 1] = 0;
    for (size_t k = 0; out[k]; ++k) if (out[k] < 32 || out[k] == '"' || out[k] == '\\') { out[k] = 0; break; }
    return true;
}
// [sky] fire_skip_class: is the sprite's particle system bound to a game object of a listed class? The particle path
// (FUN_00679920) calls the sprite renderer with &{particle, ...} just above its return 0x679C25; particle +0x120 is its
// AtomCollection (parents at +0x18), whose rule table (+0x1C, 24-byte entries, pointer at +4) holds the rules and the game
// object the system follows (a one-shot miracle bubble: OneOffSpellSeed; a town centre's icon: TownCentreSpellIcon).
// Every collection up the chain is checked; the answer is cached per collection and vtable. Object-path sprites (torches)
// have no such call and are never skipped.
static bool NameListed(const char* name) {
    const char* list = sky_time::fireSkipClass;
    while (*list) {
        const char* end = list; while (*end && *end != ',') ++end;
        const size_t len = size_t(end - list);
        if (len && len < 60) { char want[64]; memcpy(want, list, len); want[len] = 0; if (strstr(name, want)) return true; }
        list = *end ? end + 1 : end;
    }
    return false;
}
static DWORD ParticleOf(const void* returnSlot) {
    const auto slot = static_cast<const DWORD*>(returnSlot);
    for (int i = 1; i < 120; ++i) {
        DWORD v = 0;
        if (!SafeCopy(&v, slot + i, 4)) return 0;
        if (v != 0x00679c25u) continue;
        DWORD arg = 0, particle = 0;
        if (SafeCopy(&arg, slot + i + 1, 4) && arg) SafeCopy(&particle, reinterpret_cast<const void*>(static_cast<uintptr_t>(arg)), 4);
        return particle;
    }
    return 0;
}
static char seenClasses[512];   // fire_log: the classes met in the rule tables of the system being decided
static bool CollectionListed(DWORD collection, char* found, size_t n) {
    DWORD table = 0, words[84] = {};
    if (!SafeCopy(&table, reinterpret_cast<const void*>(static_cast<uintptr_t>(collection) + 0x1c), 4) || !bw_safe_read::PlausibleObject(table) ||
        !SafeCopy(words, reinterpret_cast<const void*>(static_cast<uintptr_t>(table)), sizeof(words))) return false;
    for (int k = 0; k < 84; ++k) {
        char name[64];
        if (words[k] < 0x01000000u || !ClassName(words[k], name, sizeof(name))) continue;
        if (sky_time::fireLog && !strstr(seenClasses, name) && strlen(seenClasses) + strlen(name) + 2 < sizeof(seenClasses)) {
            if (seenClasses[0]) strcat_s(seenClasses, ",");
            strcat_s(seenClasses, name);
        }
        if (NameListed(name)) { strncpy_s(found, n, name, _TRUNCATE); return true; }
    }
    return false;
}
static bool SkipByClass(const void* returnSlot, const float w[3]) {
    if (!sky_time::fireSkipClass[0]) return false;
    const DWORD particle = ParticleOf(returnSlot);
    if (!particle) return false;
    // The particle's own atoms (its collections +0x1C / +0x120, their parents, cores and the cores' collections): a small
    // breadth-first walk over pointers to Atom* objects only, at most 2 steps and 32 atoms; each collection's rule table is
    // checked. The answer is cached per particle system's first collection (and its vtable).
    DWORD first = 0, vt = 0;
    if (!SafeCopy(&first, reinterpret_cast<const void*>(static_cast<uintptr_t>(particle) + 0x120), 4) || !bw_safe_read::PlausibleObject(first) ||
        !SafeCopy(&vt, reinterpret_cast<const void*>(static_cast<uintptr_t>(first)), 4)) return false;
    static std::unordered_map<std::uint64_t, bool> cache;
    const std::uint64_t key = (std::uint64_t(vt) << 32) | first;
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    struct Node { DWORD a; int depth; };
    Node q[32]; int n = 0;
    q[n++] = {particle, 0};
    bool skip = false; char found[64] = {};
    seenClasses[0] = 0;
    for (int h = 0; h < n && !skip; ++h) {
        DWORD words[80] = {};
        if (!SafeCopy(words, reinterpret_cast<const void*>(static_cast<uintptr_t>(q[h].a)), sizeof(words))) continue;
        for (int k = 0; k < 80 && !skip; ++k) {
            const DWORD a = words[k];
            if (!bw_safe_read::PlausibleObject(a)) continue;   // a float or fill word (0x3F800000, 0xCDCDCDCD) is not an object
            bool known = false;
            for (int m = 0; m < n; ++m) known = known || q[m].a == a;
            if (known) continue;
            char name[64];
            if (!ClassName(a, name, sizeof(name)) || strncmp(name, ".?AVAtom", 8) != 0) continue;
            if (strstr(name, "AtomCollection")) skip = CollectionListed(a, found, sizeof(found));
            if (q[h].depth < 2 && n < 32) q[n++] = {a, q[h].depth + 1};
        }
    }
    if (cache.size() > 16384) cache.clear();
    cache[key] = skip;
    if (sky_time::fireLog && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"fire-skip-system\",\"frame\":%ld,\"collection\":\"%08lx\",\"atoms\":%d,\"skip\":%d,\"class\":\"%s\",\"pos\":[%.1f,%.1f,%.1f],\"seen\":\"%s\"}\n",
            Frames, first, n, skip ? 1 : 0, found, w[0], w[1], w[2], seenClasses);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    return skip;
}
// [effects] burst_lightning_tint (9 Dec 2026): true if this particle sprite belongs to a LightningSprite emitter.
static bool IsLightningSprite(const void* returnSlot) {
    const DWORD particle = ParticleOf(returnSlot);
    if (!particle) return false;
    DWORD first = 0, vt = 0;
    if (!SafeCopy(&first, reinterpret_cast<const void*>(static_cast<uintptr_t>(particle) + 0x120), 4) || !bw_safe_read::PlausibleObject(first) ||
        !SafeCopy(&vt, reinterpret_cast<const void*>(static_cast<uintptr_t>(first)), 4)) return false;
    static std::unordered_map<std::uint64_t, bool> lcache;
    const std::uint64_t key = (std::uint64_t(vt) << 32) | first;
    auto it = lcache.find(key);
    if (it != lcache.end()) return it->second;
    struct Node { DWORD a; int depth; };
    Node q[32]; int n = 0;
    q[n++] = {particle, 0};
    bool hit = false;
    for (int h = 0; h < n && !hit; ++h) {
        DWORD words[80] = {};
        if (!SafeCopy(words, reinterpret_cast<const void*>(static_cast<uintptr_t>(q[h].a)), sizeof(words))) continue;
        for (int k = 0; k < 80 && !hit; ++k) {
            const DWORD a = words[k];
            if (!bw_safe_read::PlausibleObject(a)) continue;   // a float or fill word (0x3F800000, 0xCDCDCDCD) is not an object
            bool known = false;
            for (int m = 0; m < n; ++m) known = known || q[m].a == a;
            if (known) continue;
            char name[64];
            if (!ClassName(a, name, sizeof(name)) || strncmp(name, ".?AVAtom", 8) != 0) continue;
            if (strstr(name, "AtomCollection")) {
                DWORD table = 0, rw[84] = {};
                if (SafeCopy(&table, reinterpret_cast<const void*>(static_cast<uintptr_t>(a) + 0x1c), 4) && bw_safe_read::PlausibleObject(table) &&
                    SafeCopy(rw, reinterpret_cast<const void*>(static_cast<uintptr_t>(table)), sizeof(rw))) {
                    for (int j = 0; j < 84; ++j) {
                        char rn[64];
                        if (rw[j] >= 0x01000000u && ClassName(rw[j], rn, sizeof(rn)) && strstr(rn, "Lightning")) { hit = true; break; }
                    }
                }
            }
            if (!hit && q[h].depth < 2 && n < 32) q[n++] = {a, q[h].depth + 1};
        }
    }
    if (lcache.size() > 16384) lcache.clear();
    lcache[key] = hit;
    return hit;
}
// [sky] fire_log (diagnostic): one line per new (texture, stack) kind of flame sprite.
static void LogSprite(IDirect3DDevice7* d, const void* returnSlot, const void* vertices, DWORD stride, DWORD count, const float w[3]) {
    static int lines = 0;
    static std::unordered_set<std::uint64_t> seen;
    if (lines >= 400) return;
    DWORD code[16] = {}; int offs[16] = {}; int n = 0;
    const auto slot = static_cast<const DWORD*>(returnSlot);
    for (int i = 1; i < 200 && n < 16; ++i) {
        DWORD v = 0;
        if (!SafeCopy(&v, slot + i, 4)) break;
        if (v >= 0x00401000 && v < 0x008a0000) { code[n] = v; offs[n] = i * 4; ++n; }
    }
    IDirectDrawSurface7* tex = nullptr;
    d->GetTexture(0, &tex);
    std::uint64_t sig = reinterpret_cast<uintptr_t>(tex);
    for (int k = 0; k < n; ++k) sig = sig * 1099511628211ull ^ code[k];
    sig = sig * 1099511628211ull ^ std::uint64_t(LONG(std::floor(w[0] / 8.f)) * 4096 + LONG(std::floor(w[2] / 8.f)));
    DWORD src = 0, ref = 0, at = 0;
    d->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src); d->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &at); d->GetRenderState(D3DRENDERSTATE_ALPHAREF, &ref);
    DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
    if (tex) tex->GetSurfaceDesc(&desc);
    const bool fresh = seen.insert(sig).second;
    if (tex) tex->Release();
    if (!fresh) return;
    ++lines;
    float tc[3] = {-1.f, -1.f, -1.f};
    TextureColour(d, tc);
    const std::uint64_t tkey = objects_whole::TextureKey(d);
    double c[4] = {};
    for (DWORD k = 0; k < count; ++k) {
        DWORD v = 0; if (!SafeCopy(&v, static_cast<const unsigned char*>(vertices) + k * stride + 16, 4)) break;
        c[0] += (v >> 16) & 0xff; c[1] += (v >> 8) & 0xff; c[2] += v & 0xff; c[3] += v >> 24;
    }
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"fire-sprite\",\"frame\":%ld,\"camera\":%ld,\"pos\":[%.1f,%.1f,%.1f],\"texture\":\"%p\",\"tex_key\":\"%016llX\",\"tex_size\":[%lu,%lu],\"tex_rgb\":[%.3f,%.3f,%.3f],\"vcol\":[%.0f,%.0f,%.0f,%.0f],\"src\":%lu,\"atest\":%lu,\"count\":%lu,\"stack\":[",
        Frames, bw_capture::CameraFrameNow(), w[0], w[1], w[2], static_cast<void*>(tex), static_cast<unsigned long long>(tkey), desc.dwWidth, desc.dwHeight, tc[0], tc[1], tc[2],
        c[0] / count, c[1] / count, c[2] / count, c[3] / count, src, at, count);
    for (int k = 0; k < n; ++k) fprintf(LogFile, "%s\"+%x:%lx\"", k ? "," : "", offs[k], code[k]);
    fprintf(LogFile, "]");
    {   // the particle path (FUN_00679920 calls the renderer with &{particle, ...} as its argument just above its return 0x679C25)
        float u0 = 1e30f, u1 = -1e30f, v0 = 1e30f, v1 = -1e30f;
        for (DWORD k = 0; k < count; ++k) {
            float uv[2]; if (!SafeCopy(uv, static_cast<const unsigned char*>(vertices) + k * stride + 24, 8)) break;
            u0 = (std::min)(u0, uv[0]); u1 = (std::max)(u1, uv[0]); v0 = (std::min)(v0, uv[1]); v1 = (std::max)(v1, uv[1]);
        }
        fprintf(LogFile, ",\"uv\":[%.3f,%.3f,%.3f,%.3f]", u0, u1, v0, v1);
        {
            DWORD cur = 0, vt = 0, col = 0, td = 0; char nm[64] = {};
            if (SafeCopy(&cur, reinterpret_cast<const void*>(0x00ea1ae8), 4) && cur && SafeCopy(&vt, reinterpret_cast<const void*>(static_cast<uintptr_t>(cur)), 4) &&
                vt >= 0x00401000u && vt < 0x00c80000u && SafeCopy(&col, reinterpret_cast<const void*>(static_cast<uintptr_t>(vt) - 4), 4) && col &&
                SafeCopy(&td, reinterpret_cast<const void*>(static_cast<uintptr_t>(col) + 12), 4) && td && SafeCopy(nm, reinterpret_cast<const void*>(static_cast<uintptr_t>(td) + 8), 63)) {
                for (size_t k = 0; nm[k]; ++k) if (nm[k] < 32 || nm[k] == '"' || nm[k] == '\\') { nm[k] = 0; break; }
            } else nm[0] = 0;
            fprintf(LogFile, ",\"cur_object\":\"%08lx\",\"cur_class\":\"%s\"", cur, nm);
        }
        {   // every stack word that points at an object with RTTI (the game object that owns the effect)
            fprintf(LogFile, ",\"stack_objects\":[");
            int listed = 0;
            for (int i = 1; i < 400 && listed < 24; ++i) {
                DWORD obj = 0, vt = 0, col = 0, td = 0; char nm[64] = {};
                if (!SafeCopy(&obj, slot + i, 4)) break;
                if (!bw_safe_read::PlausibleObject(obj)) continue;
                if (!SafeCopy(&vt, reinterpret_cast<const void*>(static_cast<uintptr_t>(obj)), 4) || vt < 0x008a0000u || vt >= 0x00c80000u) continue;
                if (!SafeCopy(&col, reinterpret_cast<const void*>(static_cast<uintptr_t>(vt) - 4), 4) || col < 0x008a0000u || col >= 0x00c80000u) continue;
                if (!SafeCopy(&td, reinterpret_cast<const void*>(static_cast<uintptr_t>(col) + 12), 4) || td < 0x008a0000u || td >= 0x00e00000u) continue;
                if (!SafeCopy(nm, reinterpret_cast<const void*>(static_cast<uintptr_t>(td) + 8), 63) || nm[0] != '.') continue;
                for (size_t k = 0; nm[k]; ++k) if (nm[k] < 32 || nm[k] == '"' || nm[k] == '\\') { nm[k] = 0; break; }
                fprintf(LogFile, "%s\"+%x:%08lx:%s\"", listed++ ? "," : "", i * 4, obj, nm);
            }
            fprintf(LogFile, "]");
        }
        for (int i = 1; i < 200; ++i) {
            DWORD v = 0;
            if (!SafeCopy(&v, slot + i, 4)) break;
            if (v != 0x00679c25u) continue;
            DWORD arg = 0, particle = 0, def = 0, rend = 0, rvt = 0, flags = 0, defw[24] = {}, pw[8] = {};
            SafeCopy(&arg, slot + i + 1, 4);
            if (arg) SafeCopy(&particle, reinterpret_cast<const void*>(static_cast<uintptr_t>(arg)), 4);
            if (particle) {
                SafeCopy(&def, reinterpret_cast<const void*>(static_cast<uintptr_t>(particle) + 0x120), 4);
                SafeCopy(&rend, reinterpret_cast<const void*>(static_cast<uintptr_t>(particle) + 0x128), 4);
                SafeCopy(&flags, reinterpret_cast<const void*>(static_cast<uintptr_t>(particle) + 0x94), 1);
                SafeCopy(pw, reinterpret_cast<const void*>(static_cast<uintptr_t>(particle) + 0x8c), sizeof(pw));
            }
            if (rend) SafeCopy(&rvt, reinterpret_cast<const void*>(static_cast<uintptr_t>(rend)), 4);
            if (def) SafeCopy(defw, reinterpret_cast<const void*>(static_cast<uintptr_t>(def)), sizeof(defw));
            fprintf(LogFile, ",\"at\":%d,\"particle\":\"%08lx\",\"flags\":%lu,\"def\":\"%08lx\",\"rend\":\"%08lx\",\"rend_vt\":\"%08lx\",\"p8c\":[", i * 4, particle, flags, def, rend, rvt);
            for (int k = 0; k < 8; ++k) fprintf(LogFile, "%s\"%08lx\"", k ? "," : "", pw[k]);
            fprintf(LogFile, "],\"defw\":[");
            for (int k = 0; k < 24; ++k) fprintf(LogFile, "%s\"%08lx\"", k ? "," : "", defw[k]);
            fprintf(LogFile, "]");
            auto rtti = [](DWORD obj, char* out, size_t n) {   // MSVC RTTI: vtable[-1] = locator, +0xC = type descriptor, +8 = name
                out[0] = 0;
                DWORD vt = 0, col = 0, td = 0;
                if (!obj || !SafeCopy(&vt, reinterpret_cast<const void*>(static_cast<uintptr_t>(obj)), 4) || vt < 0x00401000u || vt >= 0x00c80000u) return;
                if (!SafeCopy(&col, reinterpret_cast<const void*>(static_cast<uintptr_t>(vt) - 4), 4) || !col) return;
                if (!SafeCopy(&td, reinterpret_cast<const void*>(static_cast<uintptr_t>(col) + 12), 4) || !td) return;
                if (!SafeCopy(out, reinterpret_cast<const void*>(static_cast<uintptr_t>(td) + 8), n - 1)) { out[0] = 0; return; }
                out[n - 1] = 0;
                for (size_t k = 0; out[k]; ++k) if (out[k] < 32 || out[k] == '"' || out[k] == '\\') { out[k] = 0; break; }
            };
            char name[64];
            rtti(def, name, sizeof(name)); fprintf(LogFile, ",\"def_class\":\"%s\"", name);
            rtti(particle, name, sizeof(name)); fprintf(LogFile, ",\"particle_class\":\"%s\"", name);
            const DWORD owner = defw[16];
            rtti(owner, name, sizeof(name)); fprintf(LogFile, ",\"owner_class\":\"%s\",\"owner_refs\":[", name);
            DWORD ow[48] = {};
            int listed = 0;
            if (owner && SafeCopy(ow, reinterpret_cast<const void*>(static_cast<uintptr_t>(owner)), sizeof(ow)))
                for (int k = 0; k < 48 && listed < 12; ++k) {
                    rtti(ow[k], name, sizeof(name));
                    if (name[0]) fprintf(LogFile, "%s\"+%x:%s\"", listed++ ? "," : "", k * 4, name);
                }
            {   // breadth-first over pointers from the particle (3 levels, 48 words each): classes and strings found, with paths
                fprintf(LogFile, "],\"walk\":[");
                struct Node { DWORD a; char path[48]; int depth; };
                std::vector<Node> q; std::unordered_set<DWORD> seenA;
                q.push_back({particle, "p", 0}); seenA.insert(particle);
                int shown = 0;
                for (size_t h = 0; h < q.size() && h < 400 && shown < 60; ++h) {
                    const Node nd = q[h];
                    DWORD wv[80] = {};
                    if (!nd.a || !SafeCopy(wv, reinterpret_cast<const void*>(static_cast<uintptr_t>(nd.a)), sizeof(wv))) continue;
                    for (int k = 0; k < 80; ++k) {
                        const DWORD pv = wv[k];
                        if (pv < 0x00401000u || seenA.count(pv)) continue;
                        char nm2[64];
                        char path[48]; sprintf_s(path, "%s+%x", nd.path, k * 4);
                        if (ClassName(pv, nm2, sizeof(nm2))) { fprintf(LogFile, "%s\"%s=%s\"", shown++ ? "," : "", path, nm2); }
                        else {
                            char str[33] = {};
                            if (SafeCopy(str, reinterpret_cast<const void*>(static_cast<uintptr_t>(pv)), 32)) {
                                int len = 0; while (len < 32 && str[len] >= 32 && str[len] < 127 && str[len] != '"' && str[len] != '\\') ++len;
                                if (len >= 5 && (len == 32 || str[len] == 0)) { str[len] = 0; fprintf(LogFile, "%s\"%s='%s'\"", shown++ ? "," : "", path, str); }
                            }
                        }
                        if (nd.depth < 3 && pv >= 0x01000000u && q.size() < 400) { seenA.insert(pv); Node cn; cn.a = pv; strcpy_s(cn.path, path); cn.depth = nd.depth + 1; q.push_back(cn); }
                    }
                }
            }
            fprintf(LogFile, "],\"owner_w\":[");
            for (int k = 0; k < 16; ++k) fprintf(LogFile, "%s\"%08lx\"", k ? "," : "", ow[k]);
            fprintf(LogFile, "]");
            break;
        }
    }
    fprintf(LogFile, "}\n"); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    (void)ref;
}
static void Collect(IDirect3DDevice7* d, void* caller, const void* returnSlot, DWORD fvf, const void* vertices, DWORD count) {
    const bool inside = interior::Inside();
    const int maxLights = inside ? interior::flameLights : sky_time::fireLights;
    if (maxLights <= 0 || caller != reinterpret_cast<void*>(0x0082f919) || !returnSlot || !vertices || count < 3 || count > 16) return;
    const DWORD stride = TlStride(fvf);
    if (!stride) return;
    DWORD parent = 0, ret94 = 0;
    if (!StackReadDword(returnSlot, 0x30u, parent) || parent != 0x00840c5cu) return;
    if (!inside && (!StackReadDword(returnSlot, 0x94u, ret94) || (ret94 != 0x0082f2a8u && ret94 != 0x0067b0e4u))) return;
    DWORD blend = 0, dst = 0;
    if (FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) || !blend) return;
    if (FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_DESTBLEND, &dst)) || dst != D3DBLEND_ONE) return;
    float sx = 0, sy = 0, rhw = 0, x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f, bright = 0, vc[3] = {};
    for (DWORD k = 0; k < count; ++k) {
        TLVertex v;
        if (!SafeCopy(&v, static_cast<const unsigned char*>(vertices) + k * stride, sizeof(v))) return;
        sx += v.x; sy += v.y; rhw += v.rhw;
        x0 = (std::min)(x0, v.x); x1 = (std::max)(x1, v.x); y0 = (std::min)(y0, v.y); y1 = (std::max)(y1, v.y);
        const DWORD c = v.diffuse;
        vc[0] += float((c >> 16) & 0xff); vc[1] += float((c >> 8) & 0xff); vc[2] += float(c & 0xff);
        bright += float((std::max)((c >> 16) & 0xff, (std::max)((c >> 8) & 0xff, c & 0xff))) * float(c >> 24) / (255.f * 255.f);
    }
    sx /= float(count); sy /= float(count); rhw /= float(count);
    // The sprite's size in the world (its screen box over rhw^2) x its vertex brightness: how strongly the flame burns this frame.
    const float e = rhw > 0.f ? (x1 - x0) * (y1 - y0) / (rhw * rhw) * bright / float(count) : 0.f;
    const CpuCamera camera = CpuCamera::Read();
    float w[3];
    if (!camera.valid || !camera.Unproject(sx, sy, rhw, 0.f, w)) return;
    if (sky_time::fireMinDist > 0.f && !interior::Inside()) {
        const float cd[3] = {-camera.t[0], -camera.t[1], -camera.t[2]};
        float eye[3];
        for (int j = 0; j < 3; ++j) eye[j] = cd[0] * camera.inv[0 * 3 + j] + cd[1] * camera.inv[1 * 3 + j] + cd[2] * camera.inv[2 * 3 + j];
        const float dx = w[0] - eye[0], dy = w[1] - eye[1], dz = w[2] - eye[2];
        if (dx * dx + dy * dy + dz * dz < sky_time::fireMinDist * sky_time::fireMinDist) { InterlockedIncrement(&skipped); return; }
    }
    if (sky_time::fireLog && LogFile) LogSprite(d, returnSlot, vertices, stride, count, w);
    if (SkipByClass(returnSlot, w)) { InterlockedIncrement(&skipped); return; }
    if (sky_time::fireWarm > 0.f && !interior::Inside()) {
        // [sky] fire_warm: the sprite's colour (texture mean x vertex colour) must be a flame's: red at least green, blue at most
        // fire_warm x red. White sparkles (miracle glints, the Hand's twinkles) and green/blue glows are not fires.
        float tc[3] = {1.f, 1.f, 1.f};
        TextureColour(d, tc);
        const float r = tc[0] * vc[0], g = tc[1] * vc[1], b = tc[2] * vc[2];
        if (!(r > 0.f) || g > r * 1.02f || b > sky_time::fireWarm * r) { InterlockedIncrement(&skipped); return; }
    }
    InterlockedIncrement(&collected);
    if (!interior::Inside()) forest_trees::NoteFire(w[0], w[2]);
    const float merge2 = sky_time::fireMerge * sky_time::fireMerge;
    for (Point& q : current) {
        const float dx = q.p[0] - w[0], dy = q.p[1] - w[1], dz = q.p[2] - w[2];
        if (dx * dx + dy * dy + dz * dz <= merge2) {
            for (int k = 0; k < 3; ++k) q.p[k] = (q.p[k] * q.n + w[k]) / float(q.n + 1);
            ++q.n; q.e += e; return;
        }
    }
    if (current.size() < 256) current.push_back({{w[0], w[1], w[2]}, 1, e});
}
// [interior] glow_lights: the glow draws (light shafts, glass glows) of a frame, lit at the next BeginScene.
struct Glow { float p[3]; float c[3]; int n; float range; };
static std::vector<Glow> glowNow, glowLast;
static int glowActive = 0;
static volatile LONG glowsLit = 0;
// The glow's colour is mostly its texture's (the shafts' vertex colours are near white): the stage-0
// texture's alpha-weighted mean colour, 16 x 16 samples, kept per texture surface.
static bool TextureColour(IDirect3DDevice7* device, float out[3]) {
    static std::unordered_map<IDirectDrawSurface7*, std::array<float, 3>> cache;
    IDirectDrawSurface7* texture = nullptr;
    if (FAILED(device->GetTexture(0, &texture)) || !texture) return false;
    const auto it = cache.find(texture);
    if (it != cache.end()) { for (int k = 0; k < 3; ++k) out[k] = it->second[k]; texture->Release(); return true; }
    std::array<float, 3> c = {1.f, 1.f, 1.f};
    DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
    if (SUCCEEDED(texture->Lock(nullptr, &desc, DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, nullptr))) {
        const DDPIXELFORMAT& f = desc.ddpfPixelFormat;
        const DWORD bits = f.dwRGBBitCount, masks[4] = {f.dwRBitMask, f.dwGBitMask, f.dwBBitMask, f.dwRGBAlphaBitMask};
        auto channel = [](DWORD v, DWORD m) { if (!m) return 1.f; DWORD sh = 0; while (!((m >> sh) & 1)) ++sh; return float((v & m) >> sh) / float(m >> sh); };
        double sum[3] = {}, wsum = 0;
        if ((bits == 16 || bits == 32) && masks[0] && desc.dwWidth && desc.dwHeight) {
            for (DWORD y = 0; y < 16; ++y) for (DWORD x = 0; x < 16; ++x) {
                const unsigned char* row = static_cast<const unsigned char*>(desc.lpSurface) + size_t((y * 2 + 1) * desc.dwHeight / 32) * desc.lPitch;
                const DWORD px = (x * 2 + 1) * desc.dwWidth / 32;
                DWORD v = 0;
                if (bits == 32) memcpy(&v, row + px * 4, 4); else memcpy(&v, row + px * 2, 2);
                const float a = channel(v, masks[3]);
                for (int k = 0; k < 3; ++k) sum[k] += a * channel(v, masks[k]);
                wsum += a;
            }
        }
        texture->Unlock(nullptr);
        if (wsum > 0.) for (int k = 0; k < 3; ++k) c[k] = float(sum[k] / wsum);
    }
    if (cache.size() < 4096) cache[texture] = c;
    for (int k = 0; k < 3; ++k) out[k] = c[k];
    texture->Release();
    return true;
}
static void CollectGlow(IDirect3DDevice7* device, const void* vertices, DWORD stride, DWORD count, const WORD* indices, DWORD indexCount) {
    if (interior::look->glowLights <= 0 || !vertices || !count || stride < sizeof(TLVertex)) return;
    const CpuCamera camera = CpuCamera::Read();
    if (!camera.valid) return;
    float sum[3] = {}, col[3] = {}; int used = 0;
    for (DWORD k = 0; k < indexCount; ++k) {
        const WORD i = indices[k]; if (i >= count) continue;
        TLVertex v;
        if (!SafeCopy(&v, static_cast<const unsigned char*>(vertices) + size_t(i) * stride, sizeof(v))) return;
        float w[3];
        if (!(v.rhw > 0.f) || !camera.Unproject(v.x, v.y, v.rhw, 0.f, w)) continue;
        for (int j = 0; j < 3; ++j) sum[j] += w[j];
        col[0] += float((v.diffuse >> 16) & 0xff) / 255.f; col[1] += float((v.diffuse >> 8) & 0xff) / 255.f; col[2] += float(v.diffuse & 0xff) / 255.f;
        ++used;
    }
    if (!used) return;
    float tex[3] = {1.f, 1.f, 1.f};
    TextureColour(device, tex);
    Glow g = {{sum[0] / used, sum[1] / used - interior::look->glowLift, sum[2] / used}, {tex[0] * col[0] / used, tex[1] * col[1] / used, tex[2] * col[2] / used}, 1, interior::look->glowRange};
    const float merge2 = interior::look->glowMerge * interior::look->glowMerge;
    for (Glow& q : glowNow) {
        const float dx = q.p[0] - g.p[0], dy = q.p[1] - g.p[1], dz = q.p[2] - g.p[2];
        if (dx * dx + dy * dy + dz * dz <= merge2) {
            for (int k = 0; k < 3; ++k) { q.p[k] = (q.p[k] * q.n + g.p[k]) / float(q.n + 1); q.c[k] = (q.c[k] * q.n + g.c[k]) / float(q.n + 1); }
            ++q.n; return;
        }
    }
    if (glowNow.size() < 64) glowNow.push_back(g);
}
static void Glows(IDirect3DDevice7* device) {
    int wanted = interior::Inside() ? (std::max)(interior::look->glowLights, interior::look->shaftLights) : 0;
    if (interior::Inside() && interior::look->lightBudget > 0) {   // [interior] light_budget: after the flames
        wanted = (std::max)(0, (std::min)(wanted, interior::budgetLeft));
        interior::budgetLeft -= (std::min)(wanted, int(glowNow.size()));   // glowNow becomes glowLast below
    }
    glowLast.swap(glowNow);
    glowNow.clear();
    if (wanted <= 0 && glowActive <= 0) return;
    std::sort(glowLast.begin(), glowLast.end(), [](const Glow& a, const Glow& b) { return a.n > b.n; });
    const int base = sky_time::fireSlot + 40;
    int used = 0, highest = 0;
    for (int k = 0; k < (std::max)(wanted, glowActive); ++k) {
        const DWORD slot = DWORD(base + k);
        const float m = k < int(glowLast.size()) ? (std::max)(glowLast[k].c[0], (std::max)(glowLast[k].c[1], glowLast[k].c[2])) : 0.f;
        if (k < wanted && k < int(glowLast.size()) && m > 0.01f) {
            const Glow& g = glowLast[k];
            D3DLIGHT7 light = {};
            light.dltType = D3DLIGHT_POINT;
            light.dcvDiffuse = {g.c[0] / m, g.c[1] / m, g.c[2] / m, 1.f};
            light.dcvSpecular = {0.f, 0.f, 0.f, .4375f};   // the renderer's mark (rtx.bwMarkedLightIntensity)
            light.dvPosition = {std::round(g.p[0] * 2.f) / 2.f, std::round(g.p[1] * 2.f) / 2.f, std::round(g.p[2] * 2.f) / 2.f};
            light.dvRange = g.range * interior::rangeScale;
            light.dvAttenuation0 = 1.f;
            reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device, slot, &light);
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, slot, TRUE);
            ++used; highest = k + 1;
        } else if (k < glowActive) {
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, slot, FALSE);
        }
    }
    glowActive = highest;
    InterlockedExchange(&glowsLit, used);
    static LONG frames = 0;
    if (++frames % 600 == 0 && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"glow-lights\",\"frame\":%ld,\"glows\":%zu,\"lit\":%d", Frames, glowLast.size(), used);
        for (size_t k = 0; k < glowLast.size() && k < 12; ++k)
            fprintf(LogFile, ",\"g%zu\":[%.0f,%.0f,%.0f,%.2f,%.2f,%.2f,%d]", k, glowLast[k].p[0], glowLast[k].p[1], glowLast[k].p[2], glowLast[k].c[0], glowLast[k].c[1], glowLast[k].c[2], glowLast[k].n);
        fprintf(LogFile, "}\n"); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
// At BeginScene: last frame's flames become point lights (the most sprites first).
static void Light(IDirect3DDevice7* device) {
    // [interior] light_budget: the advisors' and the glass lights first (reserved from last frame's demand), then the
    // flames, then the shafts (Glows after the flames), then the lightmap lights (InteriorLook.inc).
    const bool budget = interior::Inside() && interior::look->lightBudget > 0;
    interior::budgetLeft = budget ? interior::look->lightBudget - (sky_time::ownLight > 0 ? 1 : 0) - interior::budgetFigures - interior::budgetGlass : (1 << 20);
    if (!budget) Glows(device);
    struct GlowsAfter { IDirect3DDevice7* d; bool on; ~GlowsAfter() { if (on) Glows(d); } } glowsAfter{device, budget};
    const int maxLights = (std::max)(sky_time::fireLights, interior::flameLights);
    if (maxLights <= 0) return;
    previous.swap(current);
    current.clear();
    std::sort(previous.begin(), previous.end(), [](const Point& a, const Point& b) { return a.n > b.n; });
    const float night = interior::Inside() ? 1.f : (std::min)(1.f, (std::max)(0.f, sky_time::Blend() - .5f));
    // [interior] flame_max (diagnostic, alt-capable): at most this many flame lights indoors (-1 = flame_lights).
    int wanted = interior::Inside() ? (interior::look->flameMax >= 0 ? (std::min)(interior::flameLights, interior::look->flameMax) : interior::flameLights) : sky_time::fireLights;
    int enabledFlames = 0;   // [interior] light_budget: real flame lights enabled so far (mirror images take none)
    int used = 0;
    for (int k = 0; k < maxLights; ++k) {
        const DWORD slot = DWORD(sky_time::fireSlot + k);
        if (k < wanted && k < int(previous.size()) && night > 0.f) {
            D3DLIGHT7 light = {};
            light.dltType = D3DLIGHT_POINT;
            // [interior] flame_colour / flame_range: the candles and torches indoors.
            const bool own = interior::Inside() && interior::look->flameColour[0] >= 0.f;
            const float* colour = own ? interior::look->flameColour : sky_time::fireColour;
            // [sky] fire_flicker=A (outdoors): the light follows the flame's own animation, this frame's sprite size x
            // brightness over its slow mean, within 1 -+ A (only the renderer's rtx.bwFireIntensity path reads the brightness).
            float flicker = 1.f;
            if (sky_time::fireFlicker > 0.f && !interior::Inside()) {
                const float cell = (std::max)(sky_time::fireMerge, 1.f);
                const long long key = (long long(std::floor(previous[k].p[0] / cell)) * 73856093LL) ^ (long long(std::floor(previous[k].p[1] / cell)) * 19349663LL) ^ (long long(std::floor(previous[k].p[2] / cell)) * 83492791LL);
                auto it = means.find(key);
                if (it == means.end() || Frames - it->second.frame > 30) it = means.insert_or_assign(key, Mean{previous[k].e, Frames}).first;
                Mean& m = it->second;
                m.e += (previous[k].e - m.e) * .05f; m.frame = Frames;
                if (m.e > 0.f) flicker = (std::min)(1.f + sky_time::fireFlicker, (std::max)(1.f - sky_time::fireFlicker, previous[k].e / m.e));
            }
            light.dcvDiffuse = {colour[0] * night * flicker, colour[1] * night * flicker, colour[2] * night * flicker, 1.f};
            light.dcvSpecular = {0.f, 0.f, 0.f, .4375f};   // the renderer's mark for these lights
            if (interior::Inside() && interior::look->flameRadius > 0.f) light.dcvSpecular.r = interior::look->flameRadius;   // sphere radius
            // Quantised to a quarter unit so a flickering flame stays one light in Remix.
            light.dvPosition = {std::round(previous[k].p[0] * 4.f) / 4.f, std::round((previous[k].p[1] + sky_time::fireLift) * 4.f) / 4.f, std::round(previous[k].p[2] * 4.f) / 4.f};
            light.dvRange = interior::Inside() && interior::look->flameRange > 0.f ? interior::look->flameRange * interior::rangeScale : sky_time::fireRange;
            // [interior] flame_pool (InteriorLook.inc): the range follows the pool of light the room's lightmaps show round the flame.
            if (interior::Inside() && (interior::look->flamePool > 0.f || interior::look->mirrorLights)) light.dvRange = interior_look::FlameRange(previous[k].p, light.dvRange);
            if (light.dvRange < 0.f) {   // [interior] mirror_lights: a flame's reflection
                reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, slot, FALSE);
                ++used; continue;
            }
            if (budget && enabledFlames >= interior::budgetLeft) {   // [interior] light_budget: no slot left for this flame
                reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, slot, FALSE);
                ++used; continue;
            }
            light.dvAttenuation0 = 1.f;
            reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device, slot, &light);
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, slot, TRUE);
            ++used; ++enabledFlames;
        } else if (k < active) {
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, slot, FALSE);
        }
    }
    active = used;
    if (budget) interior::budgetLeft -= enabledFlames;
    InterlockedExchange(&lit, budget ? enabledFlames : used);
    static LONG frames = 0;
    if (means.size() > 1024) means.clear();
    if (++frames % 600 == 0 && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"fire-lights\",\"frame\":%ld,\"flames\":%zu,\"lit\":%d,\"sprites\":%ld,\"skipped\":%ld,\"night\":%.2f", Frames, previous.size(), used, collected, skipped, night);
        for (size_t k = 0; k < previous.size() && k < 40; ++k)   // position, sprites, sprite size x brightness
            fprintf(LogFile, ",\"f%zu\":[%.1f,%.1f,%.1f,%d,%.3g]", k, previous[k].p[0], previous[k].p[1], previous[k].p[2], previous[k].n, previous[k].e);
        fprintf(LogFile, "}\n"); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
} // namespace fire_lights
// [effects] ring_light=1 (27 Nov 2026, engine "ring + gate"; user: the faint influence ring "slightly emissive of light"):
// the ring lights the ground, cliffs and things it passes over with a soft red glow. The ring's converted vertices (each
// frame, the drawn part only) are the nodes of a line: one node per distinct ground point (quantised to ring_light_snap
// units, fixed in the world, so the lights do not slide as the camera moves), each joined to its two nearest nodes within
// ring_light_link units. Every join is one capsule light (a cylinder: D3D spot light marked specular alpha 0.4375 with its
// radius in specular blue and its length in specular red, which the renderer turns into a cylinder light of radiance
// diffuse x rtx.bwRingLightIntensity / radius) from node to node, ring_light_height above the drawn ground at each end, so
// the capsules meet end to end in one continuous line of light. A node stays ring_light_keep frames after the ring last
// drew it (no popping at the screen edge); the ring_light_max joins nearest the camera are lit. Brightness ring_light_day
// by day, ring_light_night from full dusk (the game's sky blend 0 -> 1.5). Over the sea (drawn ground below 0.5) no node.
// ring_light_alt=G@A-B,... (camera frames, diagnostic): the brightness x G there. 0 = no lights (old).
namespace ring_light {
static float snap = 14.f, link = 60.f, height = 4.f, radius = .5f, dayGain = 1.f, nightGain = 1.f;
static int maxLights = 96, keepFrames = 120, slotBase = 400;
static LONG altFrom[32] = {}, altTo[32] = {}; static float altGain[32] = {}; static int altCount = 0;
struct Node { float x, z, ground; LONG frame; };
static std::unordered_map<long long, Node> nodes;
static SRWLOCK lock = SRWLOCK_INIT;
static int active = 0;
static LONG gathered = 0;
static float logged[4][6] = {}; static int loggedCount = 0;
static void Collect(float x, float z, float ground) {
    if (!(ground >= .5f)) return;   // over the sea: no light
    const float qx = std::round(x / snap) * snap, qz = std::round(z / snap) * snap;
    const float at = terrain_mesh::DrawnHeight(qx, qz);   // the node's own ground: the same every frame, whichever ring point fell in it
    if (std::isfinite(at)) ground = at;
    if (!(ground >= .5f)) return;
    const long long key = (long long(int(qx / snap)) << 32) ^ (long long(int(qz / snap)) & 0xffffffffLL);
    AcquireSRWLockExclusive(&lock);
    Node& n = nodes[key];
    n.x = qx; n.z = qz; n.ground = std::round(ground * 4.f) / 4.f; n.frame = Frames;
    ++gathered;
    ReleaseSRWLockExclusive(&lock);
}
static void Lights(IDirect3DDevice7* device) {
    if (!enabled) return;
    struct Join { float d2; int a, b; };
    static std::vector<Node> list; list.clear();
    static std::vector<Join> joins; joins.clear();
    float eye[3] = {0.f, 0.f, 0.f};
    const CpuCamera cam = CpuCamera::Read();
    if (cam.valid) for (int j = 0; j < 3; ++j) eye[j] = -(cam.t[0] * cam.inv[j] + cam.t[1] * cam.inv[3 + j] + cam.t[2] * cam.inv[6 + j]);
    float gain = dayGain + (nightGain - dayGain) * (std::min)(1.f, (std::max)(0.f, sky_time::Blend() / 1.5f));
    const LONG camera = bw_capture::CameraFrameNow();
    for (int k = 0; k < altCount; ++k) if (camera >= altFrom[k] && camera <= altTo[k]) gain *= altGain[k];
    AcquireSRWLockExclusive(&lock);
    for (auto it = nodes.begin(); it != nodes.end();) {
        if (Frames - it->second.frame > keepFrames) { it = nodes.erase(it); continue; }
        list.push_back(it->second); ++it;
    }
    const size_t total = nodes.size();
    ReleaseSRWLockExclusive(&lock);
    // Nodes in a fixed order (by position) so the joins do not depend on the map's order.
    std::sort(list.begin(), list.end(), [](const Node& p, const Node& q) { return p.x != q.x ? p.x < q.x : p.z < q.z; });
    // Each node joins its two nearest nodes (distinct x-z points closer than 0.5 snap are one).
    const float link2 = link * link;
    for (int i = 0; i < int(list.size()); ++i) {
        int best[2] = {-1, -1}; float bd[2] = {link2, link2};
        for (int j = 0; j < int(list.size()); ++j) {
            if (j == i) continue;
            const float dx = list[size_t(j)].x - list[size_t(i)].x, dz = list[size_t(j)].z - list[size_t(i)].z, d2 = dx * dx + dz * dz;
            if (d2 < .25f * snap * snap) continue;
            if (d2 < bd[0]) { bd[0] = d2; best[0] = j; }
        }
        // The second join goes the other way along the line (more than 90 degrees from the first), so a node is a link
        // in a chain, not a corner of a triangle of overlapping capsules.
        if (best[0] >= 0) {
            const float ax = list[size_t(best[0])].x - list[size_t(i)].x, az = list[size_t(best[0])].z - list[size_t(i)].z;
            for (int j = 0; j < int(list.size()); ++j) {
                if (j == i || j == best[0]) continue;
                const float dx = list[size_t(j)].x - list[size_t(i)].x, dz = list[size_t(j)].z - list[size_t(i)].z, d2 = dx * dx + dz * dz;
                if (d2 < .25f * snap * snap || dx * ax + dz * az >= 0.f) continue;
                if (d2 < bd[1]) { bd[1] = d2; best[1] = j; }
            }
        }
        for (int k = 0; k < 2; ++k) {
            if (best[k] < 0) continue;
            const int a = (std::min)(i, best[k]), b = (std::max)(i, best[k]);
            bool dup = false;
            for (const Join& q : joins) if (q.a == a && q.b == b) { dup = true; break; }
            if (dup) continue;
            const Node& p = list[size_t(a)]; const Node& q = list[size_t(b)];
            const float m[3] = {.5f * (p.x + q.x) - eye[0], .5f * (p.ground + q.ground) + height - eye[1], .5f * (p.z + q.z) - eye[2]};
            joins.push_back({m[0] * m[0] + m[1] * m[1] + m[2] * m[2], a, b});
        }
    }
    std::sort(joins.begin(), joins.end(), [](const Join& x, const Join& y) { return x.d2 < y.d2; });
    const bool on = !interior::Inside() && gain > 0.f;
    int used = 0;
    const DWORD rgb = influence_ring::colourSet ? influence_ring::colour : 0xff4646u;
    const float col[3] = {float((rgb >> 16) & 0xff) / 255.f, float((rgb >> 8) & 0xff) / 255.f, float(rgb & 0xff) / 255.f};
    loggedCount = 0;
    for (int k = 0; k < maxLights; ++k) {
        const DWORD slot = DWORD(sky_time::fireSlot + slotBase + k);
        if (on && k < int(joins.size())) {
            const Node& p = list[size_t(joins[size_t(k)].a)]; const Node& q = list[size_t(joins[size_t(k)].b)];
            const float A[3] = {p.x, p.ground + height, p.z}, B[3] = {q.x, q.ground + height, q.z};
            const float d[3] = {B[0] - A[0], B[1] - A[1], B[2] - A[2]};
            const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (!(len > .1f)) continue;
            D3DLIGHT7 light = {};
            light.dltType = D3DLIGHT_SPOT;
            light.dcvDiffuse = {col[0] * gain, col[1] * gain, col[2] * gain, 1.f};
            light.dcvSpecular = {len, 0.f, radius, .4375f};   // the renderer's mark: a cylinder (radius in blue, length in red)
            light.dvPosition = {.5f * (A[0] + B[0]), .5f * (A[1] + B[1]), .5f * (A[2] + B[2])};
            light.dvDirection = {d[0] / len, d[1] / len, d[2] / len};
            light.dvRange = (std::max)(link * 2.f, 50.f);
            light.dvAttenuation0 = 1.f;
            light.dvFalloff = 1.f;
            light.dvPhi = 3.f; light.dvTheta = 2.f;
            reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device, slot, &light);
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, slot, TRUE);
            if (loggedCount < 4) { float* g = logged[loggedCount++]; g[0] = A[0]; g[1] = A[1]; g[2] = A[2]; g[3] = B[0]; g[4] = B[1]; g[5] = B[2]; }
            used = k + 1;
        } else if (k < active) {
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, slot, FALSE);
        }
    }
    active = used;
    static LONG frames = 0;
    if (++frames % 600 == 0 && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"ring-lights\",\"frame\":%ld,\"camera_frame\":%ld,\"nodes\":%zu,\"joins\":%zu,\"lit\":%d,\"gain\":%.3f,\"points\":%ld,\"eye\":[%.1f,%.1f,%.1f],\"nearest\":[",
            Frames, camera, total, joins.size(), on ? (std::min)(int(joins.size()), maxLights) : 0, gain, InterlockedExchange(&gathered, 0), eye[0], eye[1], eye[2]);
        for (int k = 0; k < loggedCount; ++k) fprintf(LogFile, "%s[%.1f,%.1f,%.1f,%.1f,%.1f,%.1f]", k ? "," : "", logged[k][0], logged[k][1], logged[k][2], logged[k][3], logged[k][4], logged[k][5]);
        fprintf(LogFile, "]}\n"); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
} // namespace ring_light
// [effects] ring_glow=1 (28 Nov 2026, engine "ring light" round 2; user: the faint ring "slightly emissive of light"): the ring
// glows softly on the ground it stands on. The capsule lights (ring_light, 27 Nov) lit unevenly (a wash on buildings the ring
// passes close to, streaks on cliffs, almost nothing along the long arcs), so this draws the glow instead: each frame the
// ring's own bottom edge (the edges of its triangles whose two ends are both on the curtain's lowest row, laid on the ground)
// becomes a ribbon draped on the drawn ground, ring_glow_width units either side of the line, ring_glow_lift above it, with
// a soft profile across (0 at the edges, 1 on the line), drawn additive (SRCALPHA/ONE, no texture, vertex colour = the ring's
// colour) so the renderer adds it in display space (rtx.bwAdditiveDisplay): no light, no noise, the same light per unit
// length along the whole ring, and hidden by anything standing in front of it. Where the ground is steep across the line the
// ribbon is narrowed so its width along the surface stays ring_glow_width (no long smear down a cliff). Over the sea it fades
// out (drawn ground 0.5 -> 3). Only where and when the game draws the ring (no keep, so nothing pops when a keep expires);
// not indoors and not in 2001 raster frames (tour key 'colour game'). The glow follows the ring's own opacity (its vertex
// alpha against the draw's largest, or ring_glow_alpha_ref): the arcs the game hides where influence circles overlap (round
// the worship site inside the town's influence) stay dark; that hidden arc was the 27 Nov capsule lights' wash on the temple.
// Edges the game split at a clip are merged into the whole edge (no doubled glow). Each edge's ribbon is cached, so a moving
// camera rebuilds only new edges. The renderer's rtx.bwRingGlowThrough lets the glow show through the faint curtain (else
// only the side of the line nearer the camera shows). Strength ring_glow_day by day, ring_glow_night from full dusk (sky
// blend 0 -> 1.5), x ring_glow_alt=G@A-B,... in those camera frames (diagnostic); ring_glow_dump=F,... logs the edges
// (diagnostic). 0 = no glow (old).
namespace ring_glow {
static float width = 3.f, lift = .3f, dayGain = .1f, nightGain = .3f, step = 1.5f, quant = .5f;
static LONG altFrom[64] = {}, altTo[64] = {}; static float altGain[64] = {}; static int altCount = 0;
static LONG dumpAt[8] = {}; static int dumpCount = 0;
static SRWLOCK lock = SRWLOCK_INIT;
// This frame's ground edges: quantised end keys and the ring's opacity there (0..255: the largest vertex alpha of the ring
// triangles the edge belongs to). The game draws the boundary between overlapping influence circles (round a worship site
// inside a town's influence) with alpha 0; the glow follows the ring's own visibility, so those hidden arcs stay dark.
struct Seg { long long a, b; int w; bool operator<(const Seg& o) const { return a != o.a ? a < o.a : b != o.b ? b < o.b : w > o.w; } };
static std::vector<Seg> segments;
static LONG drawnFrame = -1, collectedDraws = 0, drawsLogged = 0, alphaMaxSeen = 0;
static float alphaRef = 0.f;   // ring_glow_alpha_ref: ring alpha (0..1) of a fully visible ring; 0 = each draw's largest alpha
static long long Key(int x, int z) { return (long long(x) << 32) ^ (long long(z) & 0xffffffffLL); }
static void Collect(D3DPRIMITIVETYPE type, const unsigned char* v, DWORD stride, DWORD count, const std::vector<unsigned char>& used, const WORD* indices, DWORD indexCount, DWORD colourOffset) {
    if (!enabled || BWTourGameColour || interior::Inside() || !count) return;
    static thread_local std::vector<float> h; h.assign(count, NAN);
    static thread_local std::vector<int> al; al.assign(count, 255);
    float lo = INFINITY, hi = -INFINITY;
    int drawMax = 0;
    for (DWORD i = 0; i < count; ++i) {
        if (!used[i]) continue;
        const float* p = reinterpret_cast<const float*>(v + size_t(i) * stride);
        float g = terrain_mesh::DrawnHeight(p[0], p[2]);
        g = std::isfinite(g) ? (std::max)(0.f, g) : 0.f;
        h[i] = p[1] - g;
        if (std::isfinite(h[i])) { lo = (std::min)(lo, h[i]); hi = (std::max)(hi, h[i]); }
        if (colourOffset) { al[i] = v[size_t(i) * stride + colourOffset + 3]; drawMax = (std::max)(drawMax, al[i]); }
    }
    if (!(hi >= lo)) return;
    if (colourOffset) { if (drawMax > alphaMaxSeen) InterlockedExchange(&alphaMaxSeen, drawMax); } else drawMax = 255;
    const float ref = alphaRef > 0.f ? alphaRef * 255.f : float(drawMax);
    if (!(ref > 0.f)) return;
    const float cut = lo + (std::max)(.5f, .3f * (hi - lo));   // the curtain's lowest row
    const DWORD n = indices ? indexCount : count;
    auto at = [&](DWORD k) -> DWORD { return indices ? DWORD(indices[k]) : k; };
    std::vector<Seg> found;
    auto edge = [&](DWORD a, DWORD b, int tri) {
        if (a >= count || b >= count || !used[a] || !used[b] || !(h[a] <= cut && h[b] <= cut)) return;
        const float* p = reinterpret_cast<const float*>(v + size_t(a) * stride);
        const float* q = reinterpret_cast<const float*>(v + size_t(b) * stride);
        const long long ka = Key(int(std::lround(p[0] / quant)), int(std::lround(p[2] / quant)));
        const long long kb = Key(int(std::lround(q[0] / quant)), int(std::lround(q[2] / quant)));
        if (ka == kb) return;
        const int w = (std::min)(255, int(float(tri) * 255.f / ref + .5f));
        found.push_back({(std::min)(ka, kb), (std::max)(ka, kb), w});
    };
    auto tri = [&](DWORD x, DWORD y, DWORD z) {
        if (x >= count || y >= count || z >= count) return;
        const int m = (std::max)(al[x], (std::max)(al[y], al[z]));
        edge(x, y, m); edge(y, z, m); edge(z, x, m);
    };
    if (type == D3DPT_TRIANGLELIST) for (DWORD k = 0; k + 2 < n; k += 3) tri(at(k), at(k + 1), at(k + 2));
    else if (type == D3DPT_TRIANGLESTRIP) for (DWORD k = 0; k + 2 < n; ++k) tri(at(k), at(k + 1), at(k + 2));
    else if (type == D3DPT_TRIANGLEFAN) for (DWORD k = 1; k + 1 < n; ++k) tri(at(0), at(k), at(k + 1));
    AcquireSRWLockExclusive(&lock);
    segments.insert(segments.end(), found.begin(), found.end());
    ++collectedDraws;
    ReleaseSRWLockExclusive(&lock);
}
struct GlowVertex { float x, y, z; DWORD diffuse; };
static constexpr int Across = 9;   // vertices across the ribbon
static std::vector<GlowVertex> mesh; static std::vector<float> meshAlpha, meshY; static std::vector<WORD> meshIndices;
static unsigned long long meshHash = 0; static int meshStep = -1; static DWORD meshColour = 0;
static double buildMs = 0.; static LONG builds = 0, pieceBuilds = 0;
// One edge's ribbon, cached by its two ends and their directions (quantised), so a ring that only grows or shrinks at the
// screen edge as the camera moves rebuilds only its new edges.
struct PieceKey { long long a, b; int pa, pb, wa, wb; bool operator==(const PieceKey& o) const { return a == o.a && b == o.b && pa == o.pa && pb == o.pb && wa == o.wa && wb == o.wb; } };
struct PieceHash { size_t operator()(const PieceKey& k) const { unsigned long long h = 1469598103934665603ull; for (unsigned long long v : {(unsigned long long)k.a, (unsigned long long)k.b, (unsigned long long)(unsigned)k.pa, (unsigned long long)(unsigned)k.pb, (unsigned long long)(unsigned)(k.wa * 64 + k.wb)}) h = (h ^ v) * 1099511628211ull; return size_t(h); } };
struct Piece { std::vector<float> xyza; int rows = 0; LONG used = 0; };
static std::unordered_map<PieceKey, Piece, PieceHash> pieces;
static void MakePiece(Piece& out, float ax, float az, float bx, float bz, const float pa[2], const float pb[2], float wa, float wb) {
    static float across[Across], profile[Across];
    static bool ready = false;
    if (!ready) {   // a soft bell across: 1 on the line, 0.5 at 0.42 x width, 0 at the edges
        for (int j = 0; j < Across; ++j) { const float a = -1.f + 2.f * float(j) / float(Across - 1); across[j] = a; profile[j] = (j == 0 || j == Across - 1) ? 0.f : std::exp(-(a / .5f) * (a / .5f)); }
        ready = true;
    }
    const float dx = bx - ax, dz = bz - az, len = std::sqrt(dx * dx + dz * dz);
    const int m = (std::max)(1, int(std::ceil(len / step)));
    out.rows = m + 1; out.xyza.clear(); out.xyza.reserve(size_t(m + 1) * Across * 4);
    for (int i = 0; i <= m; ++i) {
        const float f = float(i) / float(m);
        const float cx = ax + dx * f, cz = az + dz * f;
        float px = pa[0] + (pb[0] - pa[0]) * f, pz = pa[1] + (pb[1] - pa[1]) * f;
        const float pl = std::sqrt(px * px + pz * pz); if (pl > 1e-4f) { px /= pl; pz /= pl; } else { px = pa[0]; pz = pa[1]; }
        float hc = terrain_mesh::DrawnHeight(cx, cz);
        const float fade = (std::isfinite(hc) ? (std::min)(1.f, (std::max)(0.f, (hc - .5f) / 2.5f)) : 0.f) * (wa + (wb - wa) * f);
        if (!std::isfinite(hc)) hc = 0.f;
        float side[2] = {1.f, 1.f};   // narrowed where the ground is steep across the line
        for (int k = 0; k < 2; ++k) {
            const float sg = k ? 1.f : -1.f;
            const float he = terrain_mesh::DrawnHeight(cx + px * width * sg, cz + pz * width * sg);
            if (std::isfinite(he)) side[k] = width / std::sqrt(width * width + (he - hc) * (he - hc));
        }
        for (int j = 0; j < Across; ++j) {
            const float o = across[j] * width * (across[j] < 0.f ? side[0] : across[j] > 0.f ? side[1] : 1.f);
            const float x = cx + px * o, z = cz + pz * o;
            float y = j == Across / 2 ? hc : terrain_mesh::DrawnHeight(x, z);
            if (!std::isfinite(y)) y = hc;
            out.xyza.push_back(x); out.xyza.push_back((std::max)(0.f, y) + lift); out.xyza.push_back(z); out.xyza.push_back(profile[j] * fade);
        }
    }
    ++pieceBuilds;
}
static void Build(const std::vector<Seg>& segs, LONG frame) {
    LARGE_INTEGER t0, t1, fq; QueryPerformanceCounter(&t0);
    mesh.clear(); meshAlpha.clear(); meshY.clear(); meshIndices.clear();
    struct NodeG { float x, z, tx, tz; int n; float w; };
    std::unordered_map<long long, int> index; std::vector<NodeG> nodes;
    auto node = [&](long long k) -> int {
        auto it = index.find(k); if (it != index.end()) return it->second;
        const int x = int(k >> 32), z = int(int32_t(k & 0xffffffffLL));
        nodes.push_back({float(x) * quant, float(z) * quant, 0.f, 0.f, 0, 0.f}); index[k] = int(nodes.size()) - 1; return int(nodes.size()) - 1;
    };
    std::vector<std::pair<int, int>> s; s.reserve(segs.size());
    for (const auto& e : segs) s.push_back({node(e.a), node(e.b)});
    // Each node's direction along the line: its edges' directions summed, each turned to agree with the first.
    for (const auto& e : s) {
        NodeG& a = nodes[size_t(e.first)]; NodeG& b = nodes[size_t(e.second)];
        float dx = b.x - a.x, dz = b.z - a.z; const float l = std::sqrt(dx * dx + dz * dz); if (!(l > 1e-4f)) continue; dx /= l; dz /= l;
        for (NodeG* m : {&a, &b}) {
            if (m->n == 0) { m->tx = dx; m->tz = dz; }
            else if (m->tx * dx + m->tz * dz >= 0.f) { m->tx += dx; m->tz += dz; } else { m->tx -= dx; m->tz -= dz; }
            ++m->n;
        }
    }
    // Each node's ring opacity: the mean of its edges' (a visible arc fades out over half an edge where a hidden one begins).
    for (size_t k = 0; k < s.size(); ++k) { nodes[size_t(s[k].first)].w += float(segs[k].w) / 255.f; nodes[size_t(s[k].second)].w += float(segs[k].w) / 255.f; }
    for (NodeG& m : nodes) if (m.n > 0) m.w /= float(m.n);
    for (NodeG& m : nodes) { const float l = std::sqrt(m.tx * m.tx + m.tz * m.tz); if (l > 1e-4f) { m.tx /= l; m.tz /= l; } else { m.tx = 1.f; m.tz = 0.f; } }
    for (size_t k = 0; k < s.size(); ++k) {
        const NodeG& a = nodes[size_t(s[k].first)]; const NodeG& b = nodes[size_t(s[k].second)];
        const float dx = b.x - a.x, dz = b.z - a.z, len = std::sqrt(dx * dx + dz * dz);
        if (!(len > 1e-3f) || len > 80.f) continue;
        float pa[2] = {-a.tz, a.tx}, pb[2] = {-b.tz, b.tx};
        if (pa[0] * pb[0] + pa[1] * pb[1] < 0.f) { pb[0] = -pb[0]; pb[1] = -pb[1]; }
        if (a.w <= 0.f && b.w <= 0.f) continue;   // a hidden arc
        const int wa = int(std::lround(a.w * 32.f)), wb = int(std::lround(b.w * 32.f));
        const PieceKey key{segs[k].a, segs[k].b, int(std::lround(std::atan2(pa[1], pa[0]) * 2000.f)), int(std::lround(std::atan2(pb[1], pb[0]) * 2000.f)), wa, wb};
        Piece& p = pieces[key];
        if (!p.rows) MakePiece(p, a.x, a.z, b.x, b.z, pa, pb, float(wa) / 32.f, float(wb) / 32.f);
        p.used = frame;
        if (mesh.size() + size_t(p.rows) * Across > 65000) break;
        const WORD base = WORD(mesh.size());
        for (size_t i = 0; i + 3 < p.xyza.size(); i += 4) {
            mesh.push_back({p.xyza[i], p.xyza[i + 1], p.xyza[i + 2], 0u}); meshY.push_back(p.xyza[i + 1]); meshAlpha.push_back(p.xyza[i + 3]);
        }
        for (int i = 1; i < p.rows; ++i) {
            const WORD r0 = WORD(base + (i - 1) * Across), r1 = WORD(base + i * Across);
            for (int j = 0; j < Across - 1; ++j) {
                meshIndices.push_back(WORD(r0 + j)); meshIndices.push_back(WORD(r1 + j)); meshIndices.push_back(WORD(r1 + j + 1));
                meshIndices.push_back(WORD(r0 + j)); meshIndices.push_back(WORD(r1 + j + 1)); meshIndices.push_back(WORD(r0 + j + 1));
            }
        }
    }
    if (pieces.size() > 4096) for (auto it = pieces.begin(); it != pieces.end();) { if (frame - it->second.used > 600) it = pieces.erase(it); else ++it; }
    QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&fq);
    buildMs += double(t1.QuadPart - t0.QuadPart) * 1000. / double(fq.QuadPart); ++builds;
}
static void Draw(IDirect3DDevice7* d) {
    if (!enabled) return;
    std::vector<Seg> segs;
    AcquireSRWLockExclusive(&lock);
    segs.swap(segments);
    ReleaseSRWLockExclusive(&lock);
    if (segs.empty() || BWTourGameColour || interior::Inside()) return;
    const LONG frame = InterlockedCompareExchange(&Frames, 0, 0);
    if (frame == drawnFrame) return;
    drawnFrame = frame;
    const CpuCamera cam = CpuCamera::Read();
    if (!cam.valid) return;
    std::sort(segs.begin(), segs.end());   // per edge the largest opacity first
    segs.erase(std::unique(segs.begin(), segs.end(), [](const Seg& x, const Seg& y) { return x.a == y.a && x.b == y.b; }), segs.end());
    {   // Where the game clipped its ring strip (screen edge), a part of an edge comes as well as the whole: an edge lying
        // along a longer one (both ends within 0.6 unit of it) is left out, so no stretch of ground gets the glow twice.
        auto X = [](long long k) { return float(int(k >> 32)) * quant; };
        auto Z = [](long long k) { return float(int(int32_t(k & 0xffffffffLL))) * quant; };
        auto on = [&](float px, float pz, const Seg& t) {
            const float ax = X(t.a), az = Z(t.a), dx = X(t.b) - ax, dz = Z(t.b) - az, l2 = dx * dx + dz * dz;
            if (!(l2 > 1e-6f)) return false;
            const float f = ((px - ax) * dx + (pz - az) * dz) / l2;
            if (f < -.02f || f > 1.02f) return false;
            const float ex = ax + dx * f - px, ez = az + dz * f - pz;
            return ex * ex + ez * ez < .36f;
        };
        std::vector<char> drop(segs.size(), 0);
        for (size_t i = 0; i < segs.size(); ++i) {
            const float li = (X(segs[i].b) - X(segs[i].a)) * (X(segs[i].b) - X(segs[i].a)) + (Z(segs[i].b) - Z(segs[i].a)) * (Z(segs[i].b) - Z(segs[i].a));
            for (size_t j = 0; j < segs.size() && !drop[i]; ++j) {
                if (j == i || drop[j]) continue;
                const float lj = (X(segs[j].b) - X(segs[j].a)) * (X(segs[j].b) - X(segs[j].a)) + (Z(segs[j].b) - Z(segs[j].a)) * (Z(segs[j].b) - Z(segs[j].a));
                if (lj <= li) continue;
                if (on(X(segs[i].a), Z(segs[i].a), segs[j]) && on(X(segs[i].b), Z(segs[i].b), segs[j])) { drop[i] = 1; if (segs[i].w > segs[j].w) segs[j].w = segs[i].w; }
            }
        }
        size_t o = 0;
        for (size_t i = 0; i < segs.size(); ++i) if (!drop[i]) segs[o++] = segs[i];
        segs.resize(o);
    }
    unsigned long long hash = 1469598103934665603ull;
    for (const auto& e : segs) { hash = (hash ^ (unsigned long long)e.a) * 1099511628211ull; hash = (hash ^ (unsigned long long)e.b) * 1099511628211ull; hash = (hash ^ (unsigned long long)(e.w >> 3)) * 1099511628211ull; }
    if (hash != meshHash) { Build(segs, frame); meshHash = hash; meshStep = -1; }
    if (mesh.empty() || meshIndices.empty()) return;
    float gain = dayGain + (nightGain - dayGain) * (std::min)(1.f, (std::max)(0.f, sky_time::Blend() / 1.5f));
    const LONG camera = bw_capture::CameraFrameNow();
    for (int k = 0; k < altCount; ++k) if (camera >= altFrom[k] && camera <= altTo[k]) gain *= altGain[k];
    // The strength in steps of 1/200. Remix keeps a mesh whose positions, indices and texture coordinates are unchanged
    // (rtx.geometryGenerationHashRuleString has no vertex colours) and would not see new colours, so each step also
    // raises the ribbon by 1/10000 unit x the step (at most 0.08), which makes it a new mesh for Remix.
    const int stepNow = (std::min)(800, int(std::lround(gain * 200.f)));
    if (stepNow <= 0) return;
    const DWORD rgb = (influence_ring::colourSet ? influence_ring::colour : 0xff4646u) & 0xffffffu;
    if (stepNow != meshStep || rgb != meshColour) {
        const float g = float(stepNow) / 200.f, nudge = 1e-4f * float(stepNow);
        for (size_t i = 0; i < mesh.size(); ++i) {
            const float a = (std::min)(1.f, meshAlpha[i] * g);
            mesh[i].diffuse = (DWORD(a * 255.f + .5f) << 24) | rgb;
            mesh[i].y = meshY[i] + nudge;
        }
        meshStep = stepNow; meshColour = rgb;
    }
    D3DMATRIX world0, view, projection;
    if (FAILED(d->GetTransform(D3DTRANSFORMSTATE_WORLD, &world0)) || FAILED(d->GetTransform(D3DTRANSFORMSTATE_VIEW, &view)) ||
        FAILED(d->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &projection))) return;
    const D3DRENDERSTATETYPE keys[11] = {D3DRENDERSTATE_LIGHTING, D3DRENDERSTATE_CULLMODE, D3DRENDERSTATE_ALPHABLENDENABLE, D3DRENDERSTATE_SRCBLEND,
        D3DRENDERSTATE_DESTBLEND, D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_ZWRITEENABLE, D3DRENDERSTATE_ZFUNC, D3DRENDERSTATE_ALPHATESTENABLE,
        D3DRENDERSTATE_TEXTUREFACTOR, D3DRENDERSTATE_FOGENABLE};
    const DWORD want[11] = {FALSE, D3DCULL_NONE, TRUE, D3DBLEND_SRCALPHA, D3DBLEND_ONE, TRUE, FALSE, D3DCMP_LESSEQUAL, FALSE, 0xFFFFFFFFu, FALSE};
    DWORD was[11] = {};
    for (int k = 0; k < 11; ++k) { d->GetRenderState(keys[k], &was[k]); d->SetRenderState(keys[k], want[k]); }
    DWORD stage[6] = {};
    d->GetTextureStageState(0, D3DTSS_COLOROP, &stage[0]); d->GetTextureStageState(0, D3DTSS_COLORARG2, &stage[1]);
    d->GetTextureStageState(0, D3DTSS_ALPHAOP, &stage[2]); d->GetTextureStageState(0, D3DTSS_ALPHAARG2, &stage[3]);
    d->GetTextureStageState(1, D3DTSS_COLOROP, &stage[4]); d->GetTextureStageState(1, D3DTSS_ALPHAOP, &stage[5]);
    IDirectDrawSurface7* texture = nullptr; d->GetTexture(0, &texture);
    d->SetTexture(0, nullptr);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2); d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2); d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE); d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    D3DMATRIX identity = {}; identity._11 = identity._22 = identity._33 = identity._44 = 1;
    D3DMATRIX cpuView = cam.View(), cpuProjection = cam.Projection();
    d->SetTransform(D3DTRANSFORMSTATE_WORLD, &identity); d->SetTransform(D3DTRANSFORMSTATE_VIEW, &cpuView);
    reinterpret_cast<TransformFn>(OriginalTable[11])(d, D3DTRANSFORMSTATE_PROJECTION, &cpuProjection);
    const HRESULT hr = reinterpret_cast<IndexedFn>(OriginalTable[26])(d, D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_DIFFUSE, mesh.data(), DWORD(mesh.size()),
        meshIndices.data(), DWORD(meshIndices.size()), 0);
    d->SetTransform(D3DTRANSFORMSTATE_WORLD, &world0); d->SetTransform(D3DTRANSFORMSTATE_VIEW, &view);
    reinterpret_cast<TransformFn>(OriginalTable[11])(d, D3DTRANSFORMSTATE_PROJECTION, &projection);
    d->SetTexture(0, texture); if (texture) texture->Release();
    d->SetTextureStageState(0, D3DTSS_COLOROP, stage[0]); d->SetTextureStageState(0, D3DTSS_COLORARG2, stage[1]);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, stage[2]); d->SetTextureStageState(0, D3DTSS_ALPHAARG2, stage[3]);
    d->SetTextureStageState(1, D3DTSS_COLOROP, stage[4]); d->SetTextureStageState(1, D3DTSS_ALPHAOP, stage[5]);
    for (int k = 10; k >= 0; --k) d->SetRenderState(keys[k], was[k]);
    for (int k = 0; k < dumpCount; ++k) if (camera == dumpAt[k] && LogFile) {   // ring_glow_dump: the segments (diagnostic)
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"ring-glow-dump\",\"camera_frame\":%ld,\"segments\":[", camera);
        for (size_t i = 0; i < segs.size(); ++i) {
            const float ax = float(int(segs[i].a >> 32)) * quant, az = float(int(int32_t(segs[i].a & 0xffffffffLL))) * quant;
            const float bx = float(int(segs[i].b >> 32)) * quant, bz = float(int(int32_t(segs[i].b & 0xffffffffLL))) * quant;
            fprintf(LogFile, "%s[%.1f,%.1f,%.1f,%.1f,%.1f,%d]", i ? "," : "", ax, az, bx, bz, terrain_mesh::DrawnHeight(ax, az), segs[i].w);
        }
        fprintf(LogFile, "]}\n"); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    if (LogFile && (++drawsLogged == 1 || drawsLogged % 600 == 0)) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"ring-glow\",\"frame\":%ld,\"camera_frame\":%ld,\"draws\":%ld,\"segments\":%zu,\"vertices\":%zu,\"triangles\":%zu,\"gain\":%.3f,\"hr\":\"%08lx\",\"builds\":%ld,\"pieces\":%ld,\"build_ms\":%.3f,\"alpha_max\":%ld}\n",
            frame, camera, InterlockedExchange(&collectedDraws, 0), segs.size(), mesh.size(), meshIndices.size() / 3, gain, (unsigned long)hr, builds, pieceBuilds, builds ? buildMs / builds : 0., alphaMaxSeen);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
} // namespace ring_glow
// [sky] ground_mist=3 (7 Dec 2026): soft mist. The game's mist objects (scripted CREATE_MIST: Mist.cpp, class
// vtable 0x8EB640, kept in a list at [[0xD0195C]+0x205C24], next at +0x50; scale +0x2C, colour ARGB +0x30, height
// factor +0x34, the drawn L3D object at +0x28 with its position at +0x38) are left undrawn and sent to the renderer
// as data lights (point lights with specular alpha 0.5625; rtx.bwSoftMist draws each as a Gaussian fog volume).
// A mist is sent only while the game draws it (its draw seen within soft_mist_seen frames; 0 = always), so the
// game's own culling and distance limits still decide where mist is. The mist draw itself is the hemisphere of
// mist.l3d (radius 20, height 20, times the scale).
namespace soft_mist {
struct Mist { DWORD object = 0, mesh = 0; float p[3] = {}, scale = 1.f, heightFactor = 1.f; DWORD colour = 0; LONG seen = -100000; };
static std::vector<Mist> mists;
static int active = 0;
static volatile LONG sent = 0, dropped = 0, listed = 0;
static int slot = 128, maxCount = 64;
static LONG seenFrames = 30;
static float sizeFactor = 1.f, heightScale = 1.f;
// [sky] soft_mist_rule=N (8 Dec 2026): how the renderer lights the mist, sent as the data lights' specular red:
// 0 = rtx.bwSoftMistLight decides (default), 1 = fixed sky/sun amounts (old), 2 = the scene's own light.
// soft_mist_opacity=F: the most a mist hides (specular green; 0 = rtx.bwSoftMistMaxOpacity). soft_mist_density=F:
// the game's density times F (1 = as before). soft_mist_alt=R:D:O@A-B,... (diagnostic): rule R, density D, opacity O
// in these camera frames instead.
struct Look { float rule = 0.f, density = 1.f, opacity = 0.f; };
static Look base;
static Look altLook[32]; static LONG altFrom[32] = {}, altTo[32] = {}; static int altCount = 0;
static Look Now() {
    if (altCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < altCount; ++k) if (camera >= altFrom[k] && camera <= altTo[k]) return altLook[k];
    }
    return base;
}
static void Read() {
    std::vector<Mist> next;
    DWORD g = 0, head = 0;
    if (!SafeCopy(&g, reinterpret_cast<const void*>(0x00d0195c), 4) || !g || !SafeCopy(&head, reinterpret_cast<const void*>(uintptr_t(g) + 0x205c24), 4)) { mists.clear(); return; }
    for (int guard = 0; head && guard < 1024; ++guard) {
        DWORD v[14] = {};
        if (!SafeCopy(v, reinterpret_cast<const void*>(uintptr_t(head)), sizeof(v)) || v[0] != 0x008eb640u) break;
        Mist m; m.object = head; m.mesh = v[0x28 / 4];
        memcpy(&m.scale, &v[0x2c / 4], 4); m.colour = v[0x30 / 4]; memcpy(&m.heightFactor, &v[0x34 / 4], 4);
        float p[3] = {};
        if (m.mesh && SafeCopy(p, reinterpret_cast<const void*>(uintptr_t(m.mesh) + 0x38), 12) && std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2])) {
            for (int k = 0; k < 3; ++k) m.p[k] = p[k];
            for (const Mist& o : mists) if (o.object == m.object) { m.seen = o.seen; break; }
            if (std::isfinite(m.scale) && m.scale > 0.f && m.scale < 100.f) next.push_back(m);
        }
        DWORD link = 0;
        if (!SafeCopy(&link, reinterpret_cast<const void*>(uintptr_t(head) + 0x50), 4)) break;
        head = link;
    }
    mists.swap(next);
    InterlockedExchange(&listed, LONG(mists.size()));
}
static float Radius(const Mist& m) { return 20.f * m.scale * sizeFactor; }
// A mist draw (the game's own): the mist it belongs to is marked as drawn. true if it is one of the list's mists.
static bool Seen(const void* vertices, DWORD count, DWORD fvf, bool anyMist) {
    const DWORD stride = TlStride(fvf);
    if (!stride || !vertices || !count || mists.empty()) return !anyMist;
    const CpuCamera camera = CpuCamera::Read();
    if (!camera.valid) return !anyMist;
    float sum[3] = {}; int n = 0;
    for (DWORD k = 0; k < count && k < 4096; ++k) {
        TLVertex v;
        if (!SafeCopy(&v, static_cast<const unsigned char*>(vertices) + size_t(k) * stride, sizeof(v)) || !(v.rhw > 0.f)) continue;
        float w[3];
        if (!camera.Unproject(v.x, v.y, v.rhw, 0.f, w)) continue;
        for (int j = 0; j < 3; ++j) sum[j] += w[j];
        ++n;
    }
    if (!n) return !anyMist;
    for (float& s : sum) s /= float(n);
    Mist* best = nullptr; float bestD = 1e30f;
    for (Mist& m : mists) {
        const float dx = m.p[0] - sum[0], dy = m.p[1] - sum[1], dz = m.p[2] - sum[2], d = dx * dx + dy * dy + dz * dz;
        if (d < bestD) { bestD = d; best = &m; }
    }
    if (!best) return !anyMist;
    const float reach = 2.f * Radius(*best) + 20.f;
    if (bestD > reach * reach) return !anyMist;
    best->seen = Frames;
    return true;
}
// [sky] ground_mist_vb: a mist draw through the vertex buffer, at this world point (its vertices' centre).
static void SeenAt(const float w[3]) {
    Mist* best = nullptr; float bestD = 1e30f;
    for (Mist& m : mists) {
        const float dx = m.p[0] - w[0], dy = m.p[1] - w[1], dz = m.p[2] - w[2], d = dx * dx + dy * dy + dz * dz;
        if (d < bestD) { bestD = d; best = &m; }
    }
    if (!best) return;
    const float reach = 2.f * Radius(*best) + 20.f;
    if (bestD <= reach * reach) best->seen = Frames;
}
// The centre of a vertex-buffer draw's used vertices in world space (positions x the world transform).
static bool VbCentre(IDirect3DDevice7* device, IDirect3DVertexBuffer7* buffer, DWORD start, const WORD* indices, DWORD indexCount, float out[3]) {
    D3DVERTEXBUFFERDESC vd = {}; vd.dwSize = sizeof(vd); void* data = nullptr; DWORD size = 0;
    if (!buffer || !indices || !indexCount || FAILED(buffer->GetVertexBufferDesc(&vd)) || (vd.dwFVF & D3DFVF_POSITION_MASK) != D3DFVF_XYZ) return false;
    DWORD stride = 12; if (vd.dwFVF & D3DFVF_NORMAL) stride += 12; if (vd.dwFVF & D3DFVF_DIFFUSE) stride += 4; if (vd.dwFVF & D3DFVF_SPECULAR) stride += 4;
    stride += 8 * ((vd.dwFVF & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT);
    if (FAILED(buffer->Lock(DDLOCK_READONLY | DDLOCK_WAIT, &data, &size)) || !data) return false;
    double c[3] = {}; DWORD n = 0;
    for (DWORD k = 0; k < indexCount; ++k) {
        const DWORD i = start + indices[k];
        if (i >= vd.dwNumVertices) continue;
        const float* v = reinterpret_cast<const float*>(static_cast<const unsigned char*>(data) + size_t(i) * stride);
        for (int j = 0; j < 3; ++j) c[j] += v[j];
        ++n;
    }
    buffer->Unlock();
    if (!n) return false;
    D3DMATRIX m = {};
    if (FAILED(device->GetTransform(D3DTRANSFORMSTATE_WORLD, &m))) return false;
    const float x = float(c[0] / n), y = float(c[1] / n), z = float(c[2] / n);
    out[0] = x * m._11 + y * m._21 + z * m._31 + m._41;
    out[1] = x * m._12 + y * m._22 + z * m._32 + m._42;
    out[2] = x * m._13 + y * m._23 + z * m._33 + m._43;
    return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}
// Camera-facing mist hemispheres extend below the actual smoke emitter and
// rotate during pans. Match to the original scripted base by bounds, scale and
// alpha instead of treating the bottom of the dome as ground. Suppress the
// original even on a failed read. Only restore dark smoke, not pale sea fog.
static D3DLIGHT7 wisps[16] = {};
static int pending = 0;
static void Wisp(IDirect3DDevice7* device, IDirect3DVertexBuffer7* buffer, DWORD start, DWORD count) {
    if (!buffer || count != 26 || pending >= 16) return;
    D3DVERTEXBUFFERDESC vd = {}; vd.dwSize = sizeof(vd);
    D3DMATRIX m = {};
    D3DMATERIAL7 mat = {};
    if (FAILED(buffer->GetVertexBufferDesc(&vd)) || (vd.dwFVF & D3DFVF_POSITION_MASK) != D3DFVF_XYZ ||
        (vd.dwFVF & 0xffff0000u) || count > vd.dwNumVertices || start > vd.dwNumVertices - count ||
        FAILED(device->GetTransform(D3DTRANSFORMSTATE_WORLD, &m)) || FAILED(device->GetMaterial(&mat))) return;
    if (!(mat.diffuse.a > 0.f && mat.diffuse.a <= 1.f)) return;
    const DWORD stride = 12 + ((vd.dwFVF & D3DFVF_NORMAL) ? 12 : 0) + ((vd.dwFVF & D3DFVF_DIFFUSE) ? 4 : 0)
        + ((vd.dwFVF & D3DFVF_SPECULAR) ? 4 : 0) + 8 * ((vd.dwFVF & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT);
    DWORD bytes = 0; void* data = nullptr;
    if (FAILED(buffer->Lock(DDLOCK_READONLY | DDLOCK_WAIT, &data, &bytes))) return;
    float lo[3] = {1e6f,1e6f,1e6f}, hi[3] = {-1e6f,-1e6f,-1e6f};
    bool valid = data && start + count <= bytes / stride;
    for (DWORD i = 0; valid && i < count; ++i) {
        const auto* v = reinterpret_cast<const float*>(static_cast<const unsigned char*>(data) + size_t(start + i) * stride);
        const float p[] = {v[0]*m._11 + v[1]*m._21 + v[2]*m._31 + m._41,
                           v[0]*m._12 + v[1]*m._22 + v[2]*m._32 + m._42,
                           v[0]*m._13 + v[1]*m._23 + v[2]*m._33 + m._43};
        for (int j = 0; j < 3; ++j) {
            if (!(fabsf(p[j]) < 1e6f)) valid = false;
            lo[j] = (std::min)(lo[j],p[j]); hi[j] = (std::max)(hi[j],p[j]);
        }
    }
    buffer->Unlock();
    if (!valid) return;
    const float halfWidth = .5f * (hi[0] - lo[0]);
    const float halfHeight = .5f * (hi[1] - lo[1]);
    const float halfDepth = .5f * (hi[2] - lo[2]);
    const float extent = (std::max)(halfWidth, (std::max)(halfHeight, halfDepth));
    const Mist* match = nullptr;
    float score = 1.f;
    for (const Mist& mist : mists) {
        const float r = 20.f * mist.scale;
        const float da = float(mist.colour >> 24) / 255.f - mat.diffuse.a;
        if (fabsf(da) > .02f || extent < .75f*r || extent > 1.2f*r) continue;
        const float dx = .5f*(hi[0] + lo[0]) - mist.p[0];
        const float dy = .5f*(hi[1] + lo[1]) - mist.p[1];
        const float dz = .5f*(hi[2] + lo[2]) - mist.p[2];
        const float error = fabsf(extent - r) / r + (dx*dx + dy*dy + dz*dz) / (r*r);
        if (error < score) { match = &mist; score = error; }
    }
    if (!match || ((match->colour & 0x00808080u) != 0)) return;
    for (int j = 0; j < pending; ++j) {
        const auto& p = wisps[j].dvPosition;
        if (p.x == match->p[0] && p.y == match->p[1] && p.z == match->p[2]) return;
    }
    D3DLIGHT7 light = {};
    light.dltType = D3DLIGHT_POINT;
    light.dvPosition = {match->p[0], match->p[1], match->p[2]};
    light.dvRange = (std::min)(Radius(*match), 20.f);
    light.dcvAmbient = {light.dvRange, .105f * mat.diffuse.a, 0.f, 0.f};
    // A small scattering contribution preserves the original warm smoke hue
    // without turning the brown particles white under the composite's sky fill.
    const DWORD rgb = match->colour;
    const float scatter = .04f / 255.f;
    light.dcvDiffuse = {float((rgb >> 16) & 255u)*scatter, float((rgb >> 8) & 255u)*scatter, float(rgb & 255u)*scatter, 1.f};
    light.dvAttenuation0 = 1.f;
    wisps[pending++] = light;
}
// At BeginScene: the drawn mists as data lights, nearest first.
static void Lights(IDirect3DDevice7* device) {
    const bool on = sky_time::GroundMistMode() == 3 && !interior::Inside();
    if (on) Read();
    std::vector<const Mist*> use;
    if (on) {
        const CpuCamera camera = CpuCamera::Read();
        float eye[3] = {0.f, 0.f, 0.f};
        if (camera.valid) for (int j = 0; j < 3; ++j) eye[j] = -(camera.t[0] * camera.inv[0 * 3 + j] + camera.t[1] * camera.inv[1 * 3 + j] + camera.t[2] * camera.inv[2 * 3 + j]);
        for (const Mist& m : mists) if (seenFrames <= 0 || Frames - m.seen <= seenFrames) use.push_back(&m);
        auto d2 = [&](const Mist* m) { const float dx = m->p[0] - eye[0], dy = m->p[1] - eye[1], dz = m->p[2] - eye[2]; return dx * dx + dy * dy + dz * dz; };
        std::sort(use.begin(), use.end(), [&](const Mist* a, const Mist* b) { return d2(a) < d2(b); });
        if (int(use.size()) > maxCount) use.resize(size_t(maxCount));
    }
    int used = 0;
    const Look look = Now();
    const int regular = int(use.size());
    const int extra = on && sky_time::GroundMistVbNow() == 3 ? (std::min)(pending, maxCount - regular) : 0;
    pending = 0;
    if (extra && LogFile && bw_capture::CameraFrameNow() > 0 && bw_capture::CameraFrameNow() % 120 == 0) {
        AcquireSRWLockExclusive(&LogLock);
        for (int j = 0; j < extra; ++j) {
            const auto& w = wisps[j];
            fprintf(LogFile, "{\"event\":\"mist-wisp\",\"camera_frame\":%ld,\"pos\":[%.2f,%.2f,%.2f],\"radius\":%.2f,\"height\":%.2f,\"density\":%.4f,\"rgb\":[%.3f,%.3f,%.3f]}\n",
                bw_capture::CameraFrameNow(), w.dvPosition.x, w.dvPosition.y, w.dvPosition.z,
                w.dvRange, w.dcvAmbient.r, w.dcvAmbient.g, w.dcvDiffuse.r, w.dcvDiffuse.g, w.dcvDiffuse.b);
        }
        ReleaseSRWLockExclusive(&LogLock);
    }
    for (int k = 0; k < (std::max)(regular + extra, active); ++k) {
        const DWORD s = DWORD(slot + k);
        if (k >= regular && k < regular + extra) {
            D3DLIGHT7 w = wisps[k - regular];
            w.dcvSpecular = {look.rule, look.opacity, 0.f, .5625f};
            w.dcvAmbient.g *= look.density;
            reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device, s, &w);
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, s, TRUE);
            ++used;
        } else if (k < regular) {
            const Mist& m = *use[k];
            D3DLIGHT7 light = {};
            light.dltType = D3DLIGHT_POINT;
            light.dcvDiffuse = {float((m.colour >> 16) & 0xff) / 255.f, float((m.colour >> 8) & 0xff) / 255.f, float(m.colour & 0xff) / 255.f, 1.f};
            light.dcvSpecular = {look.rule, look.opacity, 0.f, .5625f};   // the renderer's mark: a data light (rtx.bwSoftMist), never lit
            light.dcvAmbient = {20.f * m.scale * heightScale, float(m.colour >> 24) / 255.f * look.density, 0.f, 0.f};
            light.dvPosition = {m.p[0], m.p[1], m.p[2]};
            light.dvRange = Radius(m);
            light.dvAttenuation0 = 1.f;
            reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device, s, &light);
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, s, TRUE);
            ++used;
        } else {
            reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, s, FALSE);
        }
    }
    active = used;
    InterlockedExchange(&sent, used);
    static LONG frames = 0;
    if (on && ++frames % 600 == 1 && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"soft-mist\",\"frame\":%ld,\"camera_frame\":%ld,\"mists\":%zu,\"sent\":%d,\"dropped\":%ld", Frames, bw_capture::CameraFrameNow(), mists.size(), used, dropped);
        for (size_t k = 0; k < mists.size() && k < 24; ++k) {
            float own[3] = {};
            SafeCopy(own, reinterpret_cast<const void*>(uintptr_t(mists[k].object) + 0x14), 12);
            fprintf(LogFile, ",\"m%zu\":[%.1f,%.1f,%.1f,%.3f,\"%08lx\",%.3f,%ld,%.1f,%.1f,%.1f]", k, mists[k].p[0], mists[k].p[1], mists[k].p[2], mists[k].scale, mists[k].colour, mists[k].heightFactor, Frames - mists[k].seen, own[0], own[1], own[2]);
        }
        fprintf(LogFile, "}\n"); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
} // namespace soft_mist
#include "BurstLight.inc"
#include "RainRich.inc"   // [weather] rain_rich: after fire_lights and burst_pool
#include "InteriorLook.inc"
#include "TableIsland.inc"
static __declspec(noinline) HRESULT STDMETHODCALLTYPE TraceIndexed(IDirect3DDevice7* device,D3DPRIMITIVETYPE type,DWORD fvf,void* vertices,DWORD count,WORD* indices,DWORD indexCount,DWORD flags) {
    if(lit_survey::on && !bw_compare::Original()) lit_survey::Note(device,fvf,count,_ReturnAddress(),_AddressOfReturnAddress(),1,0);   // [effects] lit_survey
    leash_log::Draw(device,_ReturnAddress(),_AddressOfReturnAddress(),"indexed",fvf,vertices,count,indices,indexCount);
    if(bw_compare::Original()) {   // [dump] / [diag] hide_original also in original frames (diagnostic)
        if(DumpNow) { DumpPrimType=DWORD(type); DumpDraw(device,_ReturnAddress(),_AddressOfReturnAddress(),fvf,vertices,count,indices,indexCount,0,"original"); }
        if(diag_hide::OriginalOn(_ReturnAddress(),_AddressOfReturnAddress())) return S_OK;
        return reinterpret_cast<IndexedFn>(OriginalTable[26])(device,type,fvf,vertices,count,indices,indexCount,flags);
    }
    perf_sections::Section perfHook(perf_sections::Hook);
    perf_sections::MarkStart();
    void* caller=_ReturnAddress();
    // Sky draws ([sky] in SkyTime.inc): the dome, sun and moon as sky, the glare and the depth-reset quad optionally left out.
    const sky_time::Kind skyKind=sky_time::Classify(caller,_AddressOfReturnAddress());
    if(skyKind) InterlockedIncrement(&sky_time::counts[skyKind]);
    DumpPrimType=DWORD(type);
    DumpDraw(device,caller,_AddressOfReturnAddress(),fvf,vertices,count,indices,indexCount,skyKind);
    // [weather] rain_lines (Weather.inc): the game's natural rain (a line list Remix ignores) as thin quads.
    const bool rainDraw=type==D3DPT_LINELIST && caller==reinterpret_cast<void*>(0x0081bbaa) && (rain_lines::mode || rain_rich::mode || weather_tools::logEvery>0) && rain_lines::Recognise(_AddressOfReturnAddress());
    if(!rainDraw && rain_lines::Pending()) rain_lines::Flush(device);   // the batched rain quads before any other draw
    { HRESULT hudRes = D3D_OK; if (hud_3d_preview::TryHoldRhw(device, type, fvf, vertices, count, indices, indexCount, flags, caller, &hudRes)) return hudRes; }
    if(rainDraw) {
        if(weather_tools::logEvery>0) rain_lines::Note(fvf,vertices,count,indices,indexCount);
        if(rain_rich::Active()) return S_OK;   // [weather] rain_rich (RainRich.inc): our own rain replaces the game's lines
        if(rain_lines::Active()) return rain_lines::Draw(device,fvf,vertices,count,indices,indexCount,flags,caller);
    }
    // [weather] snow_flakes (Weather.inc): the game's snowfall through the display-space blend.
    if(snow_flakes::mode && type==D3DPT_TRIANGLELIST && TlStride(fvf) && snow_flakes::Recognise(device,caller,_AddressOfReturnAddress()))
        return snow_flakes::mode==2 ? snow_flakes::Blobs(device,fvf,vertices,count,indices,indexCount,flags,caller)
                                    : snow_flakes::Draw(device,type,fvf,vertices,count,indices,indexCount,flags,caller);
    if(skyKind==sky_time::DepthQuad) { ground_cover::EndOfWorld(device); foreground::active=true; sea_always::EndOfWorld(device); }
    // [weather] object_snow=0 (Weather.inc): the game's snow pass on objects left out while the renderer owns the snow.
    if(object_snow::Drop(device)) return S_OK;
    if((!projected_texture::keep || !projected_texture::keepObjects) && projected_texture::Recognise(caller,_AddressOfReturnAddress())) { InterlockedIncrement(&projected_texture::dropped); return S_OK; }
    if(caller==reinterpret_cast<void*>(0x0082a81b) && diag_hide::On(256)) return S_OK;   // [diag] hide bit 256 (diagnostic): screen text and bars
    black_factor::Scope blackFactor(device,caller,fvf,vertices,count,indices,indexCount);   // [colour] black_factor
    // [interior] shaft_*: the coloured light sprites (and their halos) are shafts, not flames.
    const interior_look::SpriteKind sprite=interior_look::ClassifyAdditive(device,caller,_AddressOfReturnAddress(),fvf,vertices,count);
    if(sprite.kind!=1 && sprite.kind!=2) fire_lights::Collect(device,caller,_AddressOfReturnAddress(),fvf,vertices,count);
    interior_census::Note(device,"indexed",caller,fvf,vertices,count,indices,indexCount);
    if(interior::Inside()) {
        // [interior] plain: indoors every draw is an ordinary one (objects whole unless [interior] objects=0);
        // the sky dome (the backdrop seen through the windows) stays sky.
        if(skyKind==sky_time::DepthQuad && sky_time::dropDepthQuad) return S_OK;
        DWORD blend=0, src=0, dst=0;
        device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE,&blend);
        device->GetRenderState(D3DRENDERSTATE_SRCBLEND,&src); device->GetRenderState(D3DRENDERSTATE_DESTBLEND,&dst);
        struct FactorGuard { IDirect3DDevice7* d; DWORD f=0; ~FactorGuard() { d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,f); } } factorGuard{device};
        device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,&factorGuard.f);
        // [interior] lightmap_merge (InteriorLook.inc): a held room first pass is drawn now, with its lightmap
        // when this draw is its lightmap pass; a room first pass is held until its lightmap pass.
        const DWORD* const frameSlot=static_cast<const DWORD*>(_AddressOfReturnAddress());
        auto parentAt=[frameSlot](unsigned offset) { DWORD v=0; SafeCopy(&v,frameSlot+offset/4,4); return v; };
        auto drawHeld=[&](D3DPRIMITIVETYPE t,DWORD f,void* v,DWORD n,WORD* i,DWORD ni,DWORD fl,void* c) {
            objects_whole::route=0; return IndexedAtCaller(device,t,f,v,n,i,ni,fl,c); };
        if(interior_look::pending.active)
            interior_look::Flush(device,blend && src==D3DBLEND_DESTCOLOR && dst==D3DBLEND_SRCCOLOR && interior_look::Matches(vertices,count,indices,indexCount),drawHeld);
        const bool roomFirst=caller==reinterpret_cast<void*>(0x0082a8d9) && parentAt(0x64)==0x00858765 && parentAt(0x34)==0x0082f9b3 && !(blend && src==D3DBLEND_DESTCOLOR);
        if(roomFirst && interior_look::Defer(device,type,fvf,vertices,count,indices,indexCount,flags,caller)) return S_OK;
        if(blend && src==D3DBLEND_DESTCOLOR && dst==D3DBLEND_SRCCOLOR) interior_look::CollectLightmap(device,fvf,vertices,count,indices,indexCount);
        if(!interior::lightmaps && blend && src==D3DBLEND_DESTCOLOR && dst==D3DBLEND_SRCCOLOR) return S_OK;
        struct StateKeep {
            IDirect3DDevice7* d=nullptr; DWORD dst=0, blend=0, test=0, ref=0, func=0, factor=0; bool glow=false, cut=false, marked=false, opaque=false;
            ~StateKeep() {
                if(opaque) d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE,blend);
                if(glow) d->SetRenderState(D3DRENDERSTATE_DESTBLEND,dst);
                if(marked) d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,factor);
                if(cut) { d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE,blend); d->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE,test);
                    d->SetRenderState(D3DRENDERSTATE_ALPHAREF,ref); d->SetRenderState(D3DRENDERSTATE_ALPHAFUNC,func); }
            }
        } keep;
        static thread_local std::vector<DWORD> glowSaved;
        glowSaved.clear();
        const DWORD stride=TlStride(fvf);
        if(sprite.kind && stride && vertices) {
            // [interior] additive_alpha / shaft_mark (InteriorLook.inc): the vertex colour's brightness into its alpha;
            // coloured ones (shafts and their halos) emissive, faded down their length, and lit.
            const bool shaft=sprite.kind==1 || sprite.kind==2;
            if(shaft && sprite.kind==1) interior_look::CollectShaftLight(vertices,stride,count,indices,indexCount,sprite);
            interior_look::ShaftAlpha(vertices,count,stride,sprite.brightness,shaft,sprite.beam,indices,indexCount,glowSaved);
            if(shaft) {
                keep.d=device;
                if(SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,&keep.factor)) &&
                   SUCCEEDED(device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,0xFFFEFDF7u))) keep.marked=true;
            }
        }
        // Gate dome-glass handling strictly to large dome glass panes (horizontal span > reflectWholeMax, e.g. 71u dome)
        // so small reflect_whole chrome props (<= 30u, e.g. 8.8u scale pans, rings, beam) are never tinted or marked 0xFFFEFCnn.
        const bool isChromeBase = blend && src==D3DBLEND_SRCALPHA && dst==D3DBLEND_INVSRCALPHA && caller==reinterpret_cast<void*>(0x0082a8d9) && parentAt(0x64)==0x00853a31;
        auto isLargeGlassPane = [&]() -> bool {
            const float limit = objects_whole::reflectWholeMax;
            DWORD primAddr = 0;
            if(SafeCopy(&primAddr, reinterpret_cast<const void*>(0x00f0517c), 4) && primAddr) {
                DWORD vCount = 0, vAddr = 0;
                if(SafeCopy(&vCount, reinterpret_cast<const void*>(static_cast<uintptr_t>(primAddr) + 0x10), 4) &&
                   SafeCopy(&vAddr, reinterpret_cast<const void*>(static_cast<uintptr_t>(primAddr) + 0x14), 4)) {
                    vCount &= 0xffffu;
                    if(vCount >= 3 && vCount <= 65535 && vAddr) {
                        float blo[2] = {1e30f, 1e30f}, bhi[2] = {-1e30f, -1e30f};
                        bool primOk = true;
                        for(DWORD vi = 0; vi < vCount; ++vi) {
                            float vq[3];
                            if(!SafeCopy(vq, reinterpret_cast<const void*>(static_cast<uintptr_t>(vAddr) + size_t(vi) * 32), 12)) { primOk = false; break; }
                            blo[0] = (std::min)(blo[0], vq[0]); bhi[0] = (std::max)(bhi[0], vq[0]);
                            blo[1] = (std::min)(blo[1], vq[2]); bhi[1] = (std::max)(bhi[1], vq[2]);
                        }
                        if(primOk) return (std::max)(bhi[0] - blo[0], bhi[1] - blo[1]) > limit;
                    }
                }
            }
            const CpuCamera cam = CpuCamera::Read();
            if(!cam.valid || !vertices || !stride || stride < sizeof(TLVertex)) return false;
            float blo[2] = {1e30f, 1e30f}, bhi[2] = {-1e30f, -1e30f};
            const DWORD nVerts = indices ? indexCount : count;
            int validVerts = 0;
            for(DWORD vk = 0; vk < nVerts; ++vk) {
                const DWORD idx = indices ? indices[vk] : vk;
                if(idx >= count) continue;
                TLVertex tlv;
                if(!SafeCopy(&tlv, static_cast<const unsigned char*>(vertices) + size_t(idx) * stride, sizeof(tlv))) return false;
                float pw[3];
                if(!(tlv.rhw > 0.f) || !cam.Unproject(tlv.x, tlv.y, tlv.rhw, 0.f, pw)) continue;
                blo[0] = (std::min)(blo[0], pw[0]); bhi[0] = (std::max)(bhi[0], pw[0]);
                blo[1] = (std::min)(blo[1], pw[2]); bhi[1] = (std::max)(bhi[1], pw[2]);
                ++validVerts;
            }
            return validVerts >= 3 && (std::max)(bhi[0] - blo[0], bhi[1] - blo[1]) > limit;
        };
        const bool glassPane = isChromeBase && isLargeGlassPane();
        // [interior] glass_sun with glass=0: the panes are still found (the light through them), the glass stays blended.
        if(!interior::look->glass && interior::look->glassSun && glassPane)
            interior_look::CollectGlass(device,vertices,stride,count,indices,indexCount);
        if(interior::look->glass && glassPane) {
            // [interior] glass / glass_glow: the glass renderer's first pass opaque (and glowing) (InteriorLook.inc).
            keep.d=device; keep.blend=blend; keep.opaque=true;
            interior_look::CollectGlass(device,vertices,stride,count,indices,indexCount);
            device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE,FALSE);
            if(interior::look->glassGlow && SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,&keep.factor)) &&
               SUCCEEDED(device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,0xFFFEFDF7u))) keep.marked=true;
            // [interior] glass_emissive: the glass glows with its own texture x this (renderer rtx.bwScaledEmissive, mark 0xFFFEFCnn).
            // [interior] glass_transmit: the mark with nn 0 when it does not glow (renderer rtx.bwMarkedNoShadow: no direct shadow).
            else if((interior::look->glassEmissive>0.f || interior::look->glassTransmit) && SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,&keep.factor)) &&
               SUCCEEDED(device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,0xFFFEFC00u|(interior::look->glassEmissive>0.f ? DWORD((std::min)(255.f,(std::max)(1.f,interior::look->glassEmissive*32.f+.5f))) : 0u)))) keep.marked=true;
            // [interior] glass_colour (9 Dec 2026): tint opaque dome glass vertex RGB (e.g. cold teal -> 2001 warm emerald green).
            const float* gc = interior::look->glassColour;
            if((gc[0]!=1.f || gc[1]!=1.f || gc[2]!=1.f) && stride && vertices && count && (fvf&D3DFVF_DIFFUSE) && glowSaved.empty()) {
                glowSaved.resize(count);
                unsigned char* base=static_cast<unsigned char*>(vertices);
                for(DWORD i=0;i<count;++i) {
                    DWORD c=0; if(!SafeCopy(&c,base+size_t(i)*stride+16,4)) { glowSaved.clear(); break; }
                    glowSaved[i]=c;
                }
                if(!glowSaved.empty()) for(DWORD i=0;i<count;++i) {
                    const DWORD c=glowSaved[i];
                    const DWORD r=DWORD((std::min)(255.f,float((c>>16)&0xff)*gc[0]+.5f));
                    const DWORD g=DWORD((std::min)(255.f,float((c>>8)&0xff)*gc[1]+.5f));
                    const DWORD b=DWORD((std::min)(255.f,float(c&0xff)*gc[2]+.5f));
                    const DWORD tinted=(c&0xff000000u)|(r<<16)|(g<<8)|b;
                    memcpy(base+size_t(i)*stride+16,&tinted,4);
                }
            }
        }
        if(!isChromeBase && blend && src==D3DBLEND_SRCALPHA && dst==D3DBLEND_INVSRCALPHA && (interior::glowBlended || interior::cutFades) && stride && vertices && count && (fvf&D3DFVF_DIFFUSE)) {
            DWORD lo=255, hi=0;
            for(DWORD k=0;k<indexCount;++k) {
                const WORD i=indices[k]; if(i>=count) continue;
                DWORD c=0; if(!SafeCopy(&c,static_cast<const unsigned char*>(vertices)+size_t(i)*stride+16,4)) break;
                lo=(std::min)(lo,c>>24); hi=(std::max)(hi,c>>24);
            }
            keep.d=device;
            const bool texturedGlow=interior::look->glowTextured && caller==reinterpret_cast<void*>(0x0082a8d9) && lo==255 && hi==255;
            if(interior::glowBlended && ((hi>0 && hi<250 && (lo==hi || interior::look->glowVarying)) || texturedGlow)) {
                if(texturedGlow || !interior::look->glowTextured) fire_lights::CollectGlow(device,vertices,stride,count,indices,indexCount);
                if(interior::look->glowMark) {
                    // [interior] glow_mark: the game's alpha blend kept, marked for the renderer's emission;
                    // glow_alpha scales the vertex alpha (how much the glow hides what is behind it).
                    if(SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,&keep.factor)) &&
                       SUCCEEDED(device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,0xFFFEFDF7u))) keep.marked=true;
                    if(interior::look->glowAlpha!=1.f) {
                        glowSaved.resize(count);
                        unsigned char* base=static_cast<unsigned char*>(vertices);
                        for(DWORD i=0;i<count;++i) {
                            DWORD c=0; if(!SafeCopy(&c,base+size_t(i)*stride+16,4)) { glowSaved.clear(); break; }
                            glowSaved[i]=c;
                        }
                        if(!glowSaved.empty()) for(DWORD i=0;i<count;++i) {
                            const DWORD c=glowSaved[i];
                            const DWORD a=DWORD(float(c>>24)*interior::look->glowAlpha+.5f);
                            const DWORD scaled=(c&0x00ffffffu)|(a<<24);
                            memcpy(base+size_t(i)*stride+16,&scaled,4);
                        }
                    }
                } else {
                    keep.dst=dst; keep.glow=true;
                    device->SetRenderState(D3DRENDERSTATE_DESTBLEND,D3DBLEND_ONE);
                }
                if(!interior::look->glowMark && interior::glowScale!=1.f) {
                    const float k=(std::min)(1.f,interior::glowScale*float(lo)/255.f);
                    glowSaved.resize(count);
                    unsigned char* base=static_cast<unsigned char*>(vertices);
                    for(DWORD i=0;i<count;++i) {
                        DWORD c=0; if(!SafeCopy(&c,base+size_t(i)*stride+16,4)) { glowSaved.clear(); break; }
                        glowSaved[i]=c;
                    }
                    if(!glowSaved.empty()) for(DWORD i=0;i<count;++i) {
                        const DWORD c=glowSaved[i];
                        const DWORD r=DWORD(float((c>>16)&0xff)*k+.5f), g=DWORD(float((c>>8)&0xff)*k+.5f), b=DWORD(float(c&0xff)*k+.5f);
                        const DWORD scaled=(c&0xff000000u)|(r<<16)|(g<<8)|b;
                        memcpy(base+size_t(i)*stride+16,&scaled,4);
                    }
                }
            } else if(interior::cutFades && lo==0 && hi==255) {
                device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE,&keep.test); device->GetRenderState(D3DRENDERSTATE_ALPHAREF,&keep.ref);
                device->GetRenderState(D3DRENDERSTATE_ALPHAFUNC,&keep.func); keep.blend=blend; keep.cut=true;
                device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE,FALSE); device->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE,TRUE);
                device->SetRenderState(D3DRENDERSTATE_ALPHAREF,0x80); device->SetRenderState(D3DRENDERSTATE_ALPHAFUNC,D3DCMP_GREATEREQUAL);
            }
        }
        sky_time::Scope skyScope(sky_time::markSky && skyKind==sky_time::Dome);
        objects_whole::route=interior::objects && skyKind==sky_time::None ? objects_whole::Recognise(caller,_AddressOfReturnAddress()) : 0;
        perf_sections::Section perfRoute(perf_sections::Route);
        // [interior] table_island: the map table drawn from the land instead, with this draw's states (glow mark and alpha as set above).
        const HRESULT drawn=table_island::Draw(device,caller,_AddressOfReturnAddress(),fvf,vertices,count,type,indices,indexCount) ? S_OK :
            IndexedAtCaller(device,type,fvf,vertices,count,indices,indexCount,flags,caller);
        if(!glowSaved.empty()) {   // [interior] glow_scale: the game's vertex colours back
            unsigned char* base=static_cast<unsigned char*>(vertices);
            for(DWORD i=0;i<count && i<glowSaved.size();++i) memcpy(base+size_t(i)*stride+16,&glowSaved[i],4);
            glowSaved.clear();
        }
        return drawn;
    }
    perf_sections::Mark(perf_sections::MarkPre);
    if((skyKind==sky_time::Glare && sky_time::dropGlare) || (skyKind==sky_time::DepthQuad && sky_time::dropDepthQuad)) return S_OK;
    const bool isMist=sky_time::IsMist(caller,_AddressOfReturnAddress());
    // [weather] storm_cloud_world=1 (Weather.inc): a storm's own cloud stays in the world (none of the sky handling below).
    const bool stormCloud=storm_clouds::mode && skyKind==sky_time::None && !storm_clouds::clouds.empty() &&
        isMist && storm_clouds::Recognise(_AddressOfReturnAddress(),vertices,count,fvf);
    if(cloud_shadow::mode && skyKind==sky_time::None && !stormCloud && isMist) cloud_shadow::Measure(fvf,vertices,count);   // [weather] cloud_shadow: billboard reach (log)
    if(ui_order::seen && ((sky_time::markSky && (skyKind==sky_time::Dome || skyKind==sky_time::SunObject || skyKind==sky_time::Moon)) ||
        (sky_time::cloudSky && !stormCloud && isMist))) {   // [sky] after_ui
        InterlockedIncrement(&ui_order::skyAfter);
        if(ui_order::dropAfter) { InterlockedIncrement(&ui_order::dropped); return S_OK; }
    }
    if(sky_time::mistDropCount && isMist) {   // [sky] mist_drop (diagnostic)
        const LONG camera=bw_capture::CameraFrameNow();
        for(int k=0;k<sky_time::mistDropCount;++k) if(camera>=sky_time::mistDropFrom[k] && camera<=sky_time::mistDropTo[k]) return S_OK;
    }
    // [sky] ground_mist: the low mist over inland water (1 = left out, 2 = drawn as the mist class, in the world).
    const int groundMist=skyKind==sky_time::None && sky_time::IsGroundMist(caller,_AddressOfReturnAddress()) ? sky_time::GroundMistMode() : 0;
    if(groundMist==1) return S_OK;
    // [sky] ground_mist=3: soft mist (soft_mist above). The mist objects' own draws are left out: the low mist
    // (0x7FA769) always, the mist class's other path (the weather clouds' branch, which also draws the mists
    // with a height factor, e.g. Land 4 and 5) when it lies on one of the listed mists.
    if(groundMist==3) { soft_mist::Seen(vertices,count,fvf,false); InterlockedIncrement(&soft_mist::dropped); return S_OK; }
    if(skyKind==sky_time::None && !stormCloud && isMist && sky_time::GroundMistMode()==3 &&
       soft_mist::Seen(vertices,count,fvf,true)) { InterlockedIncrement(&soft_mist::dropped); return S_OK; }
    if(skyKind==sky_time::MoonReflection && !reflection_pass::keep) { InterlockedIncrement(&reflection_pass::skipped); return S_OK; }
    sky_time::Scope skyScope((sky_time::markSky && (skyKind==sky_time::Dome || skyKind==sky_time::SunObject || skyKind==sky_time::Moon)) ||
        (sky_time::cloudSky && !stormCloud && isMist));   // [sky] cloud_sky=1: clouds as sky
    struct DomeScaleScope { explicit DomeScaleScope(bool dome) { sky_time::domeScale = dome ? sky_time::DomeScale() : 1.f; if(dome) sky_time::DomeFill(sky_time::domeFill); else for(float& f : sky_time::domeFill) f = 1.f; } ~DomeScaleScope() { sky_time::domeScale = 1.f; for(float& f : sky_time::domeFill) f = 1.f; } } domeScaleScope(skyKind==sky_time::Dome || (sky_time::cloudBlend==1 && !stormCloud && (groundMist==2 || isMist)));   // additive clouds follow the sky (emissive, else white at dusk)
    // [sky] cloud_mark=1: the mist class (weather clouds and other mist,
    // drawn with [0xC39264] = 0xD2 by 0x7FA300) carries texture factor
    // 0xFFFEFDF7, which the renderer shades unlit (rtx.bwCloudEmissive; 0xFFFEFDFB is the terrain mark).
    struct CloudMark {
        IDirect3DDevice7* device=nullptr; DWORD previous=0;
        CloudMark(IDirect3DDevice7* d, bool mist, bool storm) {
            if(!sky_time::cloudMark || storm || !mist) return;
            InterlockedIncrement(&sky_time::mistDraws);
            if(SUCCEEDED(device_state_cache::GetRenderState(d,D3DRENDERSTATE_TEXTUREFACTOR,&previous)) && SUCCEEDED(d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,0xFFFEFDF7u))) device=d;
        }
        ~CloudMark() { if(device) device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,previous); }
    } cloudMark(device,isMist,stormCloud);
    // [sky] cloud_blend=1: the mist class drawn additively (alpha-weighted).
    struct CloudBlend {
        IDirect3DDevice7* device=nullptr; DWORD blend=0, src=0, dst=0;
        bool tinted=false; DWORD factor=0, op=0, arg1=0, arg2=0;
        CloudBlend(IDirect3DDevice7* d, bool mist, bool ground, bool storm) {
            if(sky_time::cloudBlend!=1 || storm || !(ground || mist)) return;
            if(FAILED(device_state_cache::GetRenderState(d,D3DRENDERSTATE_ALPHABLENDENABLE,&blend)) || FAILED(device_state_cache::GetRenderState(d,D3DRENDERSTATE_SRCBLEND,&src)) ||
               FAILED(device_state_cache::GetRenderState(d,D3DRENDERSTATE_DESTBLEND,&dst))) return;
            device=d;
            d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE,TRUE);
            d->SetRenderState(D3DRENDERSTATE_SRCBLEND,D3DBLEND_SRCALPHA);
            // [sky] cloud_sky_blend=1: clouds drawn as sky (cloud_sky) over-blended as the game does, not additive.
            const bool over=!ground && sky_time::cloudSky && sky_time::CloudSkyBlendNow()==1;
            d->SetRenderState(D3DRENDERSTATE_DESTBLEND,over ? D3DBLEND_INVSRCALPHA : D3DBLEND_ONE);
            // [sky] cloud_tint=1: colour = texture x texture factor (the sky's tint).
            if(sky_time::cloudTint && !sky_time::cloudMark &&
               SUCCEEDED(device_state_cache::GetRenderState(d,D3DRENDERSTATE_TEXTUREFACTOR,&factor)) && SUCCEEDED(d->GetTextureStageState(0,D3DTSS_COLOROP,&op)) &&
               SUCCEEDED(d->GetTextureStageState(0,D3DTSS_COLORARG1,&arg1)) && SUCCEEDED(d->GetTextureStageState(0,D3DTSS_COLORARG2,&arg2))) {
                tinted=true;
                d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,sky_time::CloudTint(!ground && sky_time::cloudSky));
                d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_MODULATE);
                d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
                d->SetTextureStageState(0,D3DTSS_COLORARG2,D3DTA_TFACTOR);
            }
        }
        ~CloudBlend() {
            if(!device) return;
            device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE,blend); device->SetRenderState(D3DRENDERSTATE_SRCBLEND,src); device->SetRenderState(D3DRENDERSTATE_DESTBLEND,dst);
            if(tinted) {
                device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,factor);
                device->SetTextureStageState(0,D3DTSS_COLOROP,op); device->SetTextureStageState(0,D3DTSS_COLORARG1,arg1); device->SetTextureStageState(0,D3DTSS_COLORARG2,arg2);
            }
        }
    } cloudBlend(device,isMist,groundMist==2,stormCloud);
    // [sky] dome_opaque=1: the dome's alpha from the vertex colour only. The
    // game's sky surfaces carry an alpha channel that Remix's sky raster used,
    // which (hypothesis, 17 Nov 2026) darkened the painted clouds to blobs.
    struct DomeOpaque {
        IDirect3DDevice7* device=nullptr; DWORD op=0, arg=0;
        DomeOpaque(IDirect3DDevice7* d, bool on) {
            if(!on || FAILED(d->GetTextureStageState(0,D3DTSS_ALPHAOP,&op)) || FAILED(d->GetTextureStageState(0,D3DTSS_ALPHAARG1,&arg))) return;
            d->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1); d->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE); device=d;
        }
        ~DomeOpaque() { if(device) { device->SetTextureStageState(0,D3DTSS_ALPHAOP,op); device->SetTextureStageState(0,D3DTSS_ALPHAARG1,arg); } }
    } domeOpaque(device,sky_time::domeOpaque && skyKind==sky_time::Dome);
    // [sky] deband=1: the dome drawn with an 8-bit smoothed copy of its 16-bit texture (SkyTime.inc).
    struct SkyDeband {
        IDirect3DDevice7* device=nullptr; IDirectDrawSurface7* previous=nullptr;
        SkyDeband(IDirect3DDevice7* d, bool dome) {
            if(!dome || !sky_time::DebandNow()) return;
            IDirectDrawSurface7* texture=nullptr;
            if(FAILED(d->GetTexture(0,&texture)) || !texture) return;
            IDirectDrawSurface7* smooth=sky_time::Debanded(d,texture);
            if(!smooth || FAILED(d->SetTexture(0,smooth))) { texture->Release(); return; }
            InterlockedIncrement(&sky_time::debandUses);
            device=d; previous=texture;
        }
        ~SkyDeband() { if(device) { device->SetTexture(0,previous); previous->Release(); } }
    } skyDeband(device,skyKind==sky_time::Dome);
    if(skyKind==sky_time::Moon && sky_time::moon::DropHalo()) return S_OK;   // [sky] moon_alt bit 8 (diagnostic)
    sky_time::moon::Scope moonHalo(device,skyKind==sky_time::Moon,false,count,indexCount);   // [sky] moon_file: the halo quad, if it uses the moon atlas (SkyMoon.inc)
    // The mirrored land and clouds of the sea reflection (both through the
    // object/landscape dispatcher 0x82F810) are left to Remix's own reflections.
    if(!reflection_pass::keep && caller==reinterpret_cast<void*>(0x0082f919) && reflection_pass::Active()) {
        if(InterlockedIncrement(&reflection_pass::skipped)==1 && LogFile) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile,"{\"event\":\"reflection-pass-skipped\",\"frame\":%ld,\"land\":%lu,\"clouds\":%lu,\"height_scale\":%.4f}\n",
                Frames,*reinterpret_cast<const volatile DWORD*>(0x00fa92dc),*reinterpret_cast<const volatile DWORD*>(0x00fa2774),
                *reinterpret_cast<const volatile float*>(0x00c3720c));
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
        return S_OK;
    }
    // A marked sea draw (and its deep floor) is submitted without the game's
    // alpha blending and alpha test: its texture's alpha pattern and depth
    // fade would otherwise cut holes in the renderer's water surface.
    struct SeaScope {
        IDirect3DDevice7* device = nullptr;
        DWORD previous = 0, blend = 0, test = 0, colorOp = 0, colorArg = 0, alphaOp = 0, alphaArg = 0;
        IDirectDrawSurface7* texture = nullptr;
        bool marked = false, stage = false;
        SeaScope(IDirect3DDevice7* d, bool sea, bool mark) {
            SeaDrawActive = sea;
            if (!sea || !mark || !d) return;
            if (FAILED(d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &previous)) ||
                FAILED(d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) ||
                FAILED(d->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &test))) return;
            device = d;
            marked = SUCCEEDED(d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, SeaFloorActive ? sea_surface::GroundMark() : sea_surface::Mark));
            if (SeaFloorActive || sea_surface::opaque) {
                d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
                d->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
            }
            if (SeaFloorActive) {
                // The deep floor is ground for the general terrain material:
                // no texture, the seabed colour as the game colour.
                d->GetTexture(0, &texture);
                d->GetTextureStageState(0, D3DTSS_COLOROP, &colorOp); d->GetTextureStageState(0, D3DTSS_COLORARG1, &colorArg);
                d->GetTextureStageState(0, D3DTSS_ALPHAOP, &alphaOp); d->GetTextureStageState(0, D3DTSS_ALPHAARG1, &alphaArg);
                d->SetTexture(0, nullptr);
                d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
                d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
                stage = true;
            }
        }
        ~SeaScope() {
            SeaDrawActive = false;
            if (!device) return;
            if (marked) device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, previous);
            if (stage) {
                device->SetTexture(0, texture);
                device->SetTextureStageState(0, D3DTSS_COLOROP, colorOp); device->SetTextureStageState(0, D3DTSS_COLORARG1, colorArg);
                device->SetTextureStageState(0, D3DTSS_ALPHAOP, alphaOp); device->SetTextureStageState(0, D3DTSS_ALPHAARG1, alphaArg);
            }
            if (texture) texture->Release();
            device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, blend);
            device->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, test);
        }
    };
    perf_sections::Mark(perf_sections::MarkSky);
    objects_whole::route = skyKind!=sky_time::None || groundMist==2 ? 0 : objects_whole::Recognise(caller,_AddressOfReturnAddress(),isMist ? 1 : 0);
    objects_whole::NoteStrand(caller,_AddressOfReturnAddress(),vertices,count,fvf);   // [objects] eyes_log (diagnostic)
    { HRESULT strandResult=S_OK; if(strand_fix::Draw(device,caller,_AddressOfReturnAddress(),type,fvf,vertices,count,indices,indexCount,flags,strandResult)) return strandResult; }   // [objects] strand_fix
    influence_ring::Scope ringScope(device,caller,_AddressOfReturnAddress());
    if(influence_ring::hide && influence_ring::Recognise(caller,_AddressOfReturnAddress())) return S_OK;
    occupancy::Scope people(device,caller,type,fvf,vertices,count,indexCount);
    const bool forceBlendDisplay = stormCloud || people.device != nullptr;
    IDirect3DDevice7* blendDev = device;
    if (!forceBlendDisplay && !BWTourGameColour && (blend_display::enabled || blend_display::log || streak_additive::enabled || streak_additive::log || additive_specular::enabled)) {
        DWORD ab = 0;
        if (FAILED(device_state_cache::GetRenderState(device, D3DRENDERSTATE_ALPHABLENDENABLE, &ab)) || !ab) blendDev = nullptr;
    }
    blend_display::ForceParams glowParams;
    const bool glowOverOnly = !forceBlendDisplay && glow_over::Params(device,caller,_AddressOfReturnAddress(),fvf,count,glowParams);   // [effects] glow_over_parents
    const bool shellOver = !forceBlendDisplay && !glowOverOnly && shell_over::Params(device,caller,_AddressOfReturnAddress(),fvf,count,glowParams);   // [effects] shell_over_keys
    if (shellOver) objects_whole::route = 0;   // the shell's alpha pass on the screen-space path (its coverage pass goes there too)
    const bool glowOver = glowOverOnly || shellOver;
    blend_display::Scope blendScope(glowOver ? device : blendDev,type,fvf,vertices,count,indices,indexCount,flags,caller,forceBlendDisplay || glowOver,glowOver ? &glowParams : nullptr);   // [effects] blend_display (before streak_additive: takes precedence); a storm cloud always
    streak_additive::Scope streakScope(blendDev,fvf,vertices,count,indices,indexCount);   // [effects] streak_additive
    additive_specular::Scope specularScope(blendDev,fvf,vertices,count);   // [effects] additive_specular
    const bool isSea=sea_surface::Recognise(caller,_AddressOfReturnAddress());
    if(isSea && !SeaFloorActive) { perf_sections::Section perfSeabed(perf_sections::Seabed); seabed_mesh::Draw(device); }
    if(isSea && sea_surface::floorDepth>0 && !seabed_mesh::enabled && !SeaFloorActive) {
        SeaFloorActive=true;
        {
            SeaScope floorScope(device,true,sea_surface::mark);
            IndexedAtCaller(device,type,fvf,vertices,count,indices,indexCount,flags,caller);
        }
        SeaFloorActive=false;
    }
    SeaScope seaScope(device,isSea,sea_surface::mark);
    if(isSea && !SeaFloorActive) sea_always::Remember(device);
    if(isSea && sea_surface::plane && !SeaFloorActive) {
        bool planeDrawn;
        { perf_sections::Section perfPlane(perf_sections::SeaPlane); planeDrawn=seabed_mesh::DrawSeaPlane(device); }
        if(planeDrawn) { InterlockedIncrement(&sea_surface::draws); return S_OK; }
    }
    perf_sections::Mark(perf_sections::MarkSea);
#ifdef BW_LABEL_TRACE
    native_landscape_trace_v1::EntryScope landscapeEntry(label_trace_v1::enabled || native_terrain_owned_v1::enabled || native_terrain_primary_v1::enabled || island_terrain::enabled || terrain_mark::enabled,device,caller,_AddressOfReturnAddress(),reinterpret_cast<void*>(&TraceIndexed));
    perf_sections::Mark(perf_sections::MarkEntry);
    terrain_mark::Scope terrainMark(device, caller);
    perf_sections::Mark(perf_sections::MarkTerrainScope);
    if ((terrain_mark::hide && terrainMark.device) || terrainMark.skip) return S_OK;
    if(diag_hide::count && skyKind==sky_time::None && !isSea && !terrainMark.device) {   // [diag] hide (diagnostic)
        if(objects_whole::route) { if(diag_hide::On(32)) return S_OK; }
        else if(caller==reinterpret_cast<void*>(0x0082f919)) { if(!isMist && diag_hide::On(64)) return S_OK; }
        else if(diag_hide::On(128)) return S_OK;
    }
    colour_probe::Observe(device,caller,_AddressOfReturnAddress(),fvf,vertices,count,indexCount,terrainMark.device!=nullptr,terrainMark.previous,objects_whole::route);
    texture_watch::Observe(device,caller,_AddressOfReturnAddress(),fvf,vertices,count,indexCount,terrainMark.device!=nullptr,terrainMark.submission,terrainMark.previous,objects_whole::route);
    perf_sections::Mark(perf_sections::MarkProbe);
    // [effects] burst_pool / burst_specular (BurstLight.inc): the game's burst light in the specular vertex colour.
    if(terrainMark.device) burst_pool::Observe(fvf,vertices,count);
    burst_specular::Pass burstPass(device,type,fvf,vertices,count,indices,indexCount,flags,caller,
        !terrainMark.device && skyKind==sky_time::None && !isSea && objects_whole::route<=1 && caller!=reinterpret_cast<void*>(0x0082a81b),objects_whole::route==1);
    // [effects] burst_lightning_tint (9 Dec 2026): re-tint green-dominant LightningSprite billboard vertex colours toward electric blue-white.
    struct LightningTintScope {
        unsigned char* base = nullptr; DWORD stride = 0, count = 0; DWORD saved[16] = {};
        LightningTintScope(IDirect3DDevice7* d, void* c, const void* ret, DWORD f, void* v, DWORD n) {
            if (!burst_light::lightningTint || !d || !v || n < 3 || n > 16 || !(f & D3DFVF_DIFFUSE) || interior::Inside() || BWTourGameColour) return;
            if (c != reinterpret_cast<void*>(0x0082f919) || !ret) return;
            DWORD parent = 0;
            if (!StackReadDword(ret, 0x30u, parent) || parent != 0x00840c5cu) return;
            const DWORD st = TlStride(f); if (!st) return;
            DWORD bl = 0, dst = 0;
            if (FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_ALPHABLENDENABLE, &bl)) || !bl ||
                FAILED(device_state_cache::GetRenderState(d, D3DRENDERSTATE_DESTBLEND, &dst)) || dst != D3DBLEND_ONE) return;
            unsigned char* b = static_cast<unsigned char*>(v);
            bool anyGreen = false;
            for (DWORD i = 0; i < n; ++i) {
                DWORD col = 0; if (!SafeCopy(&col, b + size_t(i) * st + 16, 4)) return;
                const float r = float((col >> 16) & 0xff), g = float((col >> 8) & 0xff), blc = float(col & 0xff);
                if (g > r * 1.1f && g > blc * 1.1f) { anyGreen = true; break; }
            }
            if (!anyGreen || !fire_lights::IsLightningSprite(ret)) return;
            for (DWORD i = 0; i < n; ++i) {
                DWORD col = 0; memcpy(&col, b + size_t(i) * st + 16, 4); saved[i] = col;
                float rgb[3] = {float((col >> 16) & 0xff), float((col >> 8) & 0xff), float(col & 0xff)};
                burst_light::TintLightning(rgb);
                const DWORD out = (col & 0xff000000u) | (DWORD((std::min)(255.f, rgb[0] + .5f)) << 16) |
                    (DWORD((std::min)(255.f, rgb[1] + .5f)) << 8) | DWORD((std::min)(255.f, rgb[2] + .5f));
                memcpy(b + size_t(i) * st + 16, &out, 4);
            }
            base = b; stride = st; count = n;
        }
        ~LightningTintScope() {
            if (base) for (DWORD i = 0; i < count; ++i) memcpy(base + size_t(i) * stride + 16, &saved[i], 4);
        }
    } lightningTintScope(device, caller, _AddressOfReturnAddress(), fvf, vertices, count);
    // [mesh] enabled=1: the block drawn from the bridge's own mesh (TerrainMesh.inc),
    // in IndexedAtCaller, i.e. inside the shadow-role scope the game's draw would get
    // (the game draws decals such as shadows through the same landscape path).
    terrain_mesh::Pending meshPending(terrainMark.device ? terrainMark.submission : 0u);
    if (island_terrain::enabled) {
        HRESULT islandResult = S_OK;
        if (island_terrain::Intercept(device, caller, islandResult)) return islandResult;
        island_terrain::AfterLandscape(device);
    }
    perf_sections::Mark(perf_sections::MarkIsland);
#endif
    ShadowOwnerObserve(device,type,fvf,vertices,count,indexCount,caller);
    perf_sections::Mark(perf_sections::MarkOwner);
    if(native_terrain_primary_v1::enabled && native_terrain_primary_v1::ready) {
        perf_sections::Section perfRoute(perf_sections::RoutePrimary);
        return native_terrain_primary_v1::Indexed(device,type,fvf,vertices,count,indices,indexCount,flags,caller);
    }
    if(native_terrain_owned_v1::enabled && native_terrain_owned_v1::ready) {
        perf_sections::Section perfRoute(perf_sections::RouteOwned);
        return native_terrain_owned_v1::Indexed(device,type,fvf,vertices,count,indices,indexCount,flags,caller);
    }
    if(ShadowRoleEnabled && ShadowRoleReady) {
        perf_sections::Section perfRoute(perf_sections::RouteShadowRole);
        return ShadowRoleIndexed(device,type,fvf,vertices,count,indices,indexCount,flags,caller);
    }
    perf_sections::Section perfRoute(perf_sections::Route);
    return IndexedAtCaller(device,type,fvf,vertices,count,indices,indexCount,flags,caller);
}
static HRESULT STDMETHODCALLTYPE TraceStrided(IDirect3DDevice7* device,D3DPRIMITIVETYPE type,DWORD fvf,D3DDRAWPRIMITIVESTRIDEDDATA* data,DWORD count,DWORD flags) {
    if(bw_compare::Original()) return reinterpret_cast<StridedFn>(OriginalTable[29])(device,type,fvf,data,count,flags);
    if(lit_survey::on) lit_survey::Note(device,fvf,count,_ReturnAddress(),_AddressOfReturnAddress(),2,0);   // [effects] lit_survey
    if(rain_lines::Pending()) rain_lines::Flush(device);   // [weather] rain_lines batch
    perf_sections::Section perfHook(perf_sections::Hook);
    void* caller=_ReturnAddress();
    ShadowRoleNestedScope nestedShadowRole;
    native_terrain_owned_v1::NestedScope nestedTerrainRole;
    native_terrain_primary_v1::NestedScope nestedPrimaryRole;
    auto role=BeginRoleDraw(device,"strided",type,fvf,count,0,flags,caller,data);
    InterlockedIncrement(&StridedCalls); Sample(device,"strided",type,fvf,nullptr,count,0,caller);
    return DispatchRoleDraw(role,device,fvf,data,"passthrough",[&]() {
        return reinterpret_cast<StridedFn>(OriginalTable[29])(device,type,fvf,data,count,flags);
    });
}
static HRESULT STDMETHODCALLTYPE TraceIndexedStrided(IDirect3DDevice7* device,D3DPRIMITIVETYPE type,DWORD fvf,D3DDRAWPRIMITIVESTRIDEDDATA* data,DWORD count,WORD* indices,DWORD indexCount,DWORD flags) {
    if(bw_compare::Original()) return reinterpret_cast<IndexedStridedFn>(OriginalTable[30])(device,type,fvf,data,count,indices,indexCount,flags);
    if(lit_survey::on) lit_survey::Note(device,fvf,count,_ReturnAddress(),_AddressOfReturnAddress(),3,0);   // [effects] lit_survey
    if(rain_lines::Pending()) rain_lines::Flush(device);   // [weather] rain_lines batch
    perf_sections::Section perfHook(perf_sections::Hook);
    void* caller=_ReturnAddress();
    ShadowRoleNestedScope nestedShadowRole;
    native_terrain_owned_v1::NestedScope nestedTerrainRole;
    native_terrain_primary_v1::NestedScope nestedPrimaryRole;
    auto role=BeginRoleDraw(device,"indexed-strided",type,fvf,count,indexCount,flags,caller,data,indices);
    InterlockedIncrement(&StridedCalls); Sample(device,"indexed-strided",type,fvf,nullptr,count,indexCount,caller,indices);
    return DispatchRoleDraw(role,device,fvf,data,"passthrough",[&]() {
        return reinterpret_cast<IndexedStridedFn>(OriginalTable[30])(device,type,fvf,data,count,indices,indexCount,flags);
    });
}
struct VbFormat { HRESULT result=E_FAIL; DWORD fvf=0; };
static VbFormat SampleVb(IDirect3DDevice7* device,D3DPRIMITIVETYPE type,IDirect3DVertexBuffer7* buffer,DWORD count,DWORD indexCount,void* caller) {
    D3DVERTEXBUFFERDESC desc={}; desc.dwSize=sizeof(desc);
    VbFormat format;
    if(buffer) format.result=buffer->GetVertexBufferDesc(&desc);
    if(SUCCEEDED(format.result)) {
        format.fvf=desc.dwFVF;
        Sample(device,"vertex-buffer",type,desc.dwFVF,nullptr,count,indexCount,caller);
    }
    return format;
}
static HRESULT STDMETHODCALLTYPE TraceVb(IDirect3DDevice7* device,D3DPRIMITIVETYPE type,IDirect3DVertexBuffer7* buffer,DWORD start,DWORD count,DWORD flags) {
    if(bw_compare::Original()) return reinterpret_cast<VbFn>(OriginalTable[31])(device,type,buffer,start,count,flags);
    if(lit_survey::on && buffer) { D3DVERTEXBUFFERDESC vd = {}; vd.dwSize = sizeof(vd); if(SUCCEEDED(buffer->GetVertexBufferDesc(&vd))) lit_survey::Note(device,vd.dwFVF,count,_ReturnAddress(),_AddressOfReturnAddress(),4,0); }   // [effects] lit_survey
    if(rain_lines::Pending()) rain_lines::Flush(device);   // [weather] rain_lines batch
    perf_sections::Section perfHook(perf_sections::Hook);
    void* caller=_ReturnAddress();
    ShadowRoleNestedScope nestedShadowRole;
    native_terrain_owned_v1::NestedScope nestedTerrainRole;
    native_terrain_primary_v1::NestedScope nestedPrimaryRole;
    DumpDraw(device,caller,_AddressOfReturnAddress(),0,nullptr,count,nullptr,0,0,"vertex-buffer");
    { HRESULT hudRes = D3D_OK; if (hud_3d_preview::TryHoldVb(device, type, buffer, start, count, nullptr, 0, flags, caller, &hudRes)) return hudRes; }
    auto role=BeginRoleDraw(device,"vertex-buffer",type,0,count,0,flags,caller,buffer,nullptr,start,false);
    InterlockedIncrement(&VertexBufferCalls); const auto format=SampleVb(device,type,buffer,count,0,caller);
    role.originalFvf=format.fvf; role.fvfKnown=SUCCEEDED(format.result); role.vbDescResult=format.result;
    return DispatchRoleDraw(role,device,format.fvf,buffer,"passthrough",[&]() {
        return reinterpret_cast<VbFn>(OriginalTable[31])(device,type,buffer,start,count,flags);
    });
}
// [objects] hide_intro_eyes (10 Dec 2026): the New Game opening cutscene draws its family (Data\Misc\Intro\nors_*.l3d)
// with separate eyeball and eyelid models (Data\Misc\Eyes), placed for the 2001 faces. The installed .bwsk sculpts
// have their own eyes, and the father's sculpt face sits elsewhere, so the 2001 eyes showed outside his face. 1 = those
// draws are skipped: indexed vertex-buffer draws from 0x8847D3 whose return chain holds one of the intro eye code's call
// sites (eyeballs 0x883B28 / 0x883E71, upper / lower eyelids 0x883F51 / 0x883FF4; seen only on these draws,
// captures/2026-12-10-intro-eyes/dump).
// 0 = drawn (old).
static bool HideIntroEyes = false;
static bool IsIntroEyeDraw(const void* returnSlot) {
    const auto* slot = static_cast<const DWORD*>(returnSlot);
    const size_t n = StackAvailableDwords(returnSlot, 96);
    for (size_t i = 1; i < n; ++i) {
        const DWORD value = slot[i];
        if (value == 0x00883b28u || value == 0x00883e71u || value == 0x00883f51u || value == 0x00883ff4u) return true;
    }
    return false;
}
// [effects] lit_additive=1 (10 Dec 2026, user playtest: the village and temple light beams were solid white columns, 2001 a
// faint pink glow): the game draws the beams through a vertex buffer with no vertex colour (XYZ | NORMAL | TEX1), Direct3D
// lighting on, and the colour and opacity in the material: diffuse black with alpha 0..0.42 (the beam's own pulse; 0 for its
// inner core), ambient (1, 0.27, 0.27), additive SRCALPHA / ONE, stage 0 texture x diffuse (colour and alpha). Remix takes no
// fixed-function lighting, so it saw white at opacity 1. For an additive (destination blend ONE) vertex-buffer draw with
// lighting on, no vertex colour and a black material diffuse (its lit colour then does not depend on the lights' direction:
// emissive + ambient x the material's ambient), that lit colour and the material's alpha are what Direct3D gives every vertex;
// they go to Remix as the texture factor, and stage 0's DIFFUSE arguments read TFACTOR for the draw (put back after).
// The game's own blend, texture and alpha operations are kept. 0 = old.
// lit_additive=2 (beams agent, same day; launch beams-band-b5): with =1 the beams vanished: the renderer's D3D-exact additive
// path (rtx.bwAdditiveExact / bwAdditiveDisplay, tuned against 2001 for the game's other additive sprites) takes only draws
// with vertex colours, and on its old path the texture factor did not reach the emission. =2 draws the beam as a strided draw
// whose vertices carry that lit colour and alpha (lighting off for the draw), so it takes the exact path like every other
// additive sprite: the 2001 faint shaft. lit_additive_alt=M@A-B,... (diagnostic): mode M in these camera frames.
namespace lit_additive {
// fprintf to the log under its lock (Log is defined further down).
static void LogLocked(const char* format, ...) {
    va_list args; va_start(args, format);
    AcquireSRWLockExclusive(&LogLock); vfprintf(LogFile, format, args); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    va_end(args);
}
static int on = 0;
static LONG altFrom[16] = {}, altTo[16] = {}; static int altMode[16] = {}; static int altCount = 0;
static int Now() {
    if (altCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < altCount; ++k) if (camera >= altFrom[k] && camera <= altTo[k]) return altMode[k];
    }
    return on;
}
// [effects] lit_blend=1 (19 Dec 2026, lit-blend job; default 0 = today's picture): with lit_additive 2, the same vertex-colour
// conversion also for ordinary alpha blends (SRCALPHA / INVSRCALPHA) with lighting on, no vertex colour and a black material
// diffuse (lit colour = emissive + ambient x material ambient, alpha = material diffuse alpha, as Direct3D 7 gives every
// vertex). Without it Remix saw such draws at opacity 1 and the texture's own colour (lb1 survey: a faint white blended effect
// at material alpha 0.03..0.13, a tinted one at 0.78, and alpha-tested meshes whose ambient tint was lost). Draws whose material
// diffuse is not black (their colour depends on the light's direction) are left to Remix's own lighting: baking Direct3D's
// lighting into them would light them twice. lit_blend_alt=V@A-B,... (diagnostic): value V in these camera frames.
static int blendOn = 0;
static LONG blendAltFrom[64] = {}, blendAltTo[64] = {}; static int blendAltValue[64] = {}; static int blendAltCount = 0;
static int BlendNow() {
    if (blendAltCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < blendAltCount; ++k) if (camera >= blendAltFrom[k] && camera <= blendAltTo[k]) return blendAltValue[k];
    }
    return blendOn;
}
struct Scope {
    IDirect3DDevice7* d = nullptr; DWORD factorWas = 0, args[4] = {}; bool set[4] = {}; int mode = 0;
    Scope(IDirect3DDevice7* device, IDirect3DVertexBuffer7* buffer, void* caller = nullptr) {
        mode = Now();
        if (!mode || !device || !buffer || interior::Inside()) return;
        DWORD blend = 0, dst = 0, src = 0, lighting = 0, specular = 0, zwrite = 0;
        if (FAILED(device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) || !blend) return;
        if (FAILED(device->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst))) return;
        device->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src);
        const bool ordinary = mode == 2 && dst == D3DBLEND_INVSRCALPHA && src == D3DBLEND_SRCALPHA && BlendNow();   // [effects] lit_blend
        if (dst != D3DBLEND_ONE && mode != 3 && !ordinary) return;
        if (FAILED(device->GetRenderState(D3DRENDERSTATE_LIGHTING, &lighting)) || !lighting) return;
        device->GetRenderState(D3DRENDERSTATE_SPECULARENABLE, &specular);
        device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zwrite);
        D3DVERTEXBUFFERDESC vd = {}; vd.dwSize = sizeof(vd);
        if (FAILED(buffer->GetVertexBufferDesc(&vd)) || (vd.dwFVF & (D3DFVF_DIFFUSE | D3DFVF_SPECULAR)) || (vd.dwFVF & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW) return;
        D3DMATERIAL7 m = {};
        if (FAILED(device->GetMaterial(&m))) return;
        const float tiny = 1.f / 512.f;
        const bool directional = m.diffuse.r > tiny || m.diffuse.g > tiny || m.diffuse.b > tiny;
        {   // [effects] lit_additive: each kind of lit blended draw without vertex colour, once (caller, texture, blend, material)
            static std::vector<unsigned long long> seen; static SRWLOCK seenLock = SRWLOCK_INIT;
            const unsigned long long key = (static_cast<unsigned long long>(DumpTextureKey(device)) * 31ull) ^ (unsigned long long)(uintptr_t)caller ^ (unsigned long long(src) << 40) ^ (unsigned long long(dst) << 48);
            AcquireSRWLockExclusive(&seenLock);
            const bool first = seen.size() < 200 && std::find(seen.begin(), seen.end(), key) == seen.end();
            if (first) seen.push_back(key);
            ReleaseSRWLockExclusive(&seenLock);
            if (first && LogFile) LogLocked("{\"event\":\"lit-blend\",\"frame\":%ld,\"mode\":%d,\"caller\":\"%p\",\"tex_key\":\"%016llX\",\"fvf\":%lu,\"src\":%lu,\"dst\":%lu,\"zwrite\":%lu,\"vertices\":%lu,\"diffuse\":[%.3f,%.3f,%.3f,%.3f],\"ambient\":[%.3f,%.3f,%.3f],\"emissive\":[%.3f,%.3f,%.3f]}\n",
                Frames, mode, caller, static_cast<unsigned long long>(DumpTextureKey(device)), vd.dwFVF, src, dst, zwrite, vd.dwNumVertices,
                m.diffuse.r, m.diffuse.g, m.diffuse.b, m.diffuse.a, m.ambient.r, m.ambient.g, m.ambient.b, m.emissive.r, m.emissive.g, m.emissive.b);
        }
        if (directional && mode != 3) return;              // light-direction dependent: left as before (mode 3 lights it per vertex)
        DWORD ambient = 0; device->GetRenderState(D3DRENDERSTATE_AMBIENT, &ambient);
        float c[3] = {m.emissive.r + float((ambient >> 16) & 0xff) / 255.f * m.ambient.r,
                      m.emissive.g + float((ambient >> 8) & 0xff) / 255.f * m.ambient.g,
                      m.emissive.b + float(ambient & 0xff) / 255.f * m.ambient.b};
        lightCount = 0;
        for (DWORD i = 0; i < 8; ++i) {   // the enabled lights' own ambient (the game's slots; not the bridge's own sky light)
            if (int(i) == sky_time::ownLight) continue;
            BOOL enabled = FALSE; D3DLIGHT7 light = {};
            if (FAILED(device->GetLightEnable(i, &enabled)) || !enabled || FAILED(device->GetLight(i, &light))) continue;
            if (directional) { lights[lightCount++] = light; continue; }   // mode 3: ambient and diffuse per vertex (Draw)
            c[0] += light.dcvAmbient.r * m.ambient.r; c[1] += light.dcvAmbient.g * m.ambient.g; c[2] += light.dcvAmbient.b * m.ambient.b;
        }
        material = m; base[0] = c[0]; base[1] = c[1]; base[2] = c[2];
        if (directional && (FAILED(device->GetTransform(D3DTRANSFORMSTATE_WORLD, &world)))) return;
        auto byte = [](float v) { return DWORD((std::min)(255.f, (std::max)(0.f, v * 255.f + .5f))); };
        const DWORD factor = (byte(m.diffuse.a) << 24) | (byte(c[0]) << 16) | (byte(c[1]) << 8) | byte(c[2]);
        static const D3DTEXTURESTAGESTATETYPE which[4] = {D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2};
        bool any = false;
        for (int k = 0; k < 4; ++k) { DWORD a = 0; if (SUCCEEDED(device->GetTextureStageState(0, which[k], &a)) && (a & D3DTA_SELECTMASK) == D3DTA_DIFFUSE) any = true; }
        if (!any) return;
        if (mode >= 2) {   // the lit colour as the vertices' own colour (Draw)
            if ((vd.dwFVF & D3DFVF_POSITION_MASK) != D3DFVF_XYZ || (vd.dwFVF & 0xFFFF0000u)) return;   // 2-D texture coordinates only
            if (directional && !(vd.dwFVF & D3DFVF_NORMAL)) return;
            fvf = vd.dwFVF; colour = factor; d = device; vb = buffer; vbCount = vd.dwNumVertices; perVertex = directional;
            return;
        }
        if (FAILED(device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &factorWas))) return;
        d = device;
        d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, factor);
        for (int k = 0; k < 4; ++k) {
            if (FAILED(d->GetTextureStageState(0, which[k], &args[k])) || (args[k] & D3DTA_SELECTMASK) != D3DTA_DIFFUSE) continue;
            set[k] = SUCCEEDED(d->SetTextureStageState(0, which[k], (args[k] & ~DWORD(D3DTA_SELECTMASK)) | D3DTA_TFACTOR));
        }
        InterlockedIncrement(&draws);
    }
    // mode 2: the draw as a strided one whose vertices carry the lit colour and alpha (XYZ [| NORMAL] | DIFFUSE | TEXn), lighting
    // off for it, so the renderer sees the game's own additive colour as it does for sprites with vertex colours (its exact,
    // display-referred additive path, rtx.bwAdditiveExact / bwAdditiveDisplay, which takes only draws with vertex colours).
    // False = not drawn (the caller draws the vertex buffer as before).
    bool Draw(D3DPRIMITIVETYPE type, DWORD start, DWORD count, WORD* indices, DWORD indexCount, DWORD flags, HRESULT* result) {
        if (!vb || !d || !count || start + count > vbCount) return false;
        const DWORD in = 12 + ((fvf & D3DFVF_NORMAL) ? 12 : 0), tex = 8 * ((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT);
        const DWORD stride = in + tex, outStride = stride + 4;
        void* data = nullptr; DWORD size = 0;
        if (FAILED(vb->Lock(DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, &data, &size)) || !data) return false;
        if (size && size < (start + count) * stride) { vb->Unlock(); return false; }
        static thread_local std::vector<unsigned char> out;
        out.resize(size_t(count) * outStride);
        const unsigned char* src = static_cast<const unsigned char*>(data) + size_t(start) * stride;
        for (DWORD i = 0; i < count; ++i) {
            unsigned char* o = out.data() + size_t(i) * outStride;
            const unsigned char* s = src + size_t(i) * stride;
            DWORD v = colour;
            if (perVertex) v = Lit(reinterpret_cast<const float*>(s), reinterpret_cast<const float*>(s + 12));
            memcpy(o, s, in); memcpy(o + in, &v, 4); memcpy(o + in + 4, s + in, tex);
        }
        vb->Unlock();
        DWORD lightingWas = TRUE; d->GetRenderState(D3DRENDERSTATE_LIGHTING, &lightingWas);
        d->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
        *result = reinterpret_cast<IndexedFn>(OriginalTable[26])(d, type, fvf | D3DFVF_DIFFUSE, out.data(), count, indices, indexCount, flags);
        d->SetRenderState(D3DRENDERSTATE_LIGHTING, lightingWas);
        InterlockedIncrement(&draws);
        return true;
    }
    ~Scope() {
        if (!d || vb) return;
        static const D3DTEXTURESTAGESTATETYPE which[4] = {D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2};
        for (int k = 0; k < 4; ++k) if (set[k]) d->SetTextureStageState(0, which[k], args[k]);
        d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, factorWas);
    }
    // mode 3: Direct3D 7's vertex lighting for one vertex (model-space position and normal through the world matrix):
    // emissive + ambient x (ambient state + each light's ambient x attenuation x spot) + diffuse x each light's diffuse x N.L x
    // attenuation x spot; alpha = the material's diffuse alpha. Specular (a separate colour, added after the texture) is left out.
    DWORD Lit(const float* p, const float* n) const {
        const D3DMATRIX& w = world;
        const float P[3] = {p[0] * w._11 + p[1] * w._21 + p[2] * w._31 + w._41, p[0] * w._12 + p[1] * w._22 + p[2] * w._32 + w._42, p[0] * w._13 + p[1] * w._23 + p[2] * w._33 + w._43};
        float N[3] = {n[0] * w._11 + n[1] * w._21 + n[2] * w._31, n[0] * w._12 + n[1] * w._22 + n[2] * w._32, n[0] * w._13 + n[1] * w._23 + n[2] * w._33};
        const float nl = std::sqrt(N[0] * N[0] + N[1] * N[1] + N[2] * N[2]);
        if (nl > 1e-6f) for (float& x : N) x /= nl;
        float c[3] = {base[0], base[1], base[2]};   // emissive + ambient state x material ambient
        for (int k = 0; k < lightCount; ++k) {
            const D3DLIGHT7& l = lights[k];
            float L[3], att = 1.f, spot = 1.f;
            if (l.dltType == D3DLIGHT_DIRECTIONAL) { L[0] = -l.dvDirection.x; L[1] = -l.dvDirection.y; L[2] = -l.dvDirection.z; }
            else {
                L[0] = l.dvPosition.x - P[0]; L[1] = l.dvPosition.y - P[1]; L[2] = l.dvPosition.z - P[2];
                const float dist = std::sqrt(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
                if (l.dvRange > 0.f && dist > l.dvRange) continue;
                const float a = l.dvAttenuation0 + l.dvAttenuation1 * dist + l.dvAttenuation2 * dist * dist;
                att = a > 1e-6f ? 1.f / a : 1.f;
                if (l.dltType == D3DLIGHT_SPOT && dist > 1e-6f) {
                    const float dl = std::sqrt(l.dvDirection.x * l.dvDirection.x + l.dvDirection.y * l.dvDirection.y + l.dvDirection.z * l.dvDirection.z);
                    const float rho = dl > 1e-6f ? -(L[0] * l.dvDirection.x + L[1] * l.dvDirection.y + L[2] * l.dvDirection.z) / (dist * dl) : 1.f;
                    const float cp = std::cos(l.dvPhi * .5f), ct = std::cos(l.dvTheta * .5f);
                    spot = rho <= cp ? 0.f : rho >= ct ? 1.f : std::pow((std::max)(0.f, (rho - cp) / (std::max)(1e-6f, ct - cp)), l.dvFalloff > 0.f ? l.dvFalloff : 1.f);
                }
            }
            const float ll = std::sqrt(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
            const float ndl = ll > 1e-6f ? (std::max)(0.f, (N[0] * L[0] + N[1] * L[1] + N[2] * L[2]) / ll) : 0.f;
            const float f = att * spot;
            c[0] += f * (l.dcvAmbient.r * material.ambient.r + ndl * l.dcvDiffuse.r * material.diffuse.r);
            c[1] += f * (l.dcvAmbient.g * material.ambient.g + ndl * l.dcvDiffuse.g * material.diffuse.g);
            c[2] += f * (l.dcvAmbient.b * material.ambient.b + ndl * l.dcvDiffuse.b * material.diffuse.b);
        }
        auto byte = [](float v) { return DWORD((std::min)(255.f, (std::max)(0.f, v * 255.f + .5f))); };
        return (byte(material.diffuse.a) << 24) | (byte(c[0]) << 16) | (byte(c[1]) << 8) | byte(c[2]);
    }
    DWORD fvf = 0, colour = 0, vbCount = 0; IDirect3DVertexBuffer7* vb = nullptr;
    bool perVertex = false; D3DMATERIAL7 material = {}; D3DMATRIX world = {}; float base[3] = {}; D3DLIGHT7 lights[8] = {}; int lightCount = 0;
};
}
// [effects] lit_survey=1 (19 Dec 2026, lit-blend job, diagnostic; default 0): every blended draw with Direct3D lighting on and no
// vertex colour (no DIFFUSE / SPECULAR in the FVF, not pre-transformed), at every draw entry point and before any route: one
// "lit-survey-sig" line per kind (entry, caller, renderer at +0x28 / +0x30, texture, blend, material, ambient state, lights, stage 0,
// the colour Direct3D 7 gives a vertex with no directional term, which route took it), then "lit-survey-count" lines with each
// kind's draws per 100 camera frames. route: 0 none of the lit routes, 1 lit_additive vertex colour (modes 2/3), 2 lit_additive
// texture factor (mode 1), 3 cloud_vb_sky, 4 miracle_shell_fix, 5 lit_additive off or refused.
namespace lit_survey {
struct Sig { unsigned long long h; LONG draws; LONG vertices; };
static std::vector<Sig> sigs; static SRWLOCK lock = SRWLOCK_INIT; static LONG window = -1;
static const char* kinds[] = {"primitive", "indexed", "strided", "indexed-strided", "vb", "indexed-vb"};
static void Flush(LONG camera) {
    if (!LogFile) return;
    for (size_t i = 0; i < sigs.size(); ++i) if (sigs[i].draws) {
        fprintf(LogFile, "{\"event\":\"lit-survey-count\",\"camera\":%ld,\"id\":%zu,\"draws\":%ld,\"vertices\":%ld}\n", camera, i, sigs[i].draws, sigs[i].vertices);
        sigs[i].draws = 0; sigs[i].vertices = 0;
    }
    fflush(LogFile);
}
static void Note(IDirect3DDevice7* d, DWORD fvf, DWORD count, void* caller, void* slot, int kind, int route) {
    if (!on || !d || !LogFile || (fvf & (D3DFVF_DIFFUSE | D3DFVF_SPECULAR)) || (fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW || !(fvf & D3DFVF_POSITION_MASK)) return;
    DWORD blend = 0, lighting = 0;
    if (FAILED(d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) || !blend || FAILED(d->GetRenderState(D3DRENDERSTATE_LIGHTING, &lighting)) || !lighting) return;
    DWORD src = 0, dst = 0, zw = 0, ze = 0, at = 0, amb = 0, cv = 0, dms = 0, tf = 0, st[6] = {};
    d->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src); d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst); d->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zw);
    d->GetRenderState(D3DRENDERSTATE_ZENABLE, &ze); d->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &at); d->GetRenderState(D3DRENDERSTATE_AMBIENT, &amb);
    d->GetRenderState(D3DRENDERSTATE_COLORVERTEX, &cv); d->GetRenderState(D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, &dms); d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &tf);
    static const D3DTEXTURESTAGESTATETYPE ts[6] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2};
    for (int k = 0; k < 6; ++k) d->GetTextureStageState(0, ts[k], &st[k]);
    D3DMATERIAL7 m = {}; d->GetMaterial(&m);
    float la[3] = {}; int lights = 0, diffuseLights = 0;
    for (DWORD i = 0; i < 8; ++i) {
        if (int(i) == sky_time::ownLight) continue;
        BOOL en = FALSE; D3DLIGHT7 l = {};
        if (FAILED(d->GetLightEnable(i, &en)) || !en || FAILED(d->GetLight(i, &l))) continue;
        ++lights; la[0] += l.dcvAmbient.r; la[1] += l.dcvAmbient.g; la[2] += l.dcvAmbient.b;
        if (l.dcvDiffuse.r > 0.f || l.dcvDiffuse.g > 0.f || l.dcvDiffuse.b > 0.f) ++diffuseLights;
    }
    const float A[3] = {float((amb >> 16) & 0xff) / 255.f, float((amb >> 8) & 0xff) / 255.f, float(amb & 0xff) / 255.f};
    float c[3]; for (int k = 0; k < 3; ++k) c[k] = (&m.emissive.r)[k] + (A[k] + la[k]) * (&m.ambient.r)[k];
    IDirectDrawSurface7* t = nullptr; uintptr_t surface = 0;
    if (SUCCEEDED(d->GetTexture(0, &t)) && t) { surface = reinterpret_cast<uintptr_t>(t); t->Release(); }
    static std::unordered_map<uintptr_t, unsigned long long> keys;
    DWORD r28 = 0, r30 = 0; if (slot) { StackReadDword(slot, 0x28u, r28); StackReadDword(slot, 0x30u, r30); }
    auto q = [](float v) { return unsigned long long((std::max)(0.f, (std::min)(4.f, v)) * 64.f + .5f); };
    AcquireSRWLockExclusive(&lock);
    unsigned long long key = 0;
    if (surface) { auto it = keys.find(surface); if (it != keys.end()) key = it->second; else { key = DumpTextureKey(d); if (keys.size() < 4096) keys[surface] = key; } }
    unsigned long long h = key * 1099511628211ull;
    for (unsigned long long v : {unsigned long long(kind), unsigned long long(uintptr_t(caller)), unsigned long long(r28), unsigned long long(r30), unsigned long long(src), unsigned long long(dst),
                                 unsigned long long(zw), unsigned long long(fvf), unsigned long long(route), unsigned long long(amb), q(m.diffuse.r), q(m.diffuse.g), q(m.diffuse.b), q(m.diffuse.a),
                                 q(m.ambient.r), q(m.ambient.g), q(m.ambient.b), q(m.emissive.r), q(m.emissive.g), q(m.emissive.b), q(la[0]), q(la[1]), q(la[2])})
        h = (h ^ v) * 1099511628211ull;
    const LONG camera = bw_capture::CameraFrameNow();
    if (camera / 100 != window) { if (window >= 0) Flush(window * 100); window = camera / 100; }
    size_t id = sigs.size();
    for (size_t i = 0; i < sigs.size(); ++i) if (sigs[i].h == h) { id = i; break; }
    if (id == sigs.size() && sigs.size() < 4000) {
        sigs.push_back({h, 0, 0});
        fprintf(LogFile, "{\"event\":\"lit-survey-sig\",\"id\":%zu,\"camera\":%ld,\"kind\":\"%s\",\"route\":%d,\"lit_mode\":%d,\"caller\":\"%p\",\"r28\":\"%08lx\",\"r30\":\"%08lx\","
            "\"tex_key\":\"%016llX\",\"fvf\":%lu,\"count\":%lu,\"src\":%lu,\"dst\":%lu,\"zwrite\":%lu,\"zenable\":%lu,\"atest\":%lu,\"colorvertex\":%lu,\"diffuse_src\":%lu,"
            "\"stage0\":[%lu,%lu,%lu,%lu,%lu,%lu],\"tfactor\":\"%08lx\",\"mat_diffuse\":[%.3f,%.3f,%.3f,%.3f],\"mat_ambient\":[%.3f,%.3f,%.3f],\"mat_emissive\":[%.3f,%.3f,%.3f],"
            "\"ambient_state\":\"%08lx\",\"lights\":%d,\"diffuse_lights\":%d,\"light_ambient\":[%.3f,%.3f,%.3f],\"lit_colour\":[%.3f,%.3f,%.3f,%.3f]}\n",
            id, camera, kinds[kind], route, lit_additive::on, caller, r28, r30, key, fvf, count, src, dst, zw, ze, at, cv, dms, st[0], st[1], st[2], st[3], st[4], st[5], tf,
            m.diffuse.r, m.diffuse.g, m.diffuse.b, m.diffuse.a, m.ambient.r, m.ambient.g, m.ambient.b, m.emissive.r, m.emissive.g, m.emissive.b, amb, lights, diffuseLights,
            la[0], la[1], la[2], c[0], c[1], c[2], m.diffuse.a);
    }
    if (id < sigs.size()) { ++sigs[id].draws; sigs[id].vertices += LONG(count); }
    ReleaseSRWLockExclusive(&lock);
}
}
// [weather] storm_cloud_vb=1 (19 Dec 2026, storm-miracle job; state and options in Weather.inc storm_clouds): the storm miracle's
// cloud (SPELL_AT_POS magic 17 makes a storm in the storm list [0xEEA37C] like the weather's) is drawn by the mist class's
// vertex-buffer route (0x8847D3, 0x7FA57C at +0xA0), which storm_cloud_world (the 0x82F919 route only) never saw: [sky]
// cloud_vb_sky pinned its puffs into the sky behind the land, so only storm_shade's dark ground showed. Here a mist VB draw whose
// cloud object (on the stack at a slot learnt once by also checking that the draw's world centre lies on that cloud) belongs to a
// live storm is drawn as the 0x82F919 route's storm clouds are: its vertices taken to world space (the world matrix applied, the
// game's lighting folded into the vertex colour as lit_additive mode 3 does, lighting off), then a colour pass (SRCALPHA / ONE,
// texture factor 0xFFFEFDF3) and a coverage pass (white x the same alpha, a hair nearer the camera, [weather] over_mark's
// 0xFFFEFDF1), storm_cloud_passes times, for the renderer's display-space blend (rtx.bwBlendDisplay*). Fair-weather clouds and
// other mist are left alone. Not in 2001 frames (the compare route returns first) nor with 'colour game'.
namespace storm_cloud_vb {
static volatile LONG drawn = 0, missed = 0;
static LONG told = 0, toldMiss = 0, lastLine = -1;
static bool IsMistVb(void* caller, const void* returnSlot) {
    DWORD ret = 0;
    return caller == reinterpret_cast<void*>(0x008847d3) && returnSlot && StackReadDword(returnSlot, 0xa0u, ret) && ret == 0x007fa57cu;
}
// 19 Dec 2026 follow-up (cost): the batches (storm_cloud_vb=1/3/4), one per texture and stage 0 setting, drawn together at
// EndScene (st7: drawn at the next other draw, a frame's ~50 puffs had become ~9 batches). The game's states at a batch's first
// puff are kept (with its textures, VIEW, PROJECTION and viewport), so it is drawn as the game would have drawn it.
struct V { float p[3]; DWORD c; float uv[2]; };
static LONG flushes = 0, batchedPuffs = 0, skippedPuffs = 0, extraLayers = 0;
static double cpuMs = 0;
struct Cpu { LARGE_INTEGER t0; Cpu() { QueryPerformanceCounter(&t0); } ~Cpu() { LARGE_INTEGER t1, f; QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&f); cpuMs += double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(f.QuadPart); } };
static const D3DRENDERSTATETYPE rsKeys[] = {D3DRENDERSTATE_LIGHTING, D3DRENDERSTATE_SRCBLEND, D3DRENDERSTATE_DESTBLEND, D3DRENDERSTATE_ALPHABLENDENABLE,
    D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_ZWRITEENABLE, D3DRENDERSTATE_ZFUNC, D3DRENDERSTATE_CULLMODE, D3DRENDERSTATE_ALPHATESTENABLE, D3DRENDERSTATE_ALPHAREF,
    D3DRENDERSTATE_ALPHAFUNC, D3DRENDERSTATE_FOGENABLE, D3DRENDERSTATE_TEXTUREFACTOR, D3DRENDERSTATE_COLORVERTEX, D3DRENDERSTATE_SPECULARENABLE};
static const DWORD tsStage[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1};
static const D3DTEXTURESTAGESTATETYPE tsKeys[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2,
    D3DTSS_TEXCOORDINDEX, D3DTSS_ADDRESSU, D3DTSS_ADDRESSV, D3DTSS_MAGFILTER, D3DTSS_MINFILTER, D3DTSS_MIPFILTER, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTSS_COLOROP, D3DTSS_ALPHAOP};
constexpr int rsCount = int(sizeof(rsKeys) / sizeof(rsKeys[0])), tsCount = int(sizeof(tsKeys) / sizeof(tsKeys[0]));
struct DeviceState {
    DWORD rs[rsCount] = {}, ts[tsCount] = {}; D3DMATRIX w = {}, v = {}, p = {}; D3DVIEWPORT7 vp = {}; IDirectDrawSurface7* tex[2] = {};
    void Save(IDirect3DDevice7* d) {
        for (int k = 0; k < rsCount; ++k) d->GetRenderState(rsKeys[k], &rs[k]);
        for (int k = 0; k < tsCount; ++k) d->GetTextureStageState(tsStage[k], tsKeys[k], &ts[k]);
        d->GetTransform(D3DTRANSFORMSTATE_WORLD, &w); d->GetTransform(D3DTRANSFORMSTATE_VIEW, &v); d->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &p);
        d->GetViewport(&vp); d->GetTexture(0, &tex[0]); d->GetTexture(1, &tex[1]);   // held (Get adds a reference) until Release
    }
    void Load(IDirect3DDevice7* d) const {
        for (int k = 0; k < rsCount; ++k) d->SetRenderState(rsKeys[k], rs[k]);
        for (int k = 0; k < tsCount; ++k) d->SetTextureStageState(tsStage[k], tsKeys[k], ts[k]);
        d->SetTransform(D3DTRANSFORMSTATE_WORLD, const_cast<D3DMATRIX*>(&w)); d->SetTransform(D3DTRANSFORMSTATE_VIEW, const_cast<D3DMATRIX*>(&v));
        d->SetTransform(D3DTRANSFORMSTATE_PROJECTION, const_cast<D3DMATRIX*>(&p)); d->SetViewport(const_cast<D3DVIEWPORT7*>(&vp));
        d->SetTexture(0, tex[0]); d->SetTexture(1, tex[1]);
    }
    void Release() { for (auto& t : tex) if (t) { t->Release(); t = nullptr; } }
};
struct Batch {
    IDirect3DDevice7* device = nullptr; DeviceState state; DWORD stage[6] = {}, flags = 0; float eye[3] = {};
    std::vector<V> v; std::vector<WORD> i;
};
static Batch batches[4];
static bool Pending() { for (const Batch& k : batches) if (k.device) return true; return false; }
static void Discard(Batch& k) { k.v.clear(); k.i.clear(); k.state.Release(); k.device = nullptr; }
static void FlushOne(IDirect3DDevice7* d, Batch& k) {
    if (!k.device) return;
    if (d != k.device || k.v.empty() || k.i.empty()) { Discard(k); return; }
    Cpu timer;
    ++flushes;
    DeviceState now; now.Save(d);
    k.state.Load(d);
    D3DMATRIX identity = {}; identity._11 = identity._22 = identity._33 = identity._44 = 1.f;
    d->SetTransform(D3DTRANSFORMSTATE_WORLD, &identity);
    d->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    d->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
    d->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE);
    d->SetTextureStageState(0, D3DTSS_COLORARG1, k.stage[1]); d->SetTextureStageState(0, D3DTSS_COLORARG2, k.stage[2]);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG1, k.stage[4]); d->SetTextureStageState(0, D3DTSS_ALPHAARG2, k.stage[5]);
    const DWORD outFvf = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1;
    const DWORD n = DWORD(k.v.size()), ni = DWORD(k.i.size());
    // The colour pass in the game's place, then the coverage pass (white x the same alpha) a hair nearer the camera.
    d->SetTextureStageState(0, D3DTSS_COLOROP, k.stage[0]);
    d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEFDF3u);
    if (storm_clouds::VbNow() != 5)   // storm_cloud_vb=5 (diagnostic, cost): the coverage pass alone
        reinterpret_cast<IndexedFn>(OriginalTable[26])(d, D3DPT_TRIANGLELIST, outFvf, k.v.data(), n, k.i.data(), ni, k.flags);
    static std::vector<V> cover;
    cover = k.v;
    for (V& q : cover) { for (int j = 0; j < 3; ++j) q.p[j] = k.eye[j] + (q.p[j] - k.eye[j]) * 0.997f; q.c |= 0x00ffffffu; }
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2); d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, blend_display::Scope::overMark ? 0xFFFEFDF1u : 0xFFFEFDF2u);
    reinterpret_cast<IndexedFn>(OriginalTable[26])(d, D3DPT_TRIANGLELIST, outFvf, cover.data(), n, k.i.data(), ni, k.flags);
    now.Load(d); now.Release();
    Discard(k);
}
static void Flush(IDirect3DDevice7* d) { for (Batch& k : batches) FlushOne(d, k); }
// storm_cloud_vb_log (diagnostic): one line a frame of the mist VB draws near a storm: how many would be taken (eligible), below the
// lift (low), beyond the reach (far), their centres' height range, summed and largest material alpha, and the eligible ones' screen
// box and alpha-weighted centre (0..1 of the viewport), in 2001 frames (original 1) and ours alike.
static bool LogNow() { const LONG f = bw_capture::CameraFrameNow(); return f >= storm_clouds::vbLogFrom && f <= storm_clouds::vbLogTo; }
struct Survey { LONG frame = -1, camera = -1; int original = 0, mode = 0, near_ = 0, elig = 0, low = 0, far_ = 0; float ylo = 1e30f, yhi = -1e30f, amax = 0.f, bb[4] = {1e30f, 1e30f, -1e30f, -1e30f}; double asum = 0, cx = 0, cy = 0, cw = 0; };
static Survey survey;
static void SurveyPrint() {
    if (survey.frame < 0 || !LogFile) return;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"storm-cloud-vb-survey\",\"frame\":%ld,\"camera\":%ld,\"original\":%d,\"mode\":%d,\"near\":%d,\"eligible\":%d,\"low\":%d,\"far\":%d,\"y\":[%.1f,%.1f],\"alpha\":[%.3f,%.3f],\"box\":[%.3f,%.3f,%.3f,%.3f],\"centre\":[%.3f,%.3f]}\n",
        survey.frame, survey.camera, survey.original, survey.mode, survey.near_, survey.elig, survey.low, survey.far_, survey.ylo, survey.yhi, survey.asum, survey.amax,
        survey.bb[0], survey.bb[1], survey.bb[2], survey.bb[3], survey.cw > 0 ? survey.cx / survey.cw : -1.0, survey.cw > 0 ? survey.cy / survey.cw : -1.0);
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
}
static void SurveyVb(IDirect3DDevice7* d, IDirect3DVertexBuffer7* buffer, DWORD start, DWORD count, const WORD* indices, DWORD indexCount, bool original) {
    if (!d || !buffer || !indices || !indexCount || !count) return;
    if (survey.frame != Frames) { SurveyPrint(); survey = Survey(); survey.frame = Frames; survey.camera = bw_capture::CameraFrameNow(); survey.original = original ? 1 : 0; survey.mode = storm_clouds::VbNow(); }
    D3DVERTEXBUFFERDESC vd = {}; vd.dwSize = sizeof(vd);
    if (FAILED(buffer->GetVertexBufferDesc(&vd)) || (vd.dwFVF & D3DFVF_POSITION_MASK) != D3DFVF_XYZ || start + count > vd.dwNumVertices) return;
    const DWORD fvf = vd.dwFVF;
    const DWORD stride = 12 + ((fvf & D3DFVF_NORMAL) ? 12 : 0) + ((fvf & D3DFVF_DIFFUSE) ? 4 : 0) + ((fvf & D3DFVF_SPECULAR) ? 4 : 0) + 8 * ((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT);
    static std::vector<float> pts;
    {
        void* data = nullptr; DWORD size = 0;
        if (FAILED(buffer->Lock(DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, &data, &size)) || !data) return;
        if (size && size < (start + count) * stride) { buffer->Unlock(); return; }
        pts.resize(size_t(count) * 3);
        for (DWORD i = 0; i < count; ++i) memcpy(&pts[size_t(i) * 3], static_cast<const unsigned char*>(data) + size_t(start + i) * stride, 12);
        buffer->Unlock();
    }
    D3DMATRIX w = {}, v = {}, p = {}; D3DVIEWPORT7 vp = {};
    d->GetTransform(D3DTRANSFORMSTATE_WORLD, &w); d->GetTransform(D3DTRANSFORMSTATE_VIEW, &v); d->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &p); d->GetViewport(&vp);
    double sum[3] = {}; DWORD used = 0;
    for (DWORD i = 0; i < count; ++i) {
        float* q = &pts[size_t(i) * 3]; const float x = q[0], y = q[1], z = q[2];
        q[0] = x * w._11 + y * w._21 + z * w._31 + w._41; q[1] = x * w._12 + y * w._22 + z * w._32 + w._42; q[2] = x * w._13 + y * w._23 + z * w._33 + w._43;
    }
    for (DWORD k = 0; k < indexCount; ++k) if (indices[k] < count) { for (int j = 0; j < 3; ++j) sum[j] += pts[size_t(indices[k]) * 3 + j]; ++used; }
    if (!used) return;
    const float c[3] = {float(sum[0] / used), float(sum[1] / used), float(sum[2] / used)};
    int cls = 0; float nearH = 1e30f;
    for (const storm_clouds::Storm& st : storm_clouds::storms) {
        if (st.made) continue;
        const float dx = c[0] - st.p[0], dz = c[2] - st.p[2], h = std::sqrt(dx * dx + dz * dz) / st.radius;
        if (h > 3.f || h >= nearH) continue;
        nearH = h;
        cls = h > storm_clouds::vbReach ? 3 : c[1] < st.p[1] + storm_clouds::vbLift ? 2 : 1;
    }
    if (!cls) return;
    D3DMATERIAL7 m = {}; d->GetMaterial(&m);
    const float a = m.diffuse.a;
    ++survey.near_; if (cls == 1) ++survey.elig; else if (cls == 2) ++survey.low; else ++survey.far_;
    survey.ylo = (std::min)(survey.ylo, c[1]); survey.yhi = (std::max)(survey.yhi, c[1]);
    if (cls != 1) return;
    survey.asum += a; survey.amax = (std::max)(survey.amax, a);
    auto project = [&](const float* q, float& sx, float& sy) {
        float e[4];
        for (int j = 0; j < 4; ++j) e[j] = q[0] * (&v._11)[0 * 4 + j] + q[1] * (&v._11)[1 * 4 + j] + q[2] * (&v._11)[2 * 4 + j] + (&v._11)[3 * 4 + j];
        float cl[4];
        for (int j = 0; j < 4; ++j) cl[j] = e[0] * (&p._11)[0 * 4 + j] + e[1] * (&p._11)[1 * 4 + j] + e[2] * (&p._11)[2 * 4 + j] + e[3] * (&p._11)[3 * 4 + j];
        if (!(cl[3] > 0.01f)) return false;
        sx = (cl[0] / cl[3] + 1.f) * .5f; sy = (1.f - cl[1] / cl[3]) * .5f;
        return true;
    };
    for (DWORD i = 0; i < count; ++i) {
        float sx, sy;
        if (!project(&pts[size_t(i) * 3], sx, sy)) continue;
        survey.bb[0] = (std::min)(survey.bb[0], sx); survey.bb[1] = (std::min)(survey.bb[1], sy); survey.bb[2] = (std::max)(survey.bb[2], sx); survey.bb[3] = (std::max)(survey.bb[3], sy);
    }
    float sx, sy;
    if (project(c, sx, sy)) { survey.cx += sx * a; survey.cy += sy * a; survey.cw += a; }
}
// Draws the storm cloud; false = not one (or not drawable): the caller goes on as before.
static bool Draw(IDirect3DDevice7* d, void* caller, const void* returnSlot, D3DPRIMITIVETYPE type, IDirect3DVertexBuffer7* buffer,
                 DWORD start, DWORD count, WORD* indices, DWORD indexCount, DWORD flags, HRESULT* result) {
    const int mode = storm_clouds::VbNow();
    if ((!mode && !storm_clouds::vbAtCount) || !d || !buffer || !IsMistVb(caller, returnSlot)) return false;
    if (LogNow()) SurveyVb(d, buffer, start, count, indices, indexCount, false);   // storm_cloud_vb_log (diagnostic)
    Cpu timer;
    // Why a mist VB draw is not taken (counts in the storm-cloud-vb-count line; 19 Dec diagnostic).
    static volatile LONG why[6] = {};
    D3DVERTEXBUFFERDESC vd = {}; vd.dwSize = sizeof(vd);
    const bool fvfOk = SUCCEEDED(buffer->GetVertexBufferDesc(&vd)) && (vd.dwFVF & D3DFVF_POSITION_MASK) == D3DFVF_XYZ && !(vd.dwFVF & 0xFFFF0000u) &&
        ((vd.dwFVF & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT) >= 1 && start + count <= vd.dwNumVertices && count && indices && indexCount;
    const int reason = !storm_clouds::mode ? 1 : storm_clouds::storms.empty() ? 2 : (BWTourGameColour || interior::Inside()) ? 3 : !fvfOk ? 4 : 0;
    InterlockedIncrement(&why[reason]);
    if (LogFile && Frames / 300 != lastLine) {
        lastLine = Frames / 300;
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"storm-cloud-vb-count\",\"frame\":%ld,\"camera\":%ld,\"drawn\":%ld,\"missed\":%ld,\"why\":[%ld,%ld,%ld,%ld,%ld],\"fvf\":%lu,\"cpu_ms\":%.2f,\"flushes\":%ld,\"batched\":%ld,\"skipped\":%ld,\"extra\":%ld,\"storms\":[",
            Frames, bw_capture::CameraFrameNow(), drawn, missed, why[0], why[1], why[2], why[3], why[4], vd.dwFVF, cpuMs, flushes, batchedPuffs, skippedPuffs, extraLayers);
        cpuMs = 0;
        int g = 0;
        for (DWORD st = weather_tools::Dword(0x00eea37c); st && g < 8; st = weather_tools::Dword(st + 0x3bc), ++g) {
            float pos[3] = {}, rad = 0.f; DWORD dead = 0; int made = 0, n28 = 0;
            weather_tools::Readable(st + 0xa0, pos, 12); weather_tools::Readable(st + 0xb0, &rad, 4); weather_tools::Readable(st + 0x94, &dead, 4);
            weather_tools::Readable(st + 0xb8, &made, 4); weather_tools::Readable(st + 0x28, &n28, 4);
            fprintf(LogFile, "%s[\"%08lx\",%.0f,%.0f,%.0f,%.0f,%lu,%d,%d]", g ? "," : "", st, pos[0], pos[1], pos[2], rad, dead, made, n28);
        }
        fprintf(LogFile, "]}\n");
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    if (reason) return false;
    const DWORD fvf = vd.dwFVF;
    DWORD at = 12; const DWORD normalAt = (fvf & D3DFVF_NORMAL) ? at : 0; if (fvf & D3DFVF_NORMAL) at += 12;
    const DWORD diffuseAt = (fvf & D3DFVF_DIFFUSE) ? at : 0; if (fvf & D3DFVF_DIFFUSE) at += 4;
    if (fvf & D3DFVF_SPECULAR) at += 4;
    const DWORD texAt = at, stride = at + 8 * ((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT);
    static thread_local std::vector<unsigned char> raw;
    {
        void* data = nullptr; DWORD size = 0;
        if (FAILED(buffer->Lock(DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, &data, &size)) || !data) return false;
        if (size && size < (start + count) * stride) { buffer->Unlock(); return false; }
        raw.resize(size_t(count) * stride);
        memcpy(raw.data(), static_cast<const unsigned char*>(data) + size_t(start) * stride, raw.size());
        buffer->Unlock();
    }
    D3DMATRIX w = {};
    if (FAILED(d->GetTransform(D3DTRANSFORMSTATE_WORLD, &w))) return false;
    static thread_local std::vector<V> out;
    out.resize(count);
    double sum[3] = {}; DWORD used = 0;
    for (DWORD i = 0; i < count; ++i) {
        const float* q = reinterpret_cast<const float*>(raw.data() + size_t(i) * stride);
        V& v = out[i];
        v.p[0] = q[0] * w._11 + q[1] * w._21 + q[2] * w._31 + w._41;
        v.p[1] = q[0] * w._12 + q[1] * w._22 + q[2] * w._32 + w._42;
        v.p[2] = q[0] * w._13 + q[1] * w._23 + q[2] * w._33 + w._43;
        memcpy(v.uv, raw.data() + size_t(i) * stride + texAt, 8);
    }
    for (DWORD k = 0; k < indexCount; ++k) if (indices[k] < count) { for (int j = 0; j < 3; ++j) sum[j] += out[indices[k]].p[j]; ++used; }
    if (!used) return false;
    const float centre[3] = {float(sum[0] / used), float(sum[1] / used), float(sum[2] / used)};
    // Which cloud: the learnt stack slot, else learn it (a slot holding a live storm cloud whose position is the nearest cloud to
    // this draw's centre, within its reach, nearer than any fair-weather cloud).
    const DWORD* slot = static_cast<const DWORD*>(returnSlot);
    const storm_clouds::Cloud* hit = nullptr; float distance = -1.f;
    auto nearest = [&](const storm_clouds::Cloud*& best, float& bestD) {
        best = nullptr; bestD = 1e30f;
        for (const storm_clouds::Cloud& c : storm_clouds::clouds) {
            const float dx = c.p[0] - centre[0], dy = c.p[1] - centre[1], dz = c.p[2] - centre[2], dd = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (dd < bestD) { bestD = dd; best = &c; }
        }
    };
    if (!storm_clouds::vbObjects) {
        // storm_cloud_vb_objects=0 (default): storms' own cloud objects stay on today's route
    } else if (storm_clouds::vbSlot >= 0) {
        DWORD o = 0;
        if (SafeCopy(&o, slot + storm_clouds::vbSlot, 4)) for (const storm_clouds::Cloud& c : storm_clouds::clouds) if (c.object == o) { hit = &c; break; }
    } else {
        const storm_clouds::Cloud* best = nullptr; float bestD = 0.f; nearest(best, bestD);
        float bestFair = 1e30f;
        for (const storm_clouds::Cloud& c : storm_clouds::fair) {
            const float dx = c.p[0] - centre[0], dy = c.p[1] - centre[1], dz = c.p[2] - centre[2];
            bestFair = (std::min)(bestFair, std::sqrt(dx * dx + dy * dy + dz * dz));
        }
        distance = bestD;
        if (best && bestD <= 25.f * best->scale + 40.f && bestD < bestFair) {
            DWORD window[256] = {};
            if (SafeCopy(window, slot, sizeof(window)))
                for (LONG k = 1; k < 256 && !hit; ++k) if (window[k] == best->object) {
                    storm_clouds::vbSlot = k; hit = best;
                    if (LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"storm-cloud-vb-slot\",\"object_slot\":%ld,\"distance\":%.1f,\"frame\":%ld,\"camera\":%ld}\n", k * 4, bestD, Frames, bw_capture::CameraFrameNow()); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock); }
                }
        }
    }
    // A live storm without cloud objects of its own (the storm miracle's): a mist draw over it (storm_cloud_vb_reach / _lift).
    storm_clouds::Cloud area = {}; const char* how = hit ? "object" : "none";
    float nearH = 1e30f;
    if (!hit) for (const storm_clouds::Storm& st : storm_clouds::storms) {
        const float dx = centre[0] - st.p[0], dz = centre[2] - st.p[2], h = std::sqrt(dx * dx + dz * dz);
        if (st.made) continue;
        nearH = (std::min)(nearH, h / st.radius);
        if (storm_clouds::vbReach > 0.f && h <= storm_clouds::vbReach * st.radius && centre[1] >= st.p[1] + storm_clouds::vbLift) {
            area.p[0] = st.p[0]; area.p[1] = st.p[1]; area.p[2] = st.p[2]; area.scale = st.radius; area.object = 0; hit = &area; how = "storm-area"; break;
        }
    }
    static LONG toldArea = 0;
    if (LogFile && nearH < 3.f && toldArea < 12) {   // every mist VB draw near a storm without clouds, taken or not (19 Dec diagnostic)
        ++toldArea;
        D3DMATRIX wl = w; DWORD o41 = 0, o19 = 0, v41 = 0, v19 = 0, c0 = 0xffffffffu;
        SafeCopy(&o41, slot + 41, 4); SafeCopy(&o19, slot + 19, 4);
        if (o41) SafeCopy(&v41, reinterpret_cast<const void*>(uintptr_t(o41)), 4);
        if (o19) SafeCopy(&v19, reinterpret_cast<const void*>(uintptr_t(o19)), 4);
        if (diffuseAt) memcpy(&c0, raw.data() + diffuseAt, 4);
        D3DMATERIAL7 mm = {}; d->GetMaterial(&mm);
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"storm-cloud-vb-area\",\"frame\":%ld,\"camera\":%ld,\"how\":\"%s\",\"centre\":[%.1f,%.1f,%.1f],\"h_over_radius\":%.2f,\"scale\":%.3f,\"count\":%lu,\"tex_key\":\"%016llX\",\"o41\":[\"%08lx\",\"%08lx\"],\"o19\":[\"%08lx\",\"%08lx\"],\"mat\":[%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f],\"diffuse0\":\"%08lx\"}\n",
            Frames, bw_capture::CameraFrameNow(), how, centre[0], centre[1], centre[2], nearH, wl._11, count, static_cast<unsigned long long>(DumpTextureKey(d)), o41, v41, o19, v19,
            mm.diffuse.r, mm.diffuse.g, mm.diffuse.b, mm.diffuse.a, mm.emissive.r, mm.emissive.g, mm.emissive.b, c0);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    // The game's states, for the log and the colour.
    DWORD lighting = 0, colourVertex = 0, dsrc = 0, asrc = 0, esrc = 0, src = 0, dst = 0, zw = 0, ze = 0, ambient = 0, factor = 0;
    DWORD cop = 0, ca1 = 0, ca2 = 0, aop = 0, aa1 = 0, aa2 = 0;
    d->GetRenderState(D3DRENDERSTATE_LIGHTING, &lighting); d->GetRenderState(D3DRENDERSTATE_COLORVERTEX, &colourVertex);
    d->GetRenderState(D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, &dsrc); d->GetRenderState(D3DRENDERSTATE_AMBIENTMATERIALSOURCE, &asrc);
    d->GetRenderState(D3DRENDERSTATE_EMISSIVEMATERIALSOURCE, &esrc);
    d->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src); d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst);
    d->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zw); d->GetRenderState(D3DRENDERSTATE_ZENABLE, &ze);
    d->GetRenderState(D3DRENDERSTATE_AMBIENT, &ambient); d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &factor);
    d->GetTextureStageState(0, D3DTSS_COLOROP, &cop); d->GetTextureStageState(0, D3DTSS_COLORARG1, &ca1); d->GetTextureStageState(0, D3DTSS_COLORARG2, &ca2);
    d->GetTextureStageState(0, D3DTSS_ALPHAOP, &aop); d->GetTextureStageState(0, D3DTSS_ALPHAARG1, &aa1); d->GetTextureStageState(0, D3DTSS_ALPHAARG2, &aa2);
    D3DMATERIAL7 m = {}; d->GetMaterial(&m);
    DWORD game0 = 0xffffffffu; if (diffuseAt) memcpy(&game0, raw.data() + diffuseAt, 4);
    const bool take = hit && mode;
    if (!hit) {
        InterlockedIncrement(&missed);
        if (!storm_clouds::vbObjects) return false;
        if (LogFile && toldMiss < 6) {
            ++toldMiss;
            const storm_clouds::Cloud* best = nullptr; float bestD = 0.f; nearest(best, bestD);
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"storm-cloud-vb-miss\",\"frame\":%ld,\"camera\":%ld,\"centre\":[%.1f,%.1f,%.1f],\"nearest_storm_cloud\":%.1f,\"scale\":%.2f,\"fair\":%zu,\"storm_clouds\":%zu,\"slot\":%ld,\"count\":%lu,\"tex_key\":\"%016llX\",\"diffuse0\":\"%08lx\"}\n",
                Frames, bw_capture::CameraFrameNow(), centre[0], centre[1], centre[2], bestD, best ? best->scale : 0.f, storm_clouds::fair.size(), storm_clouds::clouds.size(),
                storm_clouds::vbSlot * 4, count, static_cast<unsigned long long>(DumpTextureKey(d)), game0);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
        return false;
    }
    // Colour per vertex: the game's lighting (as Direct3D 7 does it; lit_additive mode 3's formula) or its vertex colour.
    lit_additive::Scope lit(nullptr, nullptr);
    const bool useLight = lighting != 0;
    if (useLight) {
        lit.material = m; lit.world = w; lit.lightCount = 0;
        lit.base[0] = m.emissive.r + float((ambient >> 16) & 0xff) / 255.f * m.ambient.r;
        lit.base[1] = m.emissive.g + float((ambient >> 8) & 0xff) / 255.f * m.ambient.g;
        lit.base[2] = m.emissive.b + float(ambient & 0xff) / 255.f * m.ambient.b;
        for (DWORD i = 0; i < 8; ++i) {
            if (int(i) == sky_time::ownLight) continue;
            BOOL enabled = FALSE; D3DLIGHT7 light = {};
            if (FAILED(d->GetLightEnable(i, &enabled)) || !enabled || FAILED(d->GetLight(i, &light))) continue;
            lit.lights[lit.lightCount++] = light;
        }
    }
    const bool vertexMaterial = useLight && diffuseAt && colourVertex && dsrc == D3DMCS_COLOR1;
    static const float zeroNormal[3] = {0.f, 1.f, 0.f};
    for (DWORD i = 0; i < count; ++i) {
        const unsigned char* q = raw.data() + size_t(i) * stride;
        DWORD c = 0xffffffffu; if (diffuseAt) memcpy(&c, q + diffuseAt, 4);
        if (useLight) {
            if (vertexMaterial) {
                lit.material.diffuse.r = float((c >> 16) & 255) / 255.f; lit.material.diffuse.g = float((c >> 8) & 255) / 255.f;
                lit.material.diffuse.b = float(c & 255) / 255.f; lit.material.diffuse.a = float(c >> 24) / 255.f;
            }
            const float* n = normalAt ? reinterpret_cast<const float*>(q + normalAt) : zeroNormal;
            c = lit.Lit(reinterpret_cast<const float*>(q), n);
        }
        out[i].c = c;
    }
    const DWORD colour0 = out[0].c;
    if (LogFile && told < 8) {
        ++told;
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"storm-cloud-vb\",\"frame\":%ld,\"camera\":%ld,\"mode\":%d,\"taken\":%d,\"route\":\"%s\",\"caller\":\"%p\",\"slot\":%ld,\"object\":\"%08lx\",\"centre\":[%.1f,%.1f,%.1f],\"cloud\":[%.1f,%.1f,%.1f,%.2f],"
            "\"fvf\":%lu,\"stride\":%lu,\"count\":%lu,\"indices\":%lu,\"tex_key\":\"%016llX\",\"src\":%lu,\"dst\":%lu,\"zwrite\":%lu,\"zenable\":%lu,\"lighting\":%lu,\"colorvertex\":%lu,\"mat_src\":[%lu,%lu,%lu],"
            "\"stage0\":[%lu,%lu,%lu,%lu,%lu,%lu],\"tfactor\":\"%08lx\",\"ambient\":\"%08lx\",\"mat_diffuse\":[%.3f,%.3f,%.3f,%.3f],\"mat_ambient\":[%.3f,%.3f,%.3f],\"mat_emissive\":[%.3f,%.3f,%.3f],\"lights\":%d,\"diffuse0\":\"%08lx\",\"colour0\":\"%08lx\"}\n",
            Frames, bw_capture::CameraFrameNow(), mode, take ? 1 : 0, take ? how : "cloud-vb-sky", caller, storm_clouds::vbSlot * 4, hit->object, centre[0], centre[1], centre[2], hit->p[0], hit->p[1], hit->p[2], hit->scale,
            fvf, stride, count, indexCount, static_cast<unsigned long long>(DumpTextureKey(d)), src, dst, zw, ze, lighting, colourVertex, dsrc, asrc, esrc,
            cop, ca1, ca2, aop, aa1, aa2, factor, ambient, m.diffuse.r, m.diffuse.g, m.diffuse.b, m.diffuse.a, m.ambient.r, m.ambient.g, m.ambient.b, m.emissive.r, m.emissive.g, m.emissive.b,
            lit.lightCount, game0, colour0);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    if (!take) return false;
    if (mode != 2 && type == D3DPT_TRIANGLELIST && indexCount % 3 == 0) {
        // storm_cloud_vb=1/3/4: into the frame's batch for this texture and stage, alpha x passes (x storm_cloud_vb_alpha_alt for
        // 3); with storm_cloud_vb_exact=1 (or mode 4) each puff's coverage is the 2001 blend's instead: the composite keeps
        // exp(-S x summed coverage) of the picture (S = storm_cloud_vb_strength, the renderer's rtx.bwBlendDisplay), the D3D blend
        // kept 1 - alpha, so a puff of alpha a needs coverage -ln(1 - a) / S; above 1 (the most a vertex alpha carries; a > 0.45 at
        // S 0.6) the puff is drawn in up to 3 equal copies (colour and coverage alike, so its colour stays its own).
        const bool exact = mode >= 4 || storm_clouds::vbExact;
        const float mul = float(blend_display::Scope::forcePasses) * (mode == 3 ? storm_clouds::vbAlphaAlt : 1.f);
        float need = 0.f;
        for (DWORD i = 0; i < count; ++i) {
            const float a = float(out[i].c >> 24) / 255.f;
            const float v = exact ? -std::log(1.f - (std::min)(a, 0.95f)) / storm_clouds::vbStrength : a * mul;
            need = (std::max)(need, v);
        }
        const int copies = exact ? (std::max)(1, (std::min)(3, int(std::ceil(need - 1e-3f)))) : 1;
        DWORD amax = 0;
        for (DWORD i = 0; i < count; ++i) {
            const float a = float(out[i].c >> 24) / 255.f;
            const float v = exact ? -std::log(1.f - (std::min)(a, 0.95f)) / storm_clouds::vbStrength / float(copies) : a * mul;
            const DWORD a8 = DWORD((std::min)(255.f, v * 255.f + .5f));
            out[i].c = (out[i].c & 0x00ffffffu) | (a8 << 24); amax = (std::max)(amax, a8);
        }
        InterlockedIncrement(&drawn);
        *result = D3D_OK;
        if (!amax) { ++skippedPuffs; return true; }   // nothing the blend would show
        auto isF = [](DWORD a) { return (a & D3DTA_SELECTMASK) == D3DTA_TFACTOR; };
        auto unF = [](DWORD a) { return (a & ~DWORD(D3DTA_SELECTMASK)) | D3DTA_DIFFUSE; };
        const DWORD stage[6] = {cop, isF(ca1) ? unF(ca1) : ca1, isF(ca2) ? unF(ca2) : ca2, aop, isF(aa1) ? unF(aa1) : aa1, isF(aa2) ? unF(aa2) : aa2};
        IDirectDrawSurface7* t0 = nullptr; d->GetTexture(0, &t0);
        Batch* k = nullptr;
        for (Batch& x : batches)
            if (x.device == d && x.state.tex[0] == t0 && !memcmp(stage, x.stage, sizeof(stage))) { k = &x; break; }
        if (t0) t0->Release();
        if (k && k->v.size() + size_t(count) * copies > 65000) { FlushOne(d, *k); k = nullptr; }
        if (!k) { for (Batch& x : batches) if (!x.device) { k = &x; break; } }
        if (!k) { FlushOne(batches[0].device, batches[0]); k = &batches[0]; }
        if (!k->device) {
            k->state.Save(d); k->device = d; k->flags = flags; memcpy(k->stage, stage, sizeof(stage));
            const D3DMATRIX& v = k->state.v;
            k->eye[0] = -(v._41 * v._11 + v._42 * v._12 + v._43 * v._13); k->eye[1] = -(v._41 * v._21 + v._42 * v._22 + v._43 * v._23);
            k->eye[2] = -(v._41 * v._31 + v._42 * v._32 + v._43 * v._33);
        }
        for (int copy = 0; copy < copies; ++copy) {
            const WORD base = WORD(k->v.size());
            k->v.insert(k->v.end(), out.begin(), out.begin() + count);
            for (DWORD j = 0; j < indexCount; ++j) k->i.push_back(WORD(base + (indices[j] < count ? indices[j] : 0)));
        }
        ++batchedPuffs; extraLayers += copies - 1;
        return true;
    }
    // The camera, for the coverage passes' nudge (the inverse of the view matrix's rotation applied to its translation).
    D3DMATRIX v = {};
    d->GetTransform(D3DTRANSFORMSTATE_VIEW, &v);
    const float eye[3] = {-(v._41 * v._11 + v._42 * v._12 + v._43 * v._13), -(v._41 * v._21 + v._42 * v._22 + v._43 * v._23), -(v._41 * v._31 + v._42 * v._32 + v._43 * v._33)};
    D3DMATRIX identity = {}; identity._11 = identity._22 = identity._33 = identity._44 = 1.f;
    DWORD srcWas = src, dstWas = dst, lightWas = lighting;
    d->SetTransform(D3DTRANSFORMSTATE_WORLD, &identity);
    d->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    d->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
    d->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE);
    // The marks travel in the texture factor: a stage argument reading it reads the vertex colour instead for these draws.
    auto isF = [](DWORD a) { return (a & D3DTA_SELECTMASK) == D3DTA_TFACTOR; };
    auto unF = [](DWORD a) { return (a & ~DWORD(D3DTA_SELECTMASK)) | D3DTA_DIFFUSE; };
    const DWORD gameStage[6] = {cop, isF(ca1) ? unF(ca1) : ca1, isF(ca2) ? unF(ca2) : ca2, aop, isF(aa1) ? unF(aa1) : aa1, isF(aa2) ? unF(aa2) : aa2};
    d->SetTextureStageState(0, D3DTSS_COLORARG1, gameStage[1]); d->SetTextureStageState(0, D3DTSS_COLORARG2, gameStage[2]);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG1, gameStage[4]); d->SetTextureStageState(0, D3DTSS_ALPHAARG2, gameStage[5]);
    static thread_local std::vector<V> pass;
    const DWORD outFvf = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1;
    const int passes = blend_display::Scope::forcePasses;
    const DWORD coverMark = blend_display::Scope::overMark ? 0xFFFEFDF1u : 0xFFFEFDF2u;
    HRESULT hr = D3D_OK;
    for (int k = 0; k < passes; ++k) {
        for (int c = 0; c < 2; ++c) {
            // Pass 0's colour copy is the game's own place; every later copy a hair nearer the camera (as the DIP route's rhw x 1.003 / 1.006).
            const int step = 2 * k + c;
            const float keep = 1.f - 0.003f * float(step);
            pass.resize(count);
            for (DWORD i = 0; i < count; ++i) {
                V q = out[i];
                for (int j = 0; j < 3; ++j) q.p[j] = eye[j] + (q.p[j] - eye[j]) * keep;
                if (c) q.c |= 0x00ffffffu;
                pass[i] = q;
            }
            if (c) { d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2); d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE); }
            else { d->SetTextureStageState(0, D3DTSS_COLOROP, gameStage[0]); d->SetTextureStageState(0, D3DTSS_COLORARG2, gameStage[2]); }
            d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, c ? coverMark : 0xFFFEFDF3u);
            const HRESULT r = reinterpret_cast<IndexedFn>(OriginalTable[26])(d, type, outFvf, pass.data(), count, indices, indexCount, flags);
            if (!k && !c) hr = r;
        }
    }
    d->SetTextureStageState(0, D3DTSS_COLOROP, cop); d->SetTextureStageState(0, D3DTSS_COLORARG1, ca1); d->SetTextureStageState(0, D3DTSS_COLORARG2, ca2);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, aop); d->SetTextureStageState(0, D3DTSS_ALPHAARG1, aa1); d->SetTextureStageState(0, D3DTSS_ALPHAARG2, aa2);
    d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, factor);
    d->SetRenderState(D3DRENDERSTATE_SRCBLEND, srcWas); d->SetRenderState(D3DRENDERSTATE_DESTBLEND, dstWas);
    d->SetRenderState(D3DRENDERSTATE_LIGHTING, lightWas);
    d->SetTransform(D3DTRANSFORMSTATE_WORLD, &w);
    InterlockedIncrement(&drawn);
    *result = hr;
    return true;
}
} // namespace storm_cloud_vb
// [dump] vb_full=1 (19 Dec 2026, ring job, diagnostic; default 0): in dumped frames, every blended vertex-buffer draw (any blend,

// ours and the 2001 compare frames alike) writes one "dump-vb-full" line: texture key, renderer at +0x28 / +0x30, FVF, the blend,

// alpha-test, depth, lighting and colour-source states, stage 0 and 1, the material, the world, view and projection matrices, the

// model-space bounds of the indexed vertices, their world-space centre and where Direct3D 7 would put it on the screen, the vertex

// colour range and some vertices. Nothing is drawn differently.

namespace vb_full {

static bool on = false;

static void Log(IDirect3DDevice7* d, IDirect3DVertexBuffer7* buffer, DWORD start, DWORD count, const WORD* indices, DWORD indexCount, const void* slot, const char* tag) {

    if (!on || !DumpNow || !LogFile || !d || !buffer) return;

    DWORD bl = 0; d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &bl); if (!bl) return;

    D3DVERTEXBUFFERDESC vd = {}; vd.dwSize = sizeof(vd);

    if (FAILED(buffer->GetVertexBufferDesc(&vd))) return;

    DWORD stride = 12; const DWORD pf = vd.dwFVF & D3DFVF_POSITION_MASK; if (pf == D3DFVF_XYZRHW) stride = 16;

    DWORD diffuseAt = 0, specAt = 0;

    if (vd.dwFVF & D3DFVF_NORMAL) stride += 12;

    if (vd.dwFVF & D3DFVF_DIFFUSE) { diffuseAt = stride; stride += 4; }

    if (vd.dwFVF & D3DFVF_SPECULAR) { specAt = stride; stride += 4; }

    const DWORD uvAt = stride; stride += 8 * ((vd.dwFVF & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT);

    static const D3DRENDERSTATETYPE rs[] = {D3DRENDERSTATE_SRCBLEND, D3DRENDERSTATE_DESTBLEND, D3DRENDERSTATE_ALPHATESTENABLE, D3DRENDERSTATE_ALPHAREF, D3DRENDERSTATE_ALPHAFUNC,

        D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_ZWRITEENABLE, D3DRENDERSTATE_ZFUNC, D3DRENDERSTATE_LIGHTING, D3DRENDERSTATE_COLORVERTEX, D3DRENDERSTATE_DIFFUSEMATERIALSOURCE,

        D3DRENDERSTATE_AMBIENTMATERIALSOURCE, D3DRENDERSTATE_EMISSIVEMATERIALSOURCE, D3DRENDERSTATE_SPECULARENABLE, D3DRENDERSTATE_CULLMODE, D3DRENDERSTATE_FOGENABLE,

        D3DRENDERSTATE_TEXTUREFACTOR, D3DRENDERSTATE_AMBIENT, D3DRENDERSTATE_NORMALIZENORMALS, D3DRENDERSTATE_ZBIAS};

    const size_t nrs = sizeof(rs) / sizeof(rs[0]);

    DWORD r[nrs] = {};

    for (size_t k = 0; k < nrs; ++k) d->GetRenderState(rs[k], &r[k]);

    static const D3DTEXTURESTAGESTATETYPE ts[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2, D3DTSS_TEXCOORDINDEX, D3DTSS_TEXTURETRANSFORMFLAGS};

    DWORD t0[8] = {}, t1[8] = {};

    for (int k = 0; k < 8; ++k) { d->GetTextureStageState(0, ts[k], &t0[k]); d->GetTextureStageState(1, ts[k], &t1[k]); }

    D3DMATERIAL7 m = {}; d->GetMaterial(&m);

    D3DMATRIX W = {}, V = {}, P = {}, T0 = {};

    d->GetTransform(D3DTRANSFORMSTATE_WORLD, &W); d->GetTransform(D3DTRANSFORMSTATE_VIEW, &V); d->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &P);

    d->GetTransform(D3DTRANSFORMSTATE_TEXTURE0, &T0);

    D3DVIEWPORT7 vp = {}; d->GetViewport(&vp);

    DWORD r28 = 0, r30 = 0; if (slot) { StackReadDword(slot, 0x28u, r28); StackReadDword(slot, 0x30u, r30); }

    void* data = nullptr; DWORD size = 0;

    if (FAILED(buffer->Lock(DDLOCK_READONLY | DDLOCK_WAIT, &data, &size)) || !data) return;

    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f}, uvlo[2] = {1e30f, 1e30f}, uvhi[2] = {-1e30f, -1e30f};

    double c[3] = {}; DWORD n = 0;

    DWORD aLo = 255, aHi = 0, rgbLo = 0xffffff, rgbHi = 0;

    for (DWORD k = 0; k < indexCount; ++k) {

        const DWORD i = start + (indices ? indices[k] : k); if (i >= vd.dwNumVertices) continue;

        const unsigned char* v = static_cast<const unsigned char*>(data) + size_t(i) * stride; const float* f = reinterpret_cast<const float*>(v);

        for (int j = 0; j < 3; ++j) { lo[j] = (std::min)(lo[j], f[j]); hi[j] = (std::max)(hi[j], f[j]); c[j] += f[j]; }

        ++n;

        if (diffuseAt) { DWORD col = 0; memcpy(&col, v + diffuseAt, 4); aLo = (std::min)(aLo, col >> 24); aHi = (std::max)(aHi, col >> 24); rgbLo = (std::min)(rgbLo, col & 0xffffffu); rgbHi = (std::max)(rgbHi, col & 0xffffffu); }

        if (uvAt < stride) { const float* uv = reinterpret_cast<const float*>(v + uvAt); for (int j = 0; j < 2; ++j) { uvlo[j] = (std::min)(uvlo[j], uv[j]); uvhi[j] = (std::max)(uvhi[j], uv[j]); } }

    }

    const float mc[3] = {n ? float(c[0] / n) : 0.f, n ? float(c[1] / n) : 0.f, n ? float(c[2] / n) : 0.f};

    const float wc[3] = {mc[0] * W._11 + mc[1] * W._21 + mc[2] * W._31 + W._41, mc[0] * W._12 + mc[1] * W._22 + mc[2] * W._32 + W._42, mc[0] * W._13 + mc[1] * W._23 + mc[2] * W._33 + W._43};

    const float vc[3] = {wc[0] * V._11 + wc[1] * V._21 + wc[2] * V._31 + V._41, wc[0] * V._12 + wc[1] * V._22 + wc[2] * V._32 + V._42, wc[0] * V._13 + wc[1] * V._23 + wc[2] * V._33 + V._43};

    const float cx = vc[0] * P._11 + vc[1] * P._21 + vc[2] * P._31 + P._41, cy = vc[0] * P._12 + vc[1] * P._22 + vc[2] * P._32 + P._42;

    const float cz = vc[0] * P._13 + vc[1] * P._23 + vc[2] * P._33 + P._43, cw = vc[0] * P._14 + vc[1] * P._24 + vc[2] * P._34 + P._44;

    const float sx = cw != 0.f ? float(vp.dwX) + (cx / cw + 1.f) * .5f * float(vp.dwWidth) : -1.f;

    const float sy = cw != 0.f ? float(vp.dwY) + (1.f - cy / cw) * .5f * float(vp.dwHeight) : -1.f;

    const float sz = cw != 0.f ? cz / cw : -1.f;

    AcquireSRWLockExclusive(&LogLock);

    fprintf(LogFile, "{\"event\":\"dump-vb-full\",\"tag\":\"%s\",\"frame\":%ld,\"camera\":%ld,\"tex_key\":\"%016llX\",\"r28\":\"%08lx\",\"r30\":\"%08lx\",\"fvf\":%lu,\"stride\":%lu,\"nverts\":%lu,\"start\":%lu,\"count\":%lu,\"indices\":%lu,\"rs\":[",

        tag, Frames, bw_capture::CameraFrameNow(), static_cast<unsigned long long>(DumpTextureKey(d)), r28, r30, vd.dwFVF, stride, vd.dwNumVertices, start, count, indexCount);

    for (size_t k = 0; k < nrs; ++k) fprintf(LogFile, "%s%lu", k ? "," : "", r[k]);

    fprintf(LogFile, "],\"t0\":[");

    for (int k = 0; k < 8; ++k) fprintf(LogFile, "%s%lu", k ? "," : "", t0[k]);

    fprintf(LogFile, "],\"t1\":[");

    for (int k = 0; k < 8; ++k) fprintf(LogFile, "%s%lu", k ? "," : "", t1[k]);

    fprintf(LogFile, "],\"mat\":{\"d\":[%.3f,%.3f,%.3f,%.3f],\"a\":[%.3f,%.3f,%.3f],\"e\":[%.3f,%.3f,%.3f],\"s\":[%.3f,%.3f,%.3f],\"p\":%.2f},",

        m.diffuse.r, m.diffuse.g, m.diffuse.b, m.diffuse.a, m.ambient.r, m.ambient.g, m.ambient.b, m.emissive.r, m.emissive.g, m.emissive.b, m.specular.r, m.specular.g, m.specular.b, m.power);

    const float* M[4] = {&W._11, &V._11, &P._11, &T0._11}; const char* names[4] = {"world", "view", "proj", "tex0"};

    for (int q = 0; q < 4; ++q) {

        fprintf(LogFile, "\"%s\":[", names[q]);

        for (int k = 0; k < 16; ++k) fprintf(LogFile, "%s%.4f", k ? "," : "", M[q][k]);

        fprintf(LogFile, "],");

    }

    fprintf(LogFile, "\"vp\":[%lu,%lu,%lu,%lu,%.4f,%.4f],\"lo\":[%.2f,%.2f,%.2f],\"hi\":[%.2f,%.2f,%.2f],\"world_c\":[%.2f,%.2f,%.2f],\"screen_c\":[%.1f,%.1f,%.5f],\"uv\":[%.3f,%.3f,%.3f,%.3f],\"vcol_a\":[%lu,%lu],\"vcol_rgb\":[\"%06lx\",\"%06lx\"],\"v\":[",

        vp.dwX, vp.dwY, vp.dwWidth, vp.dwHeight, vp.dvMinZ, vp.dvMaxZ, lo[0], lo[1], lo[2], hi[0], hi[1], hi[2], wc[0], wc[1], wc[2], sx, sy, sz, uvlo[0], uvlo[1], uvhi[0], uvhi[1], aLo, aHi, rgbLo, rgbHi);

    const DWORD step = count > 12 ? count / 12 : 1; int k = 0;

    for (DWORD i = 0; i < count; i += step) {

        const DWORD vi = start + i; if (vi >= vd.dwNumVertices) break;

        const unsigned char* v = static_cast<const unsigned char*>(data) + size_t(vi) * stride;

        const float* f = reinterpret_cast<const float*>(v); DWORD col = 0, sp = 0;

        if (diffuseAt) memcpy(&col, v + diffuseAt, 4);

        if (specAt) memcpy(&sp, v + specAt, 4);

        const float* uv = uvAt < stride ? reinterpret_cast<const float*>(v + uvAt) : nullptr;

        fprintf(LogFile, "%s[%.2f,%.2f,%.2f,\"%08lx\",\"%08lx\",%.3f,%.3f]", k++ ? "," : "", f[0], f[1], f[2], col, sp, uv ? uv[0] : 0.f, uv ? uv[1] : 0.f);

    }

    fprintf(LogFile, "]}\n");

    fflush(LogFile);

    ReleaseSRWLockExclusive(&LogLock);

    buffer->Unlock();

}

}

// [dump] hide_vb=KEY:N@A-B,... (19 Dec 2026, ring job, diagnostic; empty = off): in our frames of camera frames A..B, the N-th
// vertex-buffer draw of a frame with Remix texture key KEY (hex; N = 0: every one) is left out.
namespace hide_vb {
static unsigned long long key[16] = {}; static int nth[16] = {}; static LONG from[16] = {}, to[16] = {}; static int count = 0;
static LONG frame = -1; static int seen[16] = {};
static void Configure(const wchar_t* configuration) {
    wchar_t t[1024] = {}; GetPrivateProfileStringW(L"dump", L"hide_vb", L"", t, 1024, configuration);
    count = 0;
    for (wchar_t* q = t; *q && count < 16;) {
        wchar_t* e = nullptr; const unsigned long long k = _wcstoui64(q, &e, 16); if (e == q || *e != L':') break;
        q = e + 1; const long n = wcstol(q, &e, 10); if (e == q || *e != L'@') break;
        q = e + 1; const long a = wcstol(q, &e, 10); if (e == q || *e != L'-') break;
        const long b = wcstol(e + 1, &e, 10);
        key[count] = k; nth[count] = int(n); from[count] = a; to[count] = b; ++count;
        while (*e == L',' || *e == L' ') ++e;
        q = e;
    }
}
static bool Hide(IDirect3DDevice7* d) {
    if (!count) return false;
    const LONG camera = bw_capture::CameraFrameNow();
    if (frame != Frames) { frame = Frames; for (int& v : seen) v = 0; }
    unsigned long long k = 0; bool got = false; bool hide = false;
    for (int i = 0; i < count; ++i) {
        if (camera < from[i] || camera > to[i]) continue;
        if (!got) { k = DumpTextureKey(d); got = true; }
        if (k != key[i]) continue;
        const int n = ++seen[i];
        if (nth[i] == 0 || nth[i] == n) hide = true;
    }
    return hide;
}
}
static HRESULT STDMETHODCALLTYPE TraceIndexedVb(IDirect3DDevice7* device,D3DPRIMITIVETYPE type,IDirect3DVertexBuffer7* buffer,DWORD start,DWORD count,WORD* indices,DWORD indexCount,DWORD flags) {
    leash_log::Draw(device,_ReturnAddress(),_AddressOfReturnAddress(),"indexed-vb",0,nullptr,count,indices,indexCount);
    if(bw_compare::Original()) {   // [dump] / [diag] hide_original also in original frames (diagnostic)
        if(DumpNow) DumpDraw(device,_ReturnAddress(),_AddressOfReturnAddress(),0,nullptr,count,nullptr,indexCount,0,"original-ivb");
        if(DumpNow) vb_full::Log(device,buffer,start,count,indices,indexCount,_AddressOfReturnAddress(),"original");   // [dump] vb_full
        if(sky_time::moon::logEvery && sky_time::moon::IsVbMoon(_ReturnAddress(),_AddressOfReturnAddress())) sky_time::moon::LogVb(device,buffer,start,count,indices,indexCount,true);   // [sky] moon_log (diagnostic)
        if(storm_cloud_vb::LogNow() && storm_cloud_vb::IsMistVb(_ReturnAddress(),_AddressOfReturnAddress())) storm_cloud_vb::SurveyVb(device,buffer,start,count,indices,indexCount,true);   // [weather] storm_cloud_vb_log (diagnostic)
        if(diag_hide::OriginalOn(_ReturnAddress(),_AddressOfReturnAddress())) return S_OK;
        return reinterpret_cast<IndexedVbFn>(OriginalTable[32])(device,type,buffer,start,count,indices,indexCount,flags);
    }
    if(rain_lines::Pending()) rain_lines::Flush(device);   // [weather] rain_lines batch
    perf_sections::Section perfHook(perf_sections::Hook);
    void* caller=_ReturnAddress();
    ShadowRoleNestedScope nestedShadowRole;
    native_terrain_owned_v1::NestedScope nestedTerrainRole;
    native_terrain_primary_v1::NestedScope nestedPrimaryRole;
    DumpDraw(device,caller,_AddressOfReturnAddress(),0,nullptr,count,nullptr,indexCount,0,"indexed-vertex-buffer");
    if(DumpNow) vb_full::Log(device,buffer,start,count,indices,indexCount,_AddressOfReturnAddress(),"ours");   // [dump] vb_full
    if(hide_vb::Hide(device)) return D3D_OK;   // [dump] hide_vb (diagnostic)
    if(projected_texture::RecogniseVb(caller,_AddressOfReturnAddress())) {   // [effects] projected_vb=0
        const LONG n=InterlockedIncrement(&projected_texture::droppedVb);
        if(LogFile && (n==1 || n%2000==0)) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile,"{\"event\":\"projected-vb\",\"frame\":%ld,\"camera_frame\":%ld,\"dropped\":%ld}\n",Frames,bw_capture::CameraFrameNow(),n);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
        return D3D_OK;
    }
    { HRESULT hudRes = D3D_OK; if (hud_3d_preview::TryHoldVb(device, type, buffer, start, count, indices, indexCount, flags, caller, &hudRes)) return hudRes; }
    // [objects] temple_replace=1: Option-A temple exterior morphing on Hardware T&L (DrawIndexedPrimitiveVB) path.
    // Guard with return address 0x0080d9a0 (inside 0x0080d970, called by 0x0080d3d0 right after setting [0x00ea1ae8])
    // so non-object VB draws (mist/clouds/particles) can never read a stale [0x00ea1ae8].
    if (objects_whole::temple_exterior::enabled && !BWTourGameColour && !interior::Inside() && !foreground::active &&
        caller == reinterpret_cast<void*>(0x008847d3)) {
        const auto* slot = static_cast<const DWORD*>(_AddressOfReturnAddress());
        const size_t n = StackAvailableDwords(slot, 64);
        bool fromSubmeshVb = false;
        for (size_t k = 1; k < n; ++k) {
            if (slot[k] == 0x0080d9a0u) { fromSubmeshVb = true; break; }
        }
        if (fromSubmeshVb) {
            HRESULT templeRes = D3D_OK;
            if (objects_whole::temple_exterior::TryDrawVb(device, type, count, indexCount, flags, templeRes)) return templeRes;
        }
    }
    if(DumpNow&&LogFile&&caller==reinterpret_cast<void*>(0x008847d3)&&IsIntroEyeDraw(_AddressOfReturnAddress())) {   // 10 Dec 2026 diagnostic (eye fitting)
        D3DVERTEXBUFFERDESC vd={}; vd.dwSize=sizeof(vd); void* data=nullptr; DWORD size=0;
        if(SUCCEEDED(buffer->GetVertexBufferDesc(&vd))&&SUCCEEDED(buffer->Lock(DDLOCK_READONLY|DDLOCK_WAIT,&data,&size))&&data) {
            DWORD stride=12; const DWORD pf=vd.dwFVF&D3DFVF_POSITION_MASK; if(pf==D3DFVF_XYZRHW) stride=16;
            if(vd.dwFVF&D3DFVF_NORMAL) stride+=12; if(vd.dwFVF&D3DFVF_DIFFUSE) stride+=4; if(vd.dwFVF&D3DFVF_SPECULAR) stride+=4;
            stride+=8*((vd.dwFVF&D3DFVF_TEXCOUNT_MASK)>>D3DFVF_TEXCOUNT_SHIFT);
            double c[3]={}; float lo[3]={1e30f,1e30f,1e30f}, hi[3]={-1e30f,-1e30f,-1e30f}; DWORD n=0;
            for(DWORD k=0;k<indexCount;++k){ const DWORD i=start+indices[k]; if(i>=vd.dwNumVertices) continue; const float* v=reinterpret_cast<const float*>(static_cast<const unsigned char*>(data)+size_t(i)*stride);
                for(int j=0;j<3;++j){ c[j]+=v[j]; lo[j]=(std::min)(lo[j],v[j]); hi[j]=(std::max)(hi[j],v[j]); } ++n; }
            buffer->Unlock();
            D3DMATRIX mw={}, mv={}, mp={}; device->GetTransform(D3DTRANSFORMSTATE_WORLD,&mw); device->GetTransform(D3DTRANSFORMSTATE_VIEW,&mv); device->GetTransform(D3DTRANSFORMSTATE_PROJECTION,&mp);
            DWORD site=0, side=0; const auto slot=reinterpret_cast<const DWORD*>(_AddressOfReturnAddress());
            for(int i=1;i<96;++i){ DWORD v=0; if(!SafeCopy(&v,slot+i,4)) break; if(!site&&(v==0x00883b28||v==0x00883e71||v==0x00883f51||v==0x00883ff4)) site=v; if(!side&&(v==0x00883b3f||v==0x00883e8e)) side=v; }
            if(!side) side=site;
            const float* W=&mw._11; const float* Vw=&mv._11; const float* P=&mp._11;
            fprintf(LogFile,"{\"event\":\"intro-eye\",\"frame\":%ld,\"site\":\"%lx\",\"side\":\"%lx\",\"tex_key\":\"%016llX\",\"fvf\":%lu,\"n\":%lu,\"c\":[%.5f,%.5f,%.5f],\"lo\":[%.5f,%.5f,%.5f],\"hi\":[%.5f,%.5f,%.5f],\"world\":[",
                Frames,site,side,static_cast<unsigned long long>(DumpTextureKey(device)),vd.dwFVF,n,n?c[0]/n:0,n?c[1]/n:0,n?c[2]/n:0,lo[0],lo[1],lo[2],hi[0],hi[1],hi[2]);
            for(int k=0;k<16;++k) fprintf(LogFile,"%s%.5f",k?",":"",W[k]); fprintf(LogFile,"],\"view\":[");
            for(int k=0;k<16;++k) fprintf(LogFile,"%s%.5f",k?",":"",Vw[k]); fprintf(LogFile,"],\"proj\":[");
            for(int k=0;k<16;++k) fprintf(LogFile,"%s%.5f",k?",":"",P[k]); fprintf(LogFile,"]}\n");
        }
    }
    if(HideIntroEyes&&caller==reinterpret_cast<void*>(0x008847d3)&&IsIntroEyeDraw(_AddressOfReturnAddress())) return D3D_OK;
    if(DumpNow&&LogFile&&caller==reinterpret_cast<void*>(0x008847d3)) {   // 10 Dec 2026 diagnostic (beams): blended vertex-buffer draws in full
        DWORD bl=0, dst=0; device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE,&bl); device->GetRenderState(D3DRENDERSTATE_DESTBLEND,&dst);
        D3DVERTEXBUFFERDESC vd={}; vd.dwSize=sizeof(vd); void* data=nullptr; DWORD size=0;
        if(bl && dst==D3DBLEND_ONE && SUCCEEDED(buffer->GetVertexBufferDesc(&vd))&&SUCCEEDED(buffer->Lock(DDLOCK_READONLY|DDLOCK_WAIT,&data,&size))&&data) {
            DWORD stride=12; const DWORD pf=vd.dwFVF&D3DFVF_POSITION_MASK; if(pf==D3DFVF_XYZRHW) stride=16;
            DWORD diffuseAt=0;
            if(vd.dwFVF&D3DFVF_NORMAL) stride+=12; if(vd.dwFVF&D3DFVF_DIFFUSE) { diffuseAt=stride; stride+=4; } if(vd.dwFVF&D3DFVF_SPECULAR) stride+=4;
            stride+=8*((vd.dwFVF&D3DFVF_TEXCOUNT_MASK)>>D3DFVF_TEXCOUNT_SHIFT);
            DWORD lighting=0, vcol=0, dsrc=0, esrc=0, aop=0, aa1=0, aa2=0, cop=0, ca1=0, ca2=0, zw=0, src=0;
            device->GetRenderState(D3DRENDERSTATE_LIGHTING,&lighting); device->GetRenderState(D3DRENDERSTATE_COLORVERTEX,&vcol);
            device->GetRenderState(D3DRENDERSTATE_DIFFUSEMATERIALSOURCE,&dsrc); device->GetRenderState(D3DRENDERSTATE_EMISSIVEMATERIALSOURCE,&esrc);
            device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE,&zw); device->GetRenderState(D3DRENDERSTATE_SRCBLEND,&src);
            device->GetTextureStageState(0,D3DTSS_ALPHAOP,&aop); device->GetTextureStageState(0,D3DTSS_ALPHAARG1,&aa1); device->GetTextureStageState(0,D3DTSS_ALPHAARG2,&aa2);
            device->GetTextureStageState(0,D3DTSS_COLOROP,&cop); device->GetTextureStageState(0,D3DTSS_COLORARG1,&ca1); device->GetTextureStageState(0,D3DTSS_COLORARG2,&ca2);
            D3DMATERIAL7 mat={}; device->GetMaterial(&mat);
            fprintf(LogFile,"{\"event\":\"dump-vb-blend\",\"frame\":%ld,\"tex_key\":\"%016llX\",\"fvf\":%lu,\"stride\":%lu,\"n\":%lu,\"start\":%lu,\"indices\":%lu,\"src\":%lu,\"zwrite\":%lu,\"lighting\":%lu,\"colorvertex\":%lu,\"diffuse_src\":%lu,\"emissive_src\":%lu,\"alpha_op\":[%lu,%lu,%lu],\"colour_op\":[%lu,%lu,%lu],"
                "\"mat_diffuse\":[%.3f,%.3f,%.3f,%.3f],\"mat_ambient\":[%.3f,%.3f,%.3f,%.3f],\"mat_emissive\":[%.3f,%.3f,%.3f,%.3f],\"v\":[",
                Frames,static_cast<unsigned long long>(DumpTextureKey(device)),vd.dwFVF,stride,count,start,indexCount,src,zw,lighting,vcol,dsrc,esrc,aop,aa1,aa2,cop,ca1,ca2,
                mat.diffuse.r,mat.diffuse.g,mat.diffuse.b,mat.diffuse.a,mat.ambient.r,mat.ambient.g,mat.ambient.b,mat.ambient.a,mat.emissive.r,mat.emissive.g,mat.emissive.b,mat.emissive.a);
            const DWORD step=count>24?count/24:1; int k=0;
            for(DWORD i=0;i<count;i+=step){ const DWORD vi=start+i; if(vi>=vd.dwNumVertices) break; const unsigned char* v=static_cast<const unsigned char*>(data)+size_t(vi)*stride;
                const float* f=reinterpret_cast<const float*>(v); DWORD c=0; if(diffuseAt) memcpy(&c,v+diffuseAt,4);
                fprintf(LogFile,"%s[%.2f,%.2f,%.2f,\"%08lx\"]",k++?",":"",f[0],f[1],f[2],c); }
            fprintf(LogFile,"]}\n");
            buffer->Unlock();
        }
    }
    // Creature eyelids normally take the vertex-buffer route. The rigid route in
    // ObjectsWhole.inc also occurs. Both use the animated body's current coat.
    objects_whole::object_tint::Scope coatLid;
    struct LidTransform {
        IDirect3DDevice7* dev=nullptr;
        D3DMATRIX saved={};
        ~LidTransform() { if(dev) dev->SetTransform(D3DTRANSFORMSTATE_WORLD,&saved); }
    } lidTransform;
    if (objects_whole::skinned_replace::creatureIris && !BWTourGameColour &&
        caller==reinterpret_cast<void*>(0x008847d3) && type==D3DPT_TRIANGLELIST && count==38 && indexCount==144) {
        DWORD site=0;
        D3DMATRIX lidWorld={};
        if (SafeCopy(&site,static_cast<const unsigned char*>(_AddressOfReturnAddress())+0x80,4) &&
            site==0x0080dc9d && SUCCEEDED(device->GetTransform(D3DTRANSFORMSTATE_WORLD,&lidWorld))) {
            DWORD lid=0;
            lidTransform.saved=lidWorld;
            unsigned style=objects_whole::skinned_replace::IrisNear(lidWorld._41,lidWorld._42,lidWorld._43,&lid,&lidWorld);
            if (memcmp(&lidTransform.saved,&lidWorld,sizeof(lidWorld)) &&
                SUCCEEDED(device->SetTransform(D3DTRANSFORMSTATE_WORLD,&lidWorld))) lidTransform.dev=device;
            bool applied=lid && coatLid.Set(device,lid,true);
            if (objects_whole::EyesLogNow())
                objects_whole::skinned_replace::Log("{\"event\":\"iris-lid-vb\",\"frame\":%ld,\"style\":%u,\"colour\":\"%08lx\",\"applied\":%d,\"at\":[%.2f,%.2f,%.2f]}\n",
                    Frames,style,lid,applied?1:0,lidWorld._41,lidWorld._42,lidWorld._43);
        }
    }
    D3DMATRIX eyeWorldWas={}; bool eyeMoved=false;
    if(!intro_eyes::fits.empty()&&intro_eyes::headFit>=0&&intro_eyes::headFrame==Frames&&caller==reinterpret_cast<void*>(0x008847d3)&&IsIntroEyeDraw(_AddressOfReturnAddress())) {
        bool left=false; const auto slot=reinterpret_cast<const DWORD*>(_AddressOfReturnAddress());
        for(int i=1;i<96;++i){ DWORD v=0; if(!SafeCopy(&v,slot+i,4)) break; if(v==0x00883b28||v==0x00883b3f){ left=true; break; } if(v==0x00883e71||v==0x00883e8e) break; }
        const float* o=&intro_eyes::fits[size_t(intro_eyes::headFit)].off[left?0:3]; const float* H=intro_eyes::head;
        if(SUCCEEDED(device->GetTransform(D3DTRANSFORMSTATE_WORLD,&eyeWorldWas))) {
            D3DMATRIX w=eyeWorldWas;
            w._41+=o[0]*H[0]+o[1]*H[3]+o[2]*H[6]; w._42+=o[0]*H[1]+o[1]*H[4]+o[2]*H[7]+intro_eyes::headLift;w._43+=o[0]*H[2]+o[1]*H[5]+o[2]*H[8];
            eyeMoved=SUCCEEDED(device->SetTransform(D3DTRANSFORMSTATE_WORLD,&w));
        }
    }
    { HRESULT stormRes = D3D_OK; if (storm_cloud_vb::Draw(device, caller, _AddressOfReturnAddress(), type, buffer, start, count, indices, indexCount, flags, &stormRes)) return stormRes; }   // [weather] storm_cloud_vb
    // [sky] ground_mist_vb (SkyTime.inc): the low mist's vertex-buffer draws: 1 take [sky] ground_mist (1 left out,
    // 3 soft mist), 2 left out, 3 replace with a wisp from actual world bounds.
    if(caller==reinterpret_cast<void*>(0x008847d3) && sky_time::GroundMistVbNow() && !interior::Inside()) {
        DWORD ret=0;
        if(StackReadDword(_AddressOfReturnAddress(),0xa0u,ret) && ret==0x007fa769u) {
            if (sky_time::GroundMistVbNow() == 3) {
                if (sky_time::GroundMistMode() == 3 && indexCount == 120)
                    soft_mist::Wisp(device, buffer, start, count);
                InterlockedIncrement(&soft_mist::dropped);
                return D3D_OK;
            }
            const int mode=sky_time::GroundMistVbNow()==2 ? 1 : sky_time::GroundMistMode();
            if(mode==1) return D3D_OK;
            if(mode==3) {
                float centre[3];
                if(soft_mist::VbCentre(device,buffer,start,indices,indexCount,centre)) soft_mist::SeenAt(centre);
                InterlockedIncrement(&soft_mist::dropped);
                return D3D_OK;
            }
        }
    }
    // [sky] cloud_vb_sky (SkyTime.inc): the mist class's cloud strips drawn through the vertex buffer.
    D3DVIEWPORT7 cloudVpWas={}; bool cloudVp=false, cloudFactor=false, cloudStage=false, cloudAlpha=false; DWORD factorWas=0, opWas=0, arg1Was=0, arg2Was=0, aopWas=0, aarg1Was=0;
    if((sky_time::cloudVbSky || sky_time::cloudVbCount) && caller==reinterpret_cast<void*>(0x008847d3)) {
        const int mode=sky_time::CloudVbSkyNow();
        DWORD ret=0;
        if(mode>0 && StackReadDword(_AddressOfReturnAddress(),0xa0u,ret) && ret==0x007fa57cu) {
            InterlockedIncrement(&sky_time::cloudVbDraws);
            {
                DWORD* s=sky_time::cloudVbStates;
                device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE,&s[0]); device->GetRenderState(D3DRENDERSTATE_SRCBLEND,&s[1]); device->GetRenderState(D3DRENDERSTATE_DESTBLEND,&s[2]);
                device->GetTextureStageState(0,D3DTSS_COLOROP,&s[3]); device->GetTextureStageState(0,D3DTSS_COLORARG1,&s[4]); device->GetTextureStageState(0,D3DTSS_COLORARG2,&s[5]);
                device->GetTextureStageState(0,D3DTSS_ALPHAOP,&s[6]); device->GetTextureStageState(0,D3DTSS_ALPHAARG1,&s[7]);
            }
            if(mode!=2 && SUCCEEDED(device->GetViewport(&cloudVpWas))) {
                D3DVIEWPORT7 skyVp=cloudVpWas; skyVp.dvMinZ=0.9999f; skyVp.dvMaxZ=1;
                cloudVp=SUCCEEDED(device->SetViewport(&skyVp));
            }
            if((mode>=4 || mode==3) && SUCCEEDED(device->GetTextureStageState(0,D3DTSS_COLOROP,&opWas)) &&
               SUCCEEDED(device->GetTextureStageState(0,D3DTSS_COLORARG1,&arg1Was)) && SUCCEEDED(device->GetTextureStageState(0,D3DTSS_COLORARG2,&arg2Was))) {
                cloudStage=true;
                device->SetTextureStageState(0,D3DTSS_COLOROP,mode==6 ? D3DTOP_MODULATE2X : (mode==4 || mode==5) ? D3DTOP_SELECTARG1 : D3DTOP_MODULATE);
                device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
                device->SetTextureStageState(0,D3DTSS_COLORARG2,mode==6 ? D3DTA_DIFFUSE : D3DTA_TFACTOR);
            }
            if(mode==5 && SUCCEEDED(device->GetTextureStageState(0,D3DTSS_ALPHAOP,&aopWas)) && SUCCEEDED(device->GetTextureStageState(0,D3DTSS_ALPHAARG1,&aarg1Was))) {
                cloudAlpha=true;
                device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1); device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);
            }
            if((mode==2 || mode==3 || mode==7) && SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,&factorWas)))
                cloudFactor=SUCCEEDED(device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,mode==2 ? 0xFFFEFDF7u : mode==7 ? sky_time::CloudVbTint() : sky_time::CloudTint(true)));
        }
    }
    const bool isMiracleShell = !(cloudFactor || cloudStage) && miracle_shell_fix::Matches(device, buffer);
    lit_additive::Scope litAdditive((cloudFactor||cloudStage||isMiracleShell)?nullptr:device,buffer,caller);   // [effects] lit_additive
    if(lit_survey::on && buffer) {   // [effects] lit_survey
        D3DVERTEXBUFFERDESC vd = {}; vd.dwSize = sizeof(vd);
        if(SUCCEEDED(buffer->GetVertexBufferDesc(&vd))) lit_survey::Note(device,vd.dwFVF,count,caller,_AddressOfReturnAddress(),5,
            (cloudFactor||cloudStage) ? 3 : isMiracleShell ? 4 : litAdditive.vb ? 1 : litAdditive.d ? 2 : 5);
    }
    sky_time::hires::VbDome hiresDome(device,caller,_AddressOfReturnAddress());   // [sky] hires_dir: the dome's high-resolution texture (SkyHires.inc)
    if(sky_time::moon::logEvery && sky_time::moon::IsVbMoon(caller,_AddressOfReturnAddress())) sky_time::moon::LogVb(device,buffer,start,count,indices,indexCount,false);   // [sky] moon_log (diagnostic)
    sky_time::moon::Geometry moonGeometry(device,sky_time::moon::file[0] && sky_time::moon::IsVbMoon(caller,_AddressOfReturnAddress()),buffer,start,count);   // [sky] moon_copy (SkyMoon.inc)
    if(moonGeometry.vb) { buffer=moonGeometry.vb; start=0; }
    sky_time::moon::Scope moonMesh(device,sky_time::moon::file[0] && sky_time::moon::IsVbMoon(caller,_AddressOfReturnAddress()),true,count,indexCount);   // [sky] moon_file: the moon mesh (SkyMoon.inc)
    auto role=BeginRoleDraw(device,"indexed-vertex-buffer",type,0,count,indexCount,flags,caller,buffer,indices,start,false);
    InterlockedIncrement(&VertexBufferCalls); const auto format=SampleVb(device,type,buffer,count,indexCount,caller);
    role.originalFvf=format.fvf; role.fvfKnown=SUCCEEDED(format.result); role.vbDescResult=format.result;
    const HRESULT drawn=DispatchRoleDraw(role,device,format.fvf,buffer,"passthrough",[&]() {
        HRESULT lit=D3D_OK;
        if(isMiracleShell && miracle_shell_fix::Draw(device,type,buffer,start,count,indices,indexCount,flags,&lit)) return lit;   // [objects] miracle_shell_fix
        if(litAdditive.Draw(type,start,count,indices,indexCount,flags,&lit)) return lit;   // [effects] lit_additive=2
        return reinterpret_cast<IndexedVbFn>(OriginalTable[32])(device,type,buffer,start,count,indices,indexCount,flags);
    });
    if(cloudAlpha) { device->SetTextureStageState(0,D3DTSS_ALPHAOP,aopWas); device->SetTextureStageState(0,D3DTSS_ALPHAARG1,aarg1Was); }
    if(cloudStage) { device->SetTextureStageState(0,D3DTSS_COLOROP,opWas); device->SetTextureStageState(0,D3DTSS_COLORARG1,arg1Was); device->SetTextureStageState(0,D3DTSS_COLORARG2,arg2Was); }
    if(cloudFactor) device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR,factorWas);
    if(cloudVp) device->SetViewport(&cloudVpWas);
    if(eyeMoved) device->SetTransform(D3DTRANSFORMSTATE_WORLD,&eyeWorldWas);
    return drawn;
}

bool bw_generation_device7_v1::prepareRenderBridgeConfiguration() {
    if(BridgePhase!=BridgeComposePhase::Initial) return false;
    BridgePhase=BridgeComposePhase::Configuring;
    wchar_t image[MAX_PATH]={};
    if(!MatchesImage(image)) return 0;
    wchar_t* filename=wcsrchr(image,L'\\');
    if(!filename) return 0;
    wchar_t configuration[MAX_PATH]={}; wcscpy_s(configuration,image);
    wchar_t* configName=wcsrchr(configuration,L'\\');
    wcscpy_s(configName+1,MAX_PATH-(configName+1-configuration),L"render-bridge.ini");
#ifdef BW_WORLD_ADAPTER
    EnableOrthographicUi=GetPrivateProfileIntW(L"diagnostics",L"orthographic_ui",0,configuration)!=0;
    EnableCpuProjection=GetPrivateProfileIntW(L"diagnostics",L"cpu_projection",0,configuration)!=0;
    UseCpuCamera=GetPrivateProfileIntW(L"diagnostics",L"cpu_camera",1,configuration)!=0;
    MarkSkyViewport=GetPrivateProfileIntW(L"diagnostics",L"sky_viewport",1,configuration)!=0;
#endif
    EnableDrawSamples=GetPrivateProfileIntW(L"diagnostics",L"draw_samples",0,configuration)!=0;
    TerrainExtentFrame=LONG(GetPrivateProfileIntW(L"diagnostics",L"terrain_extent_frame",0,configuration));
    FrameDumpAt=LONG(GetPrivateProfileIntW(L"dump",L"frame",0,configuration));
    DumpDetail=GetPrivateProfileIntW(L"dump",L"detail",0,configuration)!=0;
    vb_full::on=GetPrivateProfileIntW(L"dump",L"vb_full",0,configuration)!=0;   // [dump] vb_full (diagnostic)
    hide_vb::Configure(configuration);   // [dump] hide_vb (diagnostic)
    diag_hide::Configure(configuration);
    leash_log::Configure(configuration);
    {
        wchar_t text[128]={};
        GetPrivateProfileStringW(L"dump",L"camera_frames",L"",text,128,configuration);   // up to 16 frames
        DumpCameraCount=0;
        for(wchar_t* p=text;*p && DumpCameraCount<16;) { wchar_t* end=nullptr; const long v=wcstol(p,&end,10); if(end==p) { ++p; continue; } if(v>0) DumpCameraFrames[DumpCameraCount++]=v; p=end; }
    }
    LowerLogMax=LONG(GetPrivateProfileIntW(L"diagnostics",L"lower_log",0,configuration));
    reflection_pass::keep=GetPrivateProfileIntW(L"reflection",L"keep",0,configuration)!=0;
    {
        wchar_t text[32]={};
        GetPrivateProfileStringW(L"effects",L"ring_lift",L"0",text,32,configuration);
        influence_ring::lift=static_cast<float>(_wtof(text));
        if(!std::isfinite(influence_ring::lift) || influence_ring::lift<0.f || influence_ring::lift>20.f) influence_ring::lift=0.f;
        influence_ring::additive=GetPrivateProfileIntW(L"effects",L"ring_additive",0,configuration)!=0;
        influence_ring::untextured=GetPrivateProfileIntW(L"effects",L"ring_untextured",0,configuration)!=0;
        GetPrivateProfileStringW(L"effects",L"ring_alpha",L"1",text,32,configuration);
        influence_ring::alphaScale=static_cast<float>(_wtof(text));
        if(!std::isfinite(influence_ring::alphaScale) || influence_ring::alphaScale<0.f || influence_ring::alphaScale>4.f) influence_ring::alphaScale=1.f;
        GetPrivateProfileStringW(L"effects",L"ring_colour",L"",text,32,configuration);
        influence_ring::colourSet=text[0]!=0;
        if(influence_ring::colourSet) influence_ring::colour=DWORD(wcstoul(text,nullptr,16))&0xffffffu;
        influence_ring::softTexture=GetPrivateProfileIntW(L"effects",L"ring_soft_texture",0,configuration)!=0;
        influence_ring::mark=GetPrivateProfileIntW(L"effects",L"ring_mark",0,configuration)!=0;
        influence_ring::logVertices=LONG(GetPrivateProfileIntW(L"effects",L"ring_log",0,configuration));
        GetPrivateProfileStringW(L"effects",L"additive_sea_sink",L"0",text,32,configuration);
        additive_sea_sink::depth=static_cast<float>(_wtof(text));
        if(!std::isfinite(additive_sea_sink::depth) || additive_sea_sink::depth<0.f || additive_sea_sink::depth>50.f) additive_sea_sink::depth=0.f;
        GetPrivateProfileStringW(L"effects",L"ring_sea_alpha",L"1",text,32,configuration);
        influence_ring::seaAlpha=static_cast<float>(_wtof(text));
        if(!std::isfinite(influence_ring::seaAlpha) || influence_ring::seaAlpha<0.f || influence_ring::seaAlpha>1.f) influence_ring::seaAlpha=1.f;
        GetPrivateProfileStringW(L"effects",L"ring_height",L"1",text,32,configuration);
        influence_ring::height=static_cast<float>(_wtof(text));
        if(!std::isfinite(influence_ring::height) || influence_ring::height<0.f || influence_ring::height>1.f) influence_ring::height=1.f;
        {   // [effects] ring_light (see namespace ring_light)
            ring_light::enabled=GetPrivateProfileIntW(L"effects",L"ring_light",0,configuration)!=0;
            auto readRange=[&](const wchar_t* key, const wchar_t* fallback, float lo, float hi, float& out) {
                GetPrivateProfileStringW(L"effects",key,fallback,text,32,configuration);
                const float v=static_cast<float>(_wtof(text)); if(std::isfinite(v) && v>=lo && v<=hi) out=v;
            };
            readRange(L"ring_light_snap",L"14",.25f,50.f,ring_light::snap);
            readRange(L"ring_light_link",L"60",4.f,400.f,ring_light::link);
            readRange(L"ring_light_height",L"4",0.f,50.f,ring_light::height);
            readRange(L"ring_light_radius",L"0.5",.05f,10.f,ring_light::radius);
            readRange(L"ring_light_day",L"1",0.f,100.f,ring_light::dayGain);
            readRange(L"ring_light_night",L"1",0.f,100.f,ring_light::nightGain);
            ring_light::maxLights=(std::max)(0,(std::min)(96,int(GetPrivateProfileIntW(L"effects",L"ring_light_max",96,configuration))));
            ring_light::keepFrames=(std::max)(0,int(GetPrivateProfileIntW(L"effects",L"ring_light_keep",120,configuration)));
            static wchar_t alt[1024]={};
            GetPrivateProfileStringW(L"effects",L"ring_light_alt",L"",alt,1024,configuration);
            ring_light::altCount=0;
            for(wchar_t* p=alt;*p && ring_light::altCount<32;) {   // G@A-B,...
                wchar_t* end=nullptr; const float g=static_cast<float>(wcstod(p,&end));
                if(end==p || *end!=L'@') break;
                const long a=wcstol(end+1,&end,10); if(*end!=L'-') break;
                const long b=wcstol(end+1,&end,10);
                ring_light::altGain[ring_light::altCount]=g; ring_light::altFrom[ring_light::altCount]=a; ring_light::altTo[ring_light::altCount]=b; ++ring_light::altCount;
                p=end; while(*p==L',' || *p==L' ') ++p;
            }
            // [effects] ring_glow (see namespace ring_glow)
            ring_glow::enabled=GetPrivateProfileIntW(L"effects",L"ring_glow",0,configuration)!=0;
            readRange(L"ring_glow_width",L"3",.25f,30.f,ring_glow::width);
            readRange(L"ring_glow_lift",L"0.3",0.f,5.f,ring_glow::lift);
            readRange(L"ring_glow_day",L"0.1",0.f,4.f,ring_glow::dayGain);
            readRange(L"ring_glow_night",L"0.3",0.f,4.f,ring_glow::nightGain);
            readRange(L"ring_glow_step",L"1.5",.25f,20.f,ring_glow::step);
            readRange(L"ring_glow_alpha_ref",L"0",0.f,1.f,ring_glow::alphaRef);
            {   // ring_glow_dump=F,F,... (camera frames, diagnostic)
                GetPrivateProfileStringW(L"effects",L"ring_glow_dump",L"",text,32,configuration);
                ring_glow::dumpCount=0;
                for(wchar_t* p=text;*p && ring_glow::dumpCount<8;) {
                    wchar_t* end=nullptr; const long f=wcstol(p,&end,10); if(end==p) break;
                    ring_glow::dumpAt[ring_glow::dumpCount++]=f; p=end; while(*p==L',' || *p==L' ') ++p;
                }
            }
            static wchar_t glowAlt[4096]={};
            GetPrivateProfileStringW(L"effects",L"ring_glow_alt",L"",glowAlt,4096,configuration);
            ring_glow::altCount=0;
            for(wchar_t* p=glowAlt;*p && ring_glow::altCount<64;) {   // G@A-B,...
                wchar_t* end=nullptr; const float g=static_cast<float>(wcstod(p,&end));
                if(end==p || *end!=L'@') break;
                const long a=wcstol(end+1,&end,10); if(*end!=L'-') break;
                const long b=wcstol(end+1,&end,10);
                ring_glow::altGain[ring_glow::altCount]=g; ring_glow::altFrom[ring_glow::altCount]=a; ring_glow::altTo[ring_glow::altCount]=b; ++ring_glow::altCount;
                p=end; while(*p==L',' || *p==L' ') ++p;
            }
        }
        streak_additive::enabled=GetPrivateProfileIntW(L"effects",L"streak_additive",0,configuration)!=0;
        streak_additive::log=GetPrivateProfileIntW(L"effects",L"streak_log",0,configuration)!=0;
        additive_specular::mode=int(GetPrivateProfileIntW(L"effects",L"additive_specular",0,configuration)); additive_specular::enabled=additive_specular::mode!=0;
        auto readUnit=[&](const wchar_t* key, const wchar_t* fallback, float& out) {
            GetPrivateProfileStringW(L"effects",key,fallback,text,32,configuration);
            const float v=static_cast<float>(_wtof(text)); if(std::isfinite(v) && v>=0.f && v<=1.f) out=v;
        };
        {   // [effects] burst_specular / burst_pool (BurstLight.inc)
            burst_specular::enabled=GetPrivateProfileIntW(L"effects",L"burst_specular",0,configuration)!=0;
            burst_pool::enabled=GetPrivateProfileIntW(L"effects",L"burst_pool",0,configuration)!=0;
            burst_light::lightningTint=GetPrivateProfileIntW(L"effects",L"burst_lightning_tint",0,configuration)!=0;
            burst_light::log=GetPrivateProfileIntW(L"effects",L"burst_log",0,configuration)!=0;
            auto readFloat=[&](const wchar_t* key, float lo, float hi, float& out) {
                GetPrivateProfileStringW(L"effects",key,L"",text,32,configuration);
                if(!text[0]) return;
                const float v=static_cast<float>(_wtof(text)); if(std::isfinite(v) && v>=lo && v<=hi) out=v;
            };
            readFloat(L"burst_threshold",0.f,255.f,burst_specular::threshold);
            readFloat(L"burst_rise",0.f,1.f,burst_specular::rise);
            burst_pool::rise=burst_specular::rise;
            readFloat(L"burst_nearer",0.f,0.1f,burst_specular::nearer);
            readFloat(L"burst_pool_threshold",0.f,255.f,burst_pool::threshold);
            readFloat(L"burst_pool_merge",1.f,1000.f,burst_pool::merge);
            readFloat(L"burst_pool_gain",0.f,16.f,burst_pool::gain);
            readFloat(L"burst_pool_reach",0.f,100.f,burst_pool::reach);
            readFloat(L"burst_near",0.f,1000.f,burst_light::nearDistance);
            wchar_t t[512]={};
            GetPrivateProfileStringW(L"effects",L"burst_alt",L"",t,512,configuration);
            burst_light::altCount=0;
            for(wchar_t* q=t;*q && burst_light::altCount<16;) {
                wchar_t* e=nullptr; const long a=wcstol(q,&e,10);
                if(e==q || *e!=L'-') break;
                const long b=wcstol(e+1,&e,10);
                burst_light::altFrom[burst_light::altCount]=a; burst_light::altTo[burst_light::altCount]=b; ++burst_light::altCount;
                q=e; while(*q==L',' || *q==L' ') ++q;
            }
        }
        readUnit(L"streak_mean",L"0.06",streak_additive::meanMax);
        readUnit(L"streak_max",L"0.8",streak_additive::maxMax);
        readUnit(L"streak_pale",L"0.5",streak_additive::paleMin);
        burst_pool::maxHits=int(GetPrivateProfileIntW(L"effects",L"burst_pool_max_hits",0,configuration));
        {
            wchar_t t[512]={};
            GetPrivateProfileStringW(L"effects",L"streak_alt",L"",t,512,configuration);
            streak_additive::altCount=0;
            for(wchar_t* q=t;*q && streak_additive::altCount<16;) {
                wchar_t* e=nullptr; const long a=wcstol(q,&e,10);
                if(e==q || *e!=L'-') break;
                const long b=wcstol(e+1,&e,10);
                streak_additive::altFrom[streak_additive::altCount]=a; streak_additive::altTo[streak_additive::altCount]=b; ++streak_additive::altCount;
                q=e; while(*q==L',' || *q==L' ') ++q;
            }
        }
        {   // [effects] glow_over_parents, glow_over_darken, glow_over_gain, glow_over_strength, glow_over_alt
            wchar_t t[512]={};
            GetPrivateProfileStringW(L"effects",L"glow_over_parents",L"",t,512,configuration);
            glow_over::parentCount=0;
            for(wchar_t* q=t;*q && glow_over::parentCount<8;) {
                while(*q==L',' || *q==L' ') ++q;
                if(!*q) break;
                wchar_t* e=nullptr; const unsigned long v=wcstoul(q,&e,16);
                if(e==q) break;
                float pv[3]={-1.f,-1.f,-1.f};
                for(int k=0;k<3 && *e==L':';++k) { wchar_t* f=nullptr; const float x=static_cast<float>(wcstod(e+1,&f)); if(f==e+1) break; if(std::isfinite(x) && x>=0.f && x<=15.f) pv[k]=x; e=f; }
                if(v) {
                    const int k=glow_over::parentCount++;
                    glow_over::parents[k]=DWORD(v);
                    glow_over::pDarken[k]=pv[0]<=4.f ? pv[0] : -1.f; glow_over::pGain[k]=pv[1]<=4.f ? pv[1] : -1.f;
                    glow_over::pStrength[k]=pv[2]>=0.05f ? pv[2] : -1.f;
                }
                q=e;
            }
            glow_over::hitLog=GetPrivateProfileIntW(L"effects",L"glow_over_log",0,configuration)!=0;
            GetPrivateProfileStringW(L"effects",L"glow_over_mean",L"",t,512,configuration);
            glow_over::meanCount=0;
            for(wchar_t* q=t;*q && glow_over::meanCount<8;) {
                while(*q==L',' || *q==L' ') ++q;
                if(!*q) break;
                wchar_t* e=nullptr; const unsigned long v=wcstoul(q,&e,16);
                if(e==q) break;
                if(v) glow_over::meanParents[glow_over::meanCount++]=DWORD(v);
                q=e;
            }
            GetPrivateProfileStringW(L"effects",L"glow_over_mix",L"",t,512,configuration);   // A:M,...
            glow_over::mixCount=0;
            for(wchar_t* q=t;*q && glow_over::mixCount<8;) {
                while(*q==L',' || *q==L' ') ++q;
                if(!*q) break;
                wchar_t* e=nullptr; const unsigned long v=wcstoul(q,&e,16);
                if(e==q || *e!=L':') break;
                const float m=static_cast<float>(wcstod(e+1,&e));
                if(v && std::isfinite(m)) { glow_over::mixParents[glow_over::mixCount]=DWORD(v); glow_over::mixValue[glow_over::mixCount++]=(std::min)(1.f,(std::max)(0.f,m)); }
                q=e;
            }
            auto readGlow=[&](const wchar_t* key, const wchar_t* fallback, float& out, float lo, float hi) {
                GetPrivateProfileStringW(L"effects",key,fallback,text,32,configuration);
                const float v=static_cast<float>(_wtof(text)); if(std::isfinite(v) && v>=lo && v<=hi) out=v;
            };
            readGlow(L"glow_over_darken",L"1.2",glow_over::darken,0.f,4.f);
            readGlow(L"glow_over_gain",L"1.2",glow_over::gain,0.f,4.f);
            readGlow(L"glow_over_strength",L"0.6",glow_over::strength,0.05f,15.f);
            static wchar_t ta[8192]; ta[0]=0;
            GetPrivateProfileStringW(L"effects",L"glow_over_alt",L"",ta,8192,configuration);
            glow_over::altCount=0;
            for(wchar_t* q=ta;*q && glow_over::altCount<160;) {
                wchar_t* e=nullptr; const long a=wcstol(q,&e,10);
                if(e==q || *e!=L'-') break;
                const long b=wcstol(e+1,&e,10);
                float dk=-1.f, gn=1.f, mx=-1.f;
                if(*e==L':') { dk=static_cast<float>(wcstod(e+1,&e)); if(*e==L'/') gn=static_cast<float>(wcstod(e+1,&e)); if(*e==L'/') mx=static_cast<float>(wcstod(e+1,&e)); }
                glow_over::altMix[glow_over::altCount]=mx;
                glow_over::altFrom[glow_over::altCount]=a; glow_over::altTo[glow_over::altCount]=b;
                glow_over::altDarken[glow_over::altCount]=dk; glow_over::altGain[glow_over::altCount]=gn; ++glow_over::altCount;
                q=e; while(*q==L',' || *q==L' ') ++q;
            }
        }
        {   // [effects] shell_over_keys, shell_over_strength, shell_over_alternate, shell_over_log
            wchar_t t[512]={};
            GetPrivateProfileStringW(L"effects",L"shell_over_keys",L"",t,512,configuration);
            shell_over::keyCount=0;
            for(wchar_t* q=t;*q && shell_over::keyCount<8;) {
                while(*q==L',' || *q==L' ') ++q;
                if(!*q) break;
                wchar_t* e=nullptr; const unsigned long long v=_wcstoui64(q,&e,16);
                if(e==q) break;
                if(v) shell_over::keys[shell_over::keyCount++]=v;
                q=e;
            }
            GetPrivateProfileStringW(L"effects",L"shell_over_strength",L"3",text,32,configuration);
            { const float v=static_cast<float>(_wtof(text)); if(std::isfinite(v) && v>=0.f && v<=4.8f) shell_over::total=v; }
            shell_over::alternate=GetPrivateProfileIntW(L"effects",L"shell_over_alternate",0,configuration);
            shell_over::log=GetPrivateProfileIntW(L"effects",L"shell_over_log",0,configuration)!=0;
        }
        {   // [effects] blend_display (blend_mean, blend_pale, blend_log, blend_alt)
            occupancy::enabled=GetPrivateProfileIntW(L"effects",L"occupancy",0,configuration)!=0;
            blend_display::enabled=GetPrivateProfileIntW(L"effects",L"blend_display",0,configuration)!=0;
            blend_display::log=GetPrivateProfileIntW(L"effects",L"blend_log",0,configuration)!=0;
            readUnit(L"blend_mean",L"0.2",blend_display::meanMax);
            readUnit(L"blend_pale",L"0.7",blend_display::paleMin);
            GetPrivateProfileStringW(L"effects",L"blend_min_sky",L"0",text,32,configuration);
            { const float v=static_cast<float>(_wtof(text)); if(std::isfinite(v) && v>=0.f && v<=2.f) blend_display::minSky=v; }
            wchar_t t[512]={};
            GetPrivateProfileStringW(L"effects",L"blend_alt",L"",t,512,configuration);
            blend_display::altCount=0;
            for(wchar_t* q=t;*q && blend_display::altCount<16;) {
                wchar_t* e=nullptr; const long a=wcstol(q,&e,10);
                if(e==q || *e!=L'-') break;
                const long b=wcstol(e+1,&e,10);
                blend_display::altFrom[blend_display::altCount]=a; blend_display::altTo[blend_display::altCount]=b; ++blend_display::altCount;
                q=e; while(*q==L',' || *q==L' ') ++q;
            }
        }
    }
    sea_surface::enabled=GetPrivateProfileIntW(L"sea",L"surface",1,configuration)!=0;
    {
        wchar_t text[32]={};
        GetPrivateProfileStringW(L"sea",L"level",L"",text,32,configuration);
        if(text[0]) { const float v=float(_wtof(text)); if(std::isfinite(v) && std::abs(v)<50.f) sea_surface::level=v; }
    }
    ShadowOwnerConfigure(configuration);
    ShadowRoleConfigure(configuration);
    native_terrain_owned_v1::Configure(configuration);
    native_terrain_primary_v1::Configure(configuration);
    EnableLightDiagnostics=GetPrivateProfileIntW(L"diagnostics",L"light_log",0,configuration)!=0;
    EnableSelectiveSunlight=GetPrivateProfileIntW(L"diagnostics",L"selective_sunlight",0,configuration)!=0;
    SunlightMaxEvents=ClampRoleLimit(GetPrivateProfileIntW(L"diagnostics",L"sunlight_log_max_events",1024,configuration),4096);
    const UINT requestedLightLimit=GetPrivateProfileIntW(L"diagnostics",L"light_log_max_events",2048,configuration);
    LightDiagnosticsMaxEvents=LONG(requestedLightLimit<1?1:(requestedLightLimit>65536?65536:requestedLightLimit));
    EnableLightBursts=GetPrivateProfileIntW(L"diagnostics",L"light_burst",0,configuration)!=0;
    LightBurstIntervalFrames=ClampLightBurstInterval(
        GetPrivateProfileIntW(L"diagnostics",L"light_burst_interval_frames",600,configuration));
    LightBurstCallsPerFrame=ClampLightBurstCalls(
        GetPrivateProfileIntW(L"diagnostics",L"light_burst_calls_per_frame",64,configuration));
    EnableLightRoles=GetPrivateProfileIntW(L"diagnostics",L"light_roles",0,configuration)!=0;
    LightRoleMaxEvents=ClampRoleLimit(GetPrivateProfileIntW(L"diagnostics",L"light_role_max_events",8192,configuration),65536);
    LightRoleDrawsPerFrame=ClampRoleLimit(GetPrivateProfileIntW(L"diagnostics",L"light_role_draws_per_frame",512,configuration),1024);
    LightRoleStartFrame=ClampRoleLimit(GetPrivateProfileIntW(L"diagnostics",L"light_role_start_frame",0,configuration),1000000,true);
#ifdef BW_WORLD_ADAPTER
    const wchar_t* const logName=L"render-bridge.jsonl";
#else
    const wchar_t* const logName=L"render-trace.jsonl";
#endif
    wcscpy_s(filename+1,MAX_PATH-(filename+1-image),logName);
    LogFile=_wfsopen(image,L"w",_SH_DENYNO);
    if(!LogFile) {
        wchar_t base[MAX_PATH]={};
        const DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",base,MAX_PATH);
        if(n>0 && n<MAX_PATH-64) {
            wchar_t dir1[MAX_PATH]={}, dir2[MAX_PATH]={}, fallback[MAX_PATH]={};
            _snwprintf_s(dir1,MAX_PATH,_TRUNCATE,L"%s\\BlackWhiteRTX",base);
            CreateDirectoryW(dir1,nullptr);
            _snwprintf_s(dir2,MAX_PATH,_TRUNCATE,L"%s\\logs",dir1);
            CreateDirectoryW(dir2,nullptr);
            _snwprintf_s(fallback,MAX_PATH,_TRUNCATE,L"%s\\%s",dir2,logName);
            LogFile=_wfsopen(fallback,L"w",_SH_DENYNO);
        }
    }
    if(!LogFile) {
        wchar_t tmp[MAX_PATH]={};
        const DWORD n=GetTempPathW(MAX_PATH,tmp);
        if(n>0 && n<MAX_PATH-48) {
            wchar_t fallback[MAX_PATH]={};
            _snwprintf_s(fallback,MAX_PATH,_TRUNCATE,L"%sBlackWhiteRTX-%s",tmp,logName);
            LogFile=_wfsopen(fallback,L"w",_SH_DENYNO);
        }
    }
    if(LogFile) {
#ifdef BW_WORLD_ADAPTER
        fprintf(LogFile,"{\"event\":\"verified-image\",\"sha256\":\"%s\",\"diagnostics_only\":false,\"experimental\":true,\"orthographic_ui\":%s,\"cpu_projection\":%s}\n",Expected,EnableOrthographicUi?"true":"false",EnableCpuProjection?"true":"false");
#else
        fprintf(LogFile,"{\"event\":\"verified-image\",\"sha256\":\"%s\",\"diagnostics_only\":true}\n",Expected);
#endif
        {   // 4 GB switch (launcher): whether this process has the large address space, and the free space either side of 2 GB.
            WORD characteristics=0; std::uint64_t top=0;
            const bool large=bw_address_space::LargeAddressAware(&characteristics,&top);
            const auto space=bw_address_space::Measure();
            fprintf(LogFile,"{\"event\":\"address-space\",\"large_address_aware\":%s,\"characteristics\":\"0x%04x\",\"max_address\":\"0x%llx\",\"free_low_mb\":%.1f,\"free_high_mb\":%.1f}\n",
                large?"true":"false",characteristics,static_cast<unsigned long long>(top),space.freeLow/1048576.0,space.freeHigh/1048576.0);
        }
        {   // [debug] save_root (EntryAdmission.cpp): repeat the redirect summary here.
            const char* saveRoot=BWSaveRootSummary();
            if(saveRoot && saveRoot[0]) fprintf(LogFile,"{%s}\n",saveRoot);
        }
        fflush(LogFile);
    }
    memory_reserve::Configure(configuration);
#ifdef BW_LABEL_TRACE
    label_trace_v1::Configure(configuration);
    island_terrain::Configure(configuration);
    terrain_mark::Configure(configuration);
    // 19 Nov 2026: the landscape dispatcher check (which draws are terrain) was only set up by
    // the old per-block routes ([diagnostics] terrain_primary_material / terrain_owned_normal);
    // with both off no landscape draw was marked for the general material. Set it up here.
    if (terrain_mark::enabled) native_landscape_trace_v1::Configure(true, reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)));
    terrain_mesh::Configure(configuration);
    ground_cover::Configure(configuration);
#endif
    sky_time::Configure(configuration);
    weather_tools::Configure(configuration);   // Weather.inc
    bw_compare::Configure(configuration);   // [compare] (Compare.inc)
    {   // [sky] soft_mist_* (ground_mist=3)
        soft_mist::slot=(std::max)(1,(std::min)(200,int(GetPrivateProfileIntW(L"sky",L"soft_mist_slot",128,configuration))));
        soft_mist::maxCount=(std::max)(0,(std::min)(64,int(GetPrivateProfileIntW(L"sky",L"soft_mist_max",64,configuration))));
        soft_mist::seenFrames=LONG(GetPrivateProfileIntW(L"sky",L"soft_mist_seen",30,configuration));
        wchar_t text[32]={};
        GetPrivateProfileStringW(L"sky",L"soft_mist_size",L"",text,32,configuration);
        if(text[0]) { const float v=float(_wtof(text)); if(std::isfinite(v) && v>0.f && v<=10.f) soft_mist::sizeFactor=v; }
        GetPrivateProfileStringW(L"sky",L"soft_mist_height",L"",text,32,configuration);
        if(text[0]) { const float v=float(_wtof(text)); if(std::isfinite(v) && v>0.f && v<=10.f) soft_mist::heightScale=v; }
        soft_mist::base=soft_mist::Look{};
        soft_mist::base.rule=float((std::max)(0,(std::min)(2,int(GetPrivateProfileIntW(L"sky",L"soft_mist_rule",0,configuration)))));
        GetPrivateProfileStringW(L"sky",L"soft_mist_density",L"",text,32,configuration);
        if(text[0]) { const float v=float(_wtof(text)); if(std::isfinite(v) && v>=0.f && v<=10.f) soft_mist::base.density=v; }
        GetPrivateProfileStringW(L"sky",L"soft_mist_opacity",L"",text,32,configuration);
        if(text[0]) { const float v=float(_wtof(text)); if(std::isfinite(v) && v>=0.f && v<=1.f) soft_mist::base.opacity=v; }
        wchar_t alt[1024]={};
        GetPrivateProfileStringW(L"sky",L"soft_mist_alt",L"",alt,1024,configuration);
        soft_mist::altCount=0;
        for(wchar_t* q=alt; *q && soft_mist::altCount<32;) {
            soft_mist::Look l=soft_mist::base;
            wchar_t* e=nullptr;
            l.rule=float((std::max)(0L,(std::min)(2L,wcstol(q,&e,10)))); if(e==q) break; q=e;
            if(*q==L':') { l.density=float(wcstod(q+1,&e)); q=e; }
            if(*q==L':') { l.opacity=float(wcstod(q+1,&e)); q=e; }
            if(*q!=L'@') break;
            const long a=wcstol(q+1,&e,10); if(*e!=L'-') break;
            const long b=wcstol(e+1,&e,10);
            soft_mist::altLook[soft_mist::altCount]=l; soft_mist::altFrom[soft_mist::altCount]=a; soft_mist::altTo[soft_mist::altCount++]=b;
            q=e; while(*q==L','||*q==L' ') ++q;
        }
    }
    ui_defer::Configure(configuration);   // [ui] defer, defer_off
    ui_remaster::Configure(configuration);   // [ui] 3-tier UI remaster keys (UiRemaster.inc)
    hud_3d_preview::enabled=GetPrivateProfileIntW(L"ui",L"hud_3d_preview_fix",0,configuration)!=0;
    presentation::Configure(configuration);   // [ui] lock_cursor (BW_LOCK_CURSOR env override)
    black_factor::Configure(configuration);   // [colour] black_factor, black_factor_off
    table_island::Configure(configuration);   // [interior] table_island, table_step
    perf::Configure(configuration);
    perf_sections::Configure(configuration);
    frame_trace::Configure(configuration);
    objects_whole::Configure(configuration);
    strand_fix::Configure(configuration);
    interior::plain=GetPrivateProfileIntW(L"interior",L"plain",0,configuration)!=0;
    interior::objects=GetPrivateProfileIntW(L"interior",L"objects",1,configuration)!=0;
    interior::lightmaps=GetPrivateProfileIntW(L"interior",L"lightmaps",1,configuration)!=0;
    lod::Configure(configuration);
    interior::glowBlended=GetPrivateProfileIntW(L"interior",L"glow_blended",0,configuration)!=0;
    interior::cutFades=GetPrivateProfileIntW(L"interior",L"cut_fades",0,configuration)!=0;
    interior::flameLights=int(GetPrivateProfileIntW(L"interior",L"flame_lights",0,configuration));
    interior::stateMark=GetPrivateProfileIntW(L"interior",L"state_mark",0,configuration)!=0;
    {
        wchar_t g[32]={};
        GetPrivateProfileStringW(L"interior",L"glow_scale",L"1",g,32,configuration);
        interior::glowScale=static_cast<float>(_wtof(g));
        if(!std::isfinite(interior::glowScale) || interior::glowScale<0.f || interior::glowScale>4.f) interior::glowScale=1.f;
    }
    {
        // [interior] look keys, and [interior_alt] (the same keys, defaults from [interior]) for the alt_camera windows.
        auto readLook=[&](const wchar_t* section, interior::Look& l) {
            wchar_t t[64]={};
            auto num=[&](const wchar_t* key, float& v, float lo, float hi) {
                t[0]=0; GetPrivateProfileStringW(section,key,L"",t,64,configuration);
                if(!t[0]) return;
                const float x=float(_wtof(t)); if(std::isfinite(x) && x>=lo && x<=hi) v=x;
            };
            l.glowMark=GetPrivateProfileIntW(section,L"glow_mark",l.glowMark?1:0,configuration)!=0;
            l.glowVarying=GetPrivateProfileIntW(section,L"glow_varying",l.glowVarying?1:0,configuration)!=0;
            l.glowTextured=GetPrivateProfileIntW(section,L"glow_textured",l.glowTextured?1:0,configuration)!=0;
            num(L"glow_alpha",l.glowAlpha,0.f,1.f);
            l.glowLights=(std::max)(0,(std::min)(16,int(GetPrivateProfileIntW(section,L"glow_lights",l.glowLights,configuration))));
            num(L"glow_range",l.glowRange,1.f,1000.f);
            num(L"glow_merge",l.glowMerge,0.f,200.f);
            num(L"glow_lift",l.glowLift,-100.f,100.f);
            num(L"flame_range",l.flameRange,0.f,1000.f);
            t[0]=0; GetPrivateProfileStringW(section,L"flame_colour",L"",t,64,configuration);
            if(t[0]) { float c[3]={}; if(swscanf_s(t,L"%f,%f,%f",&c[0],&c[1],&c[2])==3 && c[0]>=0.f && c[1]>=0.f && c[2]>=0.f) for(int k=0;k<3;++k) l.flameColour[k]=c[k]; }
            l.directional=GetPrivateProfileIntW(section,L"directional",l.directional?1:0,configuration)!=0;
            l.shaftMark=GetPrivateProfileIntW(section,L"shaft_mark",l.shaftMark?1:0,configuration)!=0;
            l.additiveAlpha=GetPrivateProfileIntW(section,L"additive_alpha",l.additiveAlpha?1:0,configuration)!=0;
            num(L"shaft_alpha",l.shaftAlpha,0.f,4.f);
            num(L"shaft_fade",l.shaftFade,0.f,1.f);
            num(L"shaft_chroma",l.shaftChroma,0.f,1.f);
            num(L"shaft_min",l.shaftMin,0.f,1.f);
            l.shaftLights=(std::max)(0,(std::min)(16,int(GetPrivateProfileIntW(section,L"shaft_lights",l.shaftLights,configuration))));
            num(L"shaft_range",l.shaftRange,1.f,1000.f);
            num(L"shaft_saturation",l.shaftSaturation,0.f,1.f);
            l.lightmapMerge=GetPrivateProfileIntW(section,L"lightmap_merge",l.lightmapMerge?1:0,configuration)!=0;
            l.glass=GetPrivateProfileIntW(section,L"glass",l.glass?1:0,configuration)!=0;
            l.glassGlow=GetPrivateProfileIntW(section,L"glass_glow",l.glassGlow?1:0,configuration)!=0;
            num(L"sky_fill",l.skyFill,-1.f,10.f);
            num(L"exposure_ev",l.exposureEv,-16.f,16.f);
            num(L"tonemap_shadows",l.tonemapShadows,-4.f,4.f);
            num(L"flame_radius",l.flameRadius,0.f,100.f);
            l.glassLights=(std::max)(0,(std::min)(4,int(GetPrivateProfileIntW(section,L"glass_lights",l.glassLights,configuration))));
            num(L"glass_range",l.glassRange,1.f,2000.f);
            num(L"glass_radius",l.glassRadius,0.f,100.f);
            num(L"glass_cone",l.glassCone,1.f,179.f);
            num(L"glass_min",l.glassMin,0.f,1000.f);
            num(L"glass_tint",l.glassTint,0.f,1.f);
            l.lightmapLights=(std::max)(0,(std::min)(16,int(GetPrivateProfileIntW(section,L"lightmap_lights",l.lightmapLights,configuration))));
            num(L"lightmap_range",l.lightmapRange,1.f,1000.f);
            num(L"lightmap_lift",l.lightmapLift,0.f,200.f);
            num(L"lightmap_radius",l.lightmapRadius,0.f,100.f);
            num(L"lightmap_threshold",l.lightmapThreshold,0.f,2.f);
            num(L"lightmap_relative",l.lightmapRelative,0.f,100.f);
            num(L"lightmap_spread",l.lightmapSpread,0.f,1.f);
            num(L"light_gain_ref",l.gainRef,0.f,1.f);
            num(L"light_gain_power",l.gainPower,0.f,4.f);
            num(L"flame_pool",l.flamePool,0.f,20.f);
            num(L"flame_min",l.flameMin,0.f,1000.f);
            num(L"flame_pool_base",l.flamePoolBase,0.f,10.f);
            num(L"flame_min_frac",l.flameMinFrac,0.f,1.f);
            l.probeFrames=(std::max)(1,(std::min)(1000,int(GetPrivateProfileIntW(section,L"probe_frames",l.probeFrames,configuration))));
            num(L"lightmap_floor",l.lightmapFloor,0.f,1.f);
            num(L"lightmap_merge_dist",l.lightmapMergeDist,0.f,500.f);
            l.lightmapOcclusion=GetPrivateProfileIntW(section,L"lightmap_occlusion",l.lightmapOcclusion?1:0,configuration)!=0;
            l.figureLights=(std::max)(0,(std::min)(4,int(GetPrivateProfileIntW(section,L"figure_lights",l.figureLights,configuration))));
            num(L"figure_range",l.figureRange,1.f,1000.f);
            num(L"figure_offset",l.figureOffset,0.f,20.f);
            num(L"figure_up",l.figureUp,-20.f,20.f);
            num(L"figure_radius",l.figureRadius,0.f,10.f);
            num(L"figure_probe",l.figureProbe,1.f,1000.f);
            num(L"glass_disk",l.glassDisk,0.f,2.f);
            num(L"glass_disk_lift",l.glassDiskLift,-200.f,200.f);
            num(L"glass_emissive",l.glassEmissive,0.f,7.9f);
            l.mirrorLights=GetPrivateProfileIntW(section,L"mirror_lights",l.mirrorLights?1:0,configuration)!=0;
            num(L"figure_max",l.figureMax,1.f,1000.f);
            l.flameMax=(std::max)(-1,(std::min)(64,int(GetPrivateProfileIntW(section,L"flame_max",l.flameMax,configuration))));
            l.glassSun=GetPrivateProfileIntW(section,L"glass_sun",l.glassSun?1:0,configuration)!=0;
            num(L"glass_sun_range",l.glassSunRange,0.f,2000.f);
            l.lightBudget=(std::max)(0,(std::min)(256,int(GetPrivateProfileIntW(section,L"light_budget",l.lightBudget,configuration))));
            l.glwLights=(std::max)(0,(std::min)(128,int(GetPrivateProfileIntW(section,L"glw_lights",l.glwLights,configuration))));
            num(L"glw_gain",l.glwGain,0.f,100.f);
            num(L"glw_min_reach",l.glwMinReach,0.f,1000.f);
            num(L"glw_radius",l.glwRadius,0.f,100.f);
            num(L"glw_near_k",l.glwNearK,0.f,100.f);
            num(L"glw_cover",l.glwCover,0.f,1000.f);
            l.backlitLights=(std::max)(0,(std::min)(16,int(GetPrivateProfileIntW(section,L"backlit_lights",l.backlitLights,configuration))));
            num(L"backlit_range",l.backlitRange,0.f,1000.f);
            num(L"backlit_lift",l.backlitLift,0.f,10.f);
            num(L"backlit_radius",l.backlitRadius,0.f,100.f);
            num(L"backlit_min",l.backlitMin,0.f,100.f);
            num(L"backlit_merge",l.backlitMerge,0.f,500.f);
            num(L"backlit_cover",l.backlitCover,0.f,10.f);
            l.backlitText=GetPrivateProfileIntW(section,L"backlit_text",l.backlitText?1:0,configuration)!=0;
            l.backlitDeficit=GetPrivateProfileIntW(section,L"backlit_deficit",l.backlitDeficit?1:0,configuration)!=0;
            num(L"backlit_soft",l.backlitSoft,.05f,1.f);
            num(L"backlit_text_min",l.backlitTextMin,0.f,100.f);
            num(L"glw_room_gain",l.glwRoomGain,0.f,4.f);
            num(L"glw_flame_reach",l.glwFlameReach,0.f,100.f);
            l.glassTransmit=GetPrivateProfileIntW(section,L"glass_transmit",l.glassTransmit?1:0,configuration)!=0;
            num(L"figure_size_ref",l.figureSizeRef,0.f,1000.f);
            l.figureRoomGain=GetPrivateProfileIntW(section,L"figure_room_gain",l.figureRoomGain?1:0,configuration)!=0;
            num(L"figure_tex_power",l.figureTexPower,0.f,4.f);
            l.figureMatte=GetPrivateProfileIntW(section,L"figure_matte",l.figureMatte?1:0,configuration)!=0;
            num(L"figure_adapt",l.figureAdapt,0.f,10.f);
            num(L"room_whole_gain",l.roomWholeGain,.1f,4.f);
            {
                t[0]=0; GetPrivateProfileStringW(section,L"glass_colour",L"",t,64,configuration);
                float v[3]={}; if(t[0] && swscanf_s(t,L"%f,%f,%f",&v[0],&v[1],&v[2])==3 && v[0]>=0.f && v[1]>=0.f && v[2]>=0.f) for(int k=0;k<3;++k) l.glassColour[k]=v[k];
            }
            l.metalLights=(std::max)(0,(std::min)(6,int(GetPrivateProfileIntW(section,L"metal_lights",l.metalLights,configuration))));
            l.metalProps=(std::max)(1,(std::min)(4,int(GetPrivateProfileIntW(section,L"metal_props",l.metalProps,configuration))));
            num(L"metal_gap",l.metalGap,0.f,10.f);
            num(L"metal_height",l.metalHeight,-1.f,3.f);
            num(L"metal_spread",l.metalSpread,0.f,2.f);
            num(L"metal_range",l.metalRange,0.f,100.f);
            num(L"metal_radius",l.metalRadius,0.f,10.f);
            num(L"metal_min",l.metalMin,0.f,1000.f);
            num(L"metal_merge",l.metalMerge,0.f,1000.f);
            num(L"metal_cover",l.metalCover,0.f,4.f);
            auto colour=[&](const wchar_t* key, float* c) {
                t[0]=0; GetPrivateProfileStringW(section,key,L"",t,64,configuration);
                float v[3]={}; if(t[0] && swscanf_s(t,L"%f,%f,%f",&v[0],&v[1],&v[2])==3 && v[0]>=0.f && v[1]>=0.f && v[2]>=0.f) for(int k=0;k<3;++k) c[k]=v[k];
            };
            colour(L"metal_colour",l.metalColour);
            l.metalFillLights=(std::max)(0,(std::min)(4,int(GetPrivateProfileIntW(section,L"metal_fill_lights",l.metalFillLights,configuration))));
            num(L"metal_fill_range",l.metalFillRange,0.f,100.f);
            num(L"metal_fill_radius",l.metalFillRadius,0.f,50.f);
            num(L"metal_fill_height",l.metalFillHeight,-1.f,3.f);
            num(L"metal_fill_out",l.metalFillOut,0.f,10.f);
            num(L"metal_fill_low",l.metalFillLow,-1.f,3.f);
            {
                wchar_t f[256]={}; GetPrivateProfileStringW(section,L"metal_fill",L"",f,256,configuration);
                if(f[0]) {
                    l.metalFillCount=0;
                    for(wchar_t* q=f; *q && l.metalFillCount<8;) {
                        wchar_t* end=nullptr; const unsigned long long id=wcstoull(q,&end,16);
                        if(end==q || *end!=L':') break;
                        q=end+1; const float g=float(wcstod(q,&end));
                        if(end==q) break;
                        l.metalFillTex[l.metalFillCount]=std::uint64_t(id); l.metalFillGain[l.metalFillCount]=g; ++l.metalFillCount;
                        q=end; while(*q==L',' || *q==L' ') ++q;
                    }
                }
            }
            l.tableLight=GetPrivateProfileIntW(section,L"table_light",l.tableLight?1:0,configuration)!=0;
            num(L"table_light_height",l.tableLightHeight,.05f,20.f);
            num(L"table_light_range",l.tableLightRange,0.f,100.f);
            num(L"table_light_radius",l.tableLightRadius,0.f,50.f);
            num(L"table_light_cover",l.tableLightCover,.1f,4.f);
            colour(L"table_light_colour",l.tableLightColour);
        };
        interior_census::on=GetPrivateProfileIntW(L"interior",L"census",0,configuration)!=0;
        readLook(L"interior",interior::base);
        interior::alt=interior::base;
        readLook(L"interior_alt",interior::alt);
        interior::alt2=interior::base; readLook(L"interior_alt2",interior::alt2);
        interior::alt3=interior::base; readLook(L"interior_alt3",interior::alt3);
        auto ranges=[&](const wchar_t* key, LONG* from, LONG* to, int& n) {
            wchar_t r[256]={}; GetPrivateProfileStringW(L"interior",key,L"",r,256,configuration);
            n=0;
            for(wchar_t* q=r; *q && n<8;) {
                wchar_t* end=nullptr; const long a=wcstol(q,&end,10);
                if(end==q || *end!=L'-') break;
                q=end+1; const long b=wcstol(q,&end,10);
                if(end==q) break;
                from[n]=a; to[n]=b; ++n;
                q=end; while(*q==L',' || *q==L' ') ++q;
            }
        };
        ranges(L"alt2_camera",interior::alt2From,interior::alt2To,interior::alt2Count);
        ranges(L"alt3_camera",interior::alt3From,interior::alt3To,interior::alt3Count);
        wchar_t text[256]={};
        GetPrivateProfileStringW(L"interior",L"alt_camera",L"",text,256,configuration);
        interior::altCount=0;
        for(wchar_t* q=text; *q && interior::altCount<8;) {
            wchar_t* end=nullptr; const long a=wcstol(q,&end,10);
            if(end==q || *end!=L'-') break;
            q=end+1; const long b=wcstol(q,&end,10);
            if(end==q) break;
            interior::altFrom[interior::altCount]=a; interior::altTo[interior::altCount]=b; ++interior::altCount;
            q=end; while(*q==L',' || *q==L' ') ++q;
        }
    }
    hand_probe::on=GetPrivateProfileIntW(L"diagnostics",L"hand_probe",0,configuration)!=0;
    hand_probe::states=GetPrivateProfileIntW(L"diagnostics",L"hand_states",0,configuration)!=0;
    {
        wchar_t text[32]={};
        GetPrivateProfileStringW(L"objects",L"foreground_scale",L"0",text,32,configuration);
        foreground::scale=float(_wtof(text));
        GetPrivateProfileStringW(L"objects",L"foreground_floor",L"0",text,32,configuration);
        foreground::floorMargin=(std::max)(0.f,float(_wtof(text)));
        foreground::hand=GetPrivateProfileIntW(L"objects",L"foreground_hand",0,configuration)!=0;
        foreground::fit=GetPrivateProfileIntW(L"objects",L"foreground_fit",0,configuration)!=0;
        GetPrivateProfileStringW(L"objects",L"foreground_fit_margin",L"0.3",text,32,configuration);
        { const float v=float(_wtof(text)); if(std::isfinite(v) && v>=0.f && v<10.f) foreground::fitMargin=v; }
        GetPrivateProfileStringW(L"objects",L"foreground_fit_min",L"0.05",text,32,configuration);
        { const float v=float(_wtof(text)); if(std::isfinite(v) && v>0.f && v<=1.f) foreground::fitMin=v; }
        GetPrivateProfileStringW(L"objects",L"foreground_buried",L"0",text,32,configuration);
        { const float v=float(_wtof(text)); foreground::depthMax=(std::isfinite(v) && v>0.f && v<1000.f)?v:0.f; }
        {   // foreground_buried_alt=A-B,... (diagnostic)
            wchar_t t[512]={}; GetPrivateProfileStringW(L"objects",L"foreground_buried_alt",L"",t,512,configuration);
            foreground::depthAltCount=0;
            for(wchar_t* q=t; *q && foreground::depthAltCount<16;) {
                wchar_t* e=nullptr; const long a=wcstol(q,&e,10); if(e==q || *e!=L'-') break;
                const long c=wcstol(e+1,&e,10);
                foreground::depthAltFrom[foreground::depthAltCount]=a; foreground::depthAltTo[foreground::depthAltCount]=c; ++foreground::depthAltCount;
                while(*e==L',' || *e==L' ') ++e;
                q=e;
            }
        }
        {   // foreground_fit_alt=A-B,... (diagnostic)
            wchar_t t[512]={}; GetPrivateProfileStringW(L"objects",L"foreground_fit_alt",L"",t,512,configuration);
            foreground::fitAltCount=0;
            for(wchar_t* q=t; *q && foreground::fitAltCount<16;) {
                wchar_t* e=nullptr; const long a=wcstol(q,&e,10); if(e==q || *e!=L'-') break;
                const long c=wcstol(e+1,&e,10);
                foreground::fitAltFrom[foreground::fitAltCount]=a; foreground::fitAltTo[foreground::fitAltCount]=c; ++foreground::fitAltCount;
                while(*e==L',' || *e==L' ') ++e;
                q=e;
            }
        }
        GetPrivateProfileStringW(L"objects",L"ground_lift_float",L"0",text,32,configuration);   // [objects] ground_lift_float (TerrainMesh.inc)
        { const float v=float(_wtof(text)); terrain_mesh::liftFloat=(std::isfinite(v) && v>0.f && v<100.f) ? v : 0.f; }
        {
            wchar_t t[512]={}; GetPrivateProfileStringW(L"objects",L"ground_lift_float_alt",L"",t,512,configuration);
            terrain_mesh::liftFloatAltCount=0;
            for(wchar_t* q=t; *q && terrain_mesh::liftFloatAltCount<16;) {
                wchar_t* e=nullptr; const long a=wcstol(q,&e,10); if(e==q || *e!=L'-') break;
                const long c=wcstol(e+1,&e,10);
                terrain_mesh::liftFloatAltFrom[terrain_mesh::liftFloatAltCount]=a; terrain_mesh::liftFloatAltTo[terrain_mesh::liftFloatAltCount]=c; ++terrain_mesh::liftFloatAltCount;
                while(*e==L',' || *e==L' ') ++e;
                q=e;
            }
        }
        HideIntroEyes=GetPrivateProfileIntW(L"objects",L"hide_intro_eyes",0,configuration)!=0;
        miracle_shell_fix::enabled=GetPrivateProfileIntW(L"objects",L"miracle_shell_fix",0,configuration)!=0;
        { wchar_t fit[512]={}; GetPrivateProfileStringW(L"objects",L"intro_eye_fit",L"",fit,512,configuration); intro_eyes::Parse(fit); }
        projected_texture::keep=GetPrivateProfileIntW(L"effects",L"projected",1,configuration)!=0;
        lit_additive::on=(std::max)(0,(std::min)(3,int(GetPrivateProfileIntW(L"effects",L"lit_additive",0,configuration))));
        lit_survey::on=GetPrivateProfileIntW(L"effects",L"lit_survey",0,configuration)!=0;
        lit_additive::blendOn=GetPrivateProfileIntW(L"effects",L"lit_blend",0,configuration)!=0;
        {   // lit_blend_alt=V@A-B,...
            wchar_t t[2048]={}; GetPrivateProfileStringW(L"effects",L"lit_blend_alt",L"",t,2048,configuration);
            lit_additive::blendAltCount=0;
            for(wchar_t* q=t; *q && lit_additive::blendAltCount<64;) {
                wchar_t* e=nullptr; const long v=wcstol(q,&e,10); if(e==q || *e!=L'@') break;
                q=e+1;
                const long a=wcstol(q,&e,10); if(e==q || *e!=L'-') break;
                const long c=wcstol(e+1,&e,10);
                lit_additive::blendAltValue[lit_additive::blendAltCount]=v!=0?1:0;
                lit_additive::blendAltFrom[lit_additive::blendAltCount]=a; lit_additive::blendAltTo[lit_additive::blendAltCount]=c; ++lit_additive::blendAltCount;
                while(*e==L',' || *e==L' ') ++e;
                q=e;
            }
        }
        {   // lit_additive_alt=M@A-B,...
            wchar_t t[512]={}; GetPrivateProfileStringW(L"effects",L"lit_additive_alt",L"",t,512,configuration);
            lit_additive::altCount=0;
            for(wchar_t* q=t; *q && lit_additive::altCount<16;) {
                wchar_t* e=nullptr; const long m=wcstol(q,&e,10); if(e==q || *e!=L'@') break;
                q=e+1;
                const long a=wcstol(q,&e,10); if(e==q || *e!=L'-') break;
                const long c=wcstol(e+1,&e,10);
                lit_additive::altMode[lit_additive::altCount]=int((std::max)(0L,(std::min)(3L,m)));
                lit_additive::altFrom[lit_additive::altCount]=a; lit_additive::altTo[lit_additive::altCount]=c; ++lit_additive::altCount;
                while(*e==L',' || *e==L' ') ++e;
                q=e;
            }
        }
        projected_texture::keepObjects=GetPrivateProfileIntW(L"effects",L"projected_objects",1,configuration)!=0;
        projected_texture::keepVb=GetPrivateProfileIntW(L"effects",L"projected_vb",1,configuration)!=0;
    }
    {
        wchar_t text[256]={};
        GetPrivateProfileStringW(L"interior",L"off_camera",L"",text,256,configuration);
        interior::offCount=0;
        for(wchar_t* q=text; *q && interior::offCount<8;) {
            wchar_t* end=nullptr; const long a=wcstol(q,&end,10);
            if(end==q || *end!=L'-') break;
            q=end+1; const long b=wcstol(q,&end,10);
            if(end==q) break;
            interior::offFrom[interior::offCount]=a; interior::offTo[interior::offCount]=b; ++interior::offCount;
            q=end; while(*q==L',' || *q==L' ') ++q;
        }
    }
    forest_trees::Configure(configuration);
    colour_probe::Configure(configuration);
    texture_watch::Configure(configuration);
    sea_surface::mark=GetPrivateProfileIntW(L"sea",L"mark",terrain_mark::enabled?1:0,configuration)!=0;
    {
        auto readFloat=[&](const wchar_t* key, float& value, float lo, float hi) {
            wchar_t text[32]={};
            GetPrivateProfileStringW(L"sea",key,L"",text,32,configuration);
            if(text[0]) { const float v=float(_wtof(text)); if(std::isfinite(v) && v>=lo && v<=hi) value=v; }
        };
        readFloat(L"seabed_depth",terrain_heights::seabedDepth,0.f,200.f);
        readFloat(L"uv_period",sea_surface::uvPeriod,0.f,100000.f);
        readFloat(L"floor_depth",sea_surface::floorDepth,0.f,1000.f);
        readFloat(L"horizon",sea_surface::horizon,0.f,1.e7f);
        {
            wchar_t t[512]={}; GetPrivateProfileStringW(L"sea",L"horizon_off",L"",t,512,configuration);
            sea_surface::horizonOffCount=0;
            for(wchar_t* p=t; *p && sea_surface::horizonOffCount<16;) {
                wchar_t* end=nullptr; const long a=wcstol(p,&end,10);
                if(end==p || *end!=L'-') { p=end==p?p+1:end; continue; }
                p=end+1; const long b=wcstol(p,&end,10);
                if(end==p) { if(*p) ++p; continue; }
                p=end; sea_surface::horizonOffFrom[sea_surface::horizonOffCount]=a; sea_surface::horizonOffTo[sea_surface::horizonOffCount]=b; ++sea_surface::horizonOffCount;
            }
        }
        readFloat(L"seabed_step",seabed_mesh::step,10.f,80.f);
        readFloat(L"seabed_below",seabed_mesh::below,0.f,5.f);
        readFloat(L"cut_under",sea_surface::cutUnder,0.f,100.f);
        seabed_mesh::enabled=GetPrivateProfileIntW(L"sea",L"seabed_mesh",0,configuration)!=0;
        seabed_mesh::fine=int(GetPrivateProfileIntW(L"sea",L"seabed_fine",1,configuration));
        seabed_mesh::smoothPasses=int(GetPrivateProfileIntW(L"sea",L"seabed_smooth",0,configuration));
        readFloat(L"seabed_fine_depth",seabed_mesh::fineDepth,0.f,200.f);
        readFloat(L"seabed_min_depth",seabed_mesh::minDepth,0.f,100.f); seabed_mesh::minDepthSet=seabed_mesh::minDepth;
        seabed_mesh::clampedNormals=GetPrivateProfileIntW(L"sea",L"seabed_clamped_normals",0,configuration)!=0;
        {   // [sea] seabed_min_depth_at=F-T:D,... (diagnostic)
            wchar_t t[512]={}; GetPrivateProfileStringW(L"sea",L"seabed_min_depth_at",L"",t,512,configuration);
            seabed_mesh::minDepthCount=0;
            for(wchar_t* q=t; *q && seabed_mesh::minDepthCount<16;) {
                wchar_t* e=nullptr; const long a=wcstol(q,&e,10); if(e==q || *e!=L'-') break;
                const long b=wcstol(e+1,&e,10); if(*e!=L':') break;
                const double v=wcstod(e+1,&e);
                const int k=seabed_mesh::minDepthCount++;
                seabed_mesh::minDepthFrom[k]=a; seabed_mesh::minDepthTo[k]=b; seabed_mesh::minDepthValue[k]=float(v);
                q=e; while(*q==L',' || *q==L' ') ++q;
            }
        }
        sea_surface::plane=GetPrivateProfileIntW(L"sea",L"plane",0,configuration)!=0;
        sea_surface::depthColour=GetPrivateProfileIntW(L"sea",L"depth_colour",0,configuration)!=0;
        seabed_mesh::staticBuffers=GetPrivateProfileIntW(L"sea",L"static_buffers",0,configuration)!=0;
        seabed_mesh::merge=GetPrivateProfileIntW(L"sea",L"merge",0,configuration)!=0;
        sea_always::enabled=GetPrivateProfileIntW(L"sea",L"always",0,configuration)!=0;
        seabed_mesh::depthBlur=int(GetPrivateProfileIntW(L"sea",L"depth_blur",0,configuration));
        { wchar_t t[32]={}; GetPrivateProfileStringW(L"sea",L"lake_depth",L"0",t,32,configuration); seabed_mesh::lakeDepth=float(_wtof(t)); terrain_heights::lakeLower=seabed_mesh::lakeDepth; }
        sea_surface::seabedMark=GetPrivateProfileIntW(L"sea",L"seabed_mark",0,configuration)!=0;
        sea_surface::opaque=GetPrivateProfileIntW(L"sea",L"opaque",0,configuration)!=0;
        wchar_t text[32]={};
        GetPrivateProfileStringW(L"sea",L"seabed_colour",L"",text,32,configuration);
        if(text[0]) seabed_mesh::colour=0xff000000u|(DWORD(wcstoul(text,nullptr,16))&0xffffffu);
        readFloat(L"seabed_reach",terrain_heights::seabedReach,1.f,5000.f);
        readFloat(L"seabed_shore",terrain_heights::seabedShore,.05f,20.f);
    }
    BridgePhase=BridgeComposePhase::Configured;
    return true;
}

bool bw_generation_device7_v1::composeRenderBridgeDevice7(IDirect3DDevice7* device,
        const Device7Table& original, Device7Table& candidate) {
    if(BridgePhase!=BridgeComposePhase::Configured || !device ||
        !stagedMetadataTable(original,candidate)) return false;
    ShadowRoleInitialize();
    native_terrain_owned_v1::Initialize();
    native_terrain_primary_v1::Initialize();
    memcpy(OriginalTable,original,sizeof(OriginalTable));
    perf_sections::InstallThunks(OriginalTable);
    candidate[5]=reinterpret_cast<void*>(&TraceBegin);
    EnableInlandBlock64Fallback=EnableOrthographicUi && native_terrain_primary_v1::ready;
    if (EnableInlandBlock64Fallback || island_terrain::enabled || ui_defer::on)
        candidate[6]=reinterpret_cast<void*>(&TraceEndScene);
    candidate[11]=reinterpret_cast<void*>(&TraceTransform);
    candidate[14]=reinterpret_cast<void*>(&TraceMultiplyTransform);
    candidate[20]=reinterpret_cast<void*>(&TraceSetRenderState);
    candidate[22]=reinterpret_cast<void*>(&TraceBeginStateBlock);
    candidate[23]=reinterpret_cast<void*>(&TraceEndStateBlock);
    candidate[25]=reinterpret_cast<void*>(&TracePrimitive);
    candidate[26]=reinterpret_cast<void*>(&TraceIndexed);
    candidate[39]=reinterpret_cast<void*>(&TraceApplyStateBlock);
    candidate[29]=reinterpret_cast<void*>(&TraceStrided);
    candidate[30]=reinterpret_cast<void*>(&TraceIndexedStrided);
    candidate[31]=reinterpret_cast<void*>(&TraceVb);
    candidate[32]=reinterpret_cast<void*>(&TraceIndexedVb);
    if(EnableLightDiagnostics) {
        candidate[SetLight7Slot]=reinterpret_cast<void*>(&TraceSetLight7);
        candidate[LightEnable7Slot]=reinterpret_cast<void*>(&TraceLightEnable7);
        fprintf(LogFile,"{\"event\":\"light-diag-policy\",\"max_events\":%ld,"
            "\"keys\":64,\"initial_calls_per_key\":8,\"changed_interval_frames\":60,"
            "\"heartbeat_interval_frames\":600,\"setlight_vtable_index\":18,"
            "\"lightenable_vtable_index\":44,\"payload_bytes\":104,"
            "\"logging_only\":true,\"burst_opt_in\":%s,\"burst_interval_frames\":%ld,"
            "\"burst_calls_per_frame\":%ld}\n",LightDiagnosticsMaxEvents,
            EnableLightBursts?"true":"false",LightBurstIntervalFrames,LightBurstCallsPerFrame);
        fflush(LogFile);
    }
    if(EnableSelectiveSunlight) {
        SunlightDevice=device;
        candidate[SetLight7Slot]=reinterpret_cast<void*>(&TraceSetLight7);
        candidate[19]=reinterpret_cast<void*>(&TraceGetLight7);
        fprintf(LogFile,"{\"event\":\"selective-sunlight-policy\",\"opt_in\":true,"
            "\"slot\":0,\"caller_guard\":[\"0082F24B\",\"0081E230\"],"
            "\"position_guard\":[-500000,500000,-500000],\"range_bits_guard\":\"5f7fffff\","
            "\"getlight_shadow\":true,\"max_events\":%ld,"
            "\"role_light_view\":\"native-input; sunlight-set contains actual submission\","
            "\"fidelity_scope\":\"bounded early-campaign appearance approximation\"}\n",SunlightMaxEvents);
        fflush(LogFile);
    }
    if(LightRolesActive()) {
        LightRoleDevice=device;
        fprintf(LogFile,"{\"event\":\"light-role-policy\",\"opt_in\":true,\"interval_frames\":%ld,"
            "\"start_frame\":%ld,\"draws_per_frame\":%ld,\"max_events\":%ld,"
            "\"get_render_state_vtable_index\":21,\"get_light_enable_vtable_index\":45,"
            "\"baseline_queries\":1,\"lighting_translation\":false}\n",
            LightBurstIntervalFrames,LightRoleStartFrame,LightRoleDrawsPerFrame,LightRoleMaxEvents);
        fflush(LogFile);
    }
    memcpy(BridgeComposedTable,candidate,sizeof(BridgeComposedTable));
    BridgeComposedDevice=device;
    BridgePhase=BridgeComposePhase::Composed;
    return true;
}

bool bw_generation_device7_v1::armRenderBridgeDevice7(IDirect3DDevice7* device, void* const* sealedTable) {
    if(BridgePhase!=BridgeComposePhase::Composed || device!=BridgeComposedDevice || !sealedTable ||
        memcmp(BridgeComposedTable,sealedTable,sizeof(BridgeComposedTable))!=0) return false;
    TraceTable=sealedTable;
    BridgePhase=BridgeComposePhase::Armed;
    return true;
}

bool bw_generation_device7_v1::finishRenderBridgeDevice7(IDirect3DDevice7* device, void* const* currentTable) {
    if(BridgePhase!=BridgeComposePhase::Armed || device!=BridgeComposedDevice || currentTable!=TraceTable) return false;
    BridgePhase=BridgeComposePhase::Published;
    QueryRoleEnableBaseline(device);
    fprintf(LogFile,"{\"event\":\"installed\",\"device\":\"%p\"}\n",device); fflush(LogFile);
    return true;
}
