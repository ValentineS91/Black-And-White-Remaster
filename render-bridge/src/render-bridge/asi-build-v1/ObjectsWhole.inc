#include <unordered_map>
#include <array>
#include "SkinnedReplaceHeaders.h"
// [objects] whole=1 (17 Nov 2026): game objects drawn by the primitive
// renderer 0x856D40 are submitted as whole models instead of the game's
// CPU-transformed, back-face-culled, screen-space triangles.
//
// Verified by disassembly of runblack.exe (docs/BUILDING_DRAW_ROUTE_20261117.md):
// 0x856D40 (ecx = primitive; 0x84BA90 is the same with per-vertex lighting from
// the vertex normal at +20) stores the primitive at [0xF0517C], reads the
// submesh at [0xFA93BC] (flag bit 0 = skinned: per-vertex-group bone matrices
// from [0xE9FE48]) and the object-to-view matrix through [0xEA9EA0] (4x3, row
// vectors), transforms primitive +0x14 vertices (stride 32: xyz +0, uv +12/+16,
// count +0x10) into the TL buffer 0xE437E0 (vertex i = model vertex i, clipper
// output after them), builds indices at 0xEA5DE0 from the +0x1C triplets
// (count +0x18), dropping triangles outside the frustum and, unless primitive
// +5 bit 0 (two-sided), back faces, and draws through 0x82F810 (DIP return
// 0x82F919; its caller's return 0x8573E8 at +0x30 from the DIP return slot).
//
// Here: model-space vertices and the full index list, WORLD = object-to-view x
// inverse(CPU camera), VIEW/PROJECTION = the CPU camera (as the converted
// draws use), the game's colours (TL diffuse/specular of vertex i), texture and
// render states as the game set them. Skinned submeshes stay on the old path.
namespace terrain_mesh { static float GroundLift(float x, float z); static float DrawnHeight(float x, float z); static float FigureLift(float x, float z); static float FloatWeight(float x, float y, float z); static float GameHeight(float x, float z); static bool LiftFloatOn(); }
#include "ForestTrees.inc"
#include "GroundCover.inc"
namespace objects_whole {
static bool enabled = false;          // [objects] whole
static bool normals = false;          // [objects] normals: model normals (primitive vertex +20) for Remix
static LONG logFrames[8] = {};        // [objects] log_frames=F1,F2,...: one line per object draw at these bridge frames
static int logFrameCount = 0;
// [objects] site_ghost (11 Dec 2026, agent "sites"): a building the player has planned or that is part built is drawn by the
// game as its finished model see-through (a ghost) round a timber scaffold: the same primitive as the finished building,
// alpha-blended (SRCALPHA / INVSRCALPHA, stage-0 alpha MODULATE texture x diffuse), its opacity in the TL vertex alpha
// = the object colour [0xC37D8C]'s alpha (Land 2 Norse site, launches sites-l2/l3: 0x55, later 0x48; finished houses
// 0xFF). The whole route keeps the mesh key, so the house's replacement took the draw, and the village materials are
// written opaque (village_mod.py: use_legacy_alpha_state 0, blend_enabled 0), so it was solid and hid the scaffold.
// General rule, by the draw's own state: a rigid whole draw that blends SRCALPHA / INVSRCALPHA with mean TL vertex
// alpha below 255 is a ghost.
//   2 = ghosts leave the whole route: the game's own see-through model on the old path (no mesh key, no replacement),
//       the 2001 look at every build stage, every tribe (recommended; sites-l3).
//   1 = ghosts keep the route and carry the mean alpha as the texture factor's alpha read by stage 0's alpha argument
//       (in place of DIFFUSE): only acts on a replacement whose material keeps the legacy alpha state; on the opaque
//       village materials it changes nothing (sites-l2).
//   0 = old (default).
// site_ghost_from=F (diagnostic): applied only from camera frame F (same-run before/after);
// site_ghost_log=A-B (diagnostic): one line per (primitive, alpha) of rigid blended / part-alpha draws in camera frames A..B.
static int siteGhost = 0;
static LONG siteGhostFrom = 0, siteGhostLogFrom = 0, siteGhostLogTo = -1;
static volatile LONG siteGhosted = 0, siteGhostLeft = 0;
static bool groundOffsets = true;     // [objects] ground_offsets: keep the per-vertex ground offsets of 0x859530 (see Draw)
// [objects] skinned=1 (18 Nov 2026): skinned submeshes (villagers, animals, the
// creature, the Hand) are submitted whole too, skinned on the CPU here. The
// renderers' skinned branch (0x856D40 at 0x856F27, read in the disassembly):
// primitive +0x20 = number of vertex groups, +0x24 -> groups of 4 bytes
// {uint16 vertex count, uint16 bone}; the groups cover the vertices in order,
// each vertex is moved by one bone (no weights), bone b's 4x3 matrix (model to
// the game's scaled view space, the same layout as [0xEA9EA0]) at
// [0xE9FE48] + 48 b. Here every vertex is transformed by its bone and taken
// back to world space with the CPU camera; WORLD is identity. The result is
// checked against up to 8 unclipped TL vertices of the game's own transform.
static bool skinnedWhole = false;
// [objects] skinned_rigid=1 (18 Nov 2026): a skinned submesh whose vertex groups all
// use one bone is submitted like a rigid object (model-space vertices, WORLD from the
// bone's matrix), so its mesh hash does not change as it animates. 0 = posed world
// positions for every skinned submesh (as before).
static bool skinnedRigid = false;
static volatile LONG skinnedRigidDrawn = 0;
// [objects] skinned_normals=1 (18 Nov 2026): skinned submeshes get smooth vertex
// normals computed here after skinning (posed parts in world space every frame,
// single-bone parts once in model space): face normals weighted by the corner
// angle, summed over every vertex at the same model position (the models split
// vertices along texture seams), leaving out faces more than [objects]
// skinned_crease degrees (default 60) from the vertex's own faces, so hard
// edges (nails, horns, folds) stay. Without normals Remix shades each triangle
// flat. 0 = no normals for skinned parts (old).
static bool skinnedNormals = false;
static float skinnedCreaseCos = .5f;
// [objects] ground_lift=1 (18 Nov 2026): skinned objects (villagers, animals,
// the creature, the Hand) are moved up or down by the bridge mesh's height
// minus the game's own ground height under the object (terrain_mesh::GroundLift):
// the game places them on its flat triangles, the smooth mesh lies up to
// [mesh] walk_dev above or below, and the Hand sank into it. One lift per
// object (its position, else the draw's centre), so its parts stay joined. 0 = off.
static bool groundLift = false;
static volatile LONG lifted = 0;
// [objects] height_log=N (diagnostic, 10 Dec 2026; 0 = off): every N capture camera frames one "figure-height" line per
// skinned or foreground draw: where it stands (root / lowest point), the game's ground and the drawn ground under it, the eye.
static LONG heightLogEvery = 0;
static bool HeightLogNow() {
    if (heightLogEvery <= 0) return false;
    const LONG camera = bw_capture::CameraFrameNow();
    return camera > 0 && camera % heightLogEvery == 0;
}
// [objects] skinned_opaque=1 (18 Nov 2026): a skinned draw the game blends with one
// constant vertex alpha (the Hand, drawn at alpha 0x96 so the ground shows through)
// is submitted opaque: Remix then gives it a shadow and motion vectors (blended
// draws are shaded without either and smeared when moving). 0 = as the game.
static bool skinnedOpaque = false;
static volatile LONG madeOpaque = 0;
// [objects] skinned_smooth=1 (18 Nov 2026, needs skinned_normals): one PN-triangle
// step on skinned parts: every triangle split in four, edge midpoints placed on the
// cubic through the corners' positions and normals (the normal averaged over the
// vertices at one model position, so seams do not open), UVs and colours averaged.
// Rounds the low-polygon silhouettes; the index list stays fixed per part. 0 = off.
static bool skinnedSmooth = false;
// [objects] skinned_smooth_crease=D (27 Nov 2026, with skinned_smooth): hard edges stay hard. An edge
// whose two faces (by model position) meet at more than D degrees gets its new vertex on the straight
// edge, and every edge takes the corners' own (creased, skinned_crease) normals instead of the normal
// averaged over all the vertices at one position, so flat faces next to a hard edge stay flat (the
// Norse gate's posts, planks and braces bulged into wedges). 0 = off (old).
static float skinnedSmoothCreaseCos = 2.f;
// [objects] skinned_tl_uv=1 (18 Nov 2026): a skinned draw whose texture coordinates in
// the game's transformed buffer differ from the model's (generated or scrolled UVs)
// was refused as "not this primitive" and fell back to the game's screen-space draw
// (the Hand). It is taken when the bone transform reproduces the game's own
// projection of its vertices (the posed check), with the game's UVs. 0 = refused (old).
static bool skinnedTlUv = false;
static bool hideSkinned = false;   // perf phase 9 (diagnostic): skinned draws taken and not drawn
// [objects] hand=1 (19 Nov 2026): the Hand's renderer 0x84C3C0 (DIP parent 0x84C9ED, read in
// the disassembly) is taken too (route 3). It is the skinned branch of 0x856D40 with world-space
// bones: per vertex group, view = bone [0xE9FE48]+48b x camera [0xEA9E40] (0x7FAE60), model
// vertex stride 32 (xyz, uv +12, normal +20), TL vertex i = model vertex i at 0xE437E0, game
// lighting baked into the TL colour. Before this the Hand went through the screen-space
// conversion (flat facets, blended, no shadow) and none of the skinned_* options reached it.
// 0 = old path (old).
static bool hand = false;
// [objects] extra_parents=A,B,... (11 Dec 2026; hex return addresses, default none = old): more primitive-renderer
// call sites ([DIP return slot + 0x30]) whose draws are taken as route 1. 0x859526: the renderer the opening
// cutscene's shark (Misc/Intro/fish.l3d, skinned, 69 vertices) is drawn by (dump cutscene-L6, camera 2363-2468);
// on the old path its replacement (INTRO_fish.bwsk) could never match, so the 2001 purple body showed.
static DWORD extraParents[8] = {}; static int extraParentCount = 0;
static bool extraRoute = false;   // the draw being routed came from an extra parent (Recognise -> Draw)
// [objects] skinned_root_space=1 (19 Nov 2026): a posed skinned part goes to Remix in the space
// of its first vertex group's bone (WORLD = that bone in world space), so its vertices, and so
// its mesh hash, stay fixed while the part only moves (the Hand following the cursor) and
// change only when the part is re-posed. 0 = world positions with WORLD = identity (old).
static bool skinnedRootSpace = false;
// [objects] skinned_opaque_neutral=1 (19 Nov 2026, with skinned_opaque and neutral_colour): a
// skinned draw made opaque gets the neutral colour too (the game's baked vertex lighting,
// e.g. the Hand's dark 0x656565, was lit a second time by Remix). 0 = game colour (old).
static bool skinnedOpaqueNeutral = false;
static volatile LONG handDrawn = 0;
// [objects] skinned_mirror=1 (22 Nov 2026): in a posed skinned part, a vertex group whose
// triangles, once posed, wind against the model's own vertex normals (posed by the same bone)
// has its winding reversed. The pig is two-sided with 7 of its 12 bones mirrored: its
// mirrored groups' faces pointed inward, so the bridge's smooth normals and PN smoothing folded
// them (the head vanished, launch e22-l2). Decided per group by a vote of its triangles (face
// normal against the mean of the corners' posed normals). A rule from the bone determinant
// alone flipped every villager (all their bones carry a mirror) and turned them black.
// 0 = model winding (old).
static bool skinnedMirror = false;
// [objects] hand_fade=1 (22 Nov 2026, with skinned_opaque): the Hand's texture fades out toward
// the wrist in its alpha (the bottom rows of Hand_Boned_*: 1 -> 0.4 -> 0); drawn opaque it ended
// in a hard cut. The Hand is drawn twice: opaque where the texture alpha is at least half (alpha
// test), and blended without depth writes where it is below half, so the wrist fades as in the
// game while the hand itself keeps its shadow and motion vectors. 0 = one opaque draw (old).
static bool handFade = false;
// [objects] hand_clear=C (22 Nov 2026): the Hand is lifted so that no vertex lies less than C
// units above the drawn ground under it (the bridge's mesh, which lies above the game's flat
// triangles in hollows, so the fingers sank into it). 0 = as placed by the game (old).
static float handClear = 0.f;
// [objects] hand_clear_test=A-B:C (diagnostic, 25 Nov 2026): hand_clear is C in camera frames A..B.
static LONG handTestFrom = 0, handTestTo = -1; static float handTestClear = 0.f;
// [objects] hand_opaque=1 (24 Nov 2026): the Hand (route 3) always goes to Remix opaque, every
// vertex alpha 255, no blending or alpha test, whatever states the game drew it with (while the
// tutorial's hint showed at the cursor it reached Remix as a stippled translucent ghost without
// shadow). 0 = by skinned_opaque's constant-alpha rule (old).
static bool handOpaque = false;
// [objects] hand_wrist_fade=1 (6 Dec 2026): the Hand (route 3, the original and a skinned replacement alike) is drawn
// in ONE blended pass over all its triangles, back faces included (cull none), opacity = texture alpha x vertex alpha
// (stage-0 alpha MODULATE): opaque where the 2001 art's alpha is 1, fading along the forearm to the art's own end value
// (17/255) as the 2001 Hand does. The original keeps its texture's alpha per pixel (vertex alpha 255); a replacement
// gets per-vertex alpha = the original art's alpha at the vertex's UV (the replacement keeps the original's UV layout;
// SkinnedReplace.inc FadeAlpha), because its own material is opaque. Remix shades it in its alpha-blend mask: opacity
// >= 254/255 resolves as an opaque hit, the faded part stochastically, so there is no draw order to sort. Its direct
// shadow needs rtx.enableDirectAlphaBlendShadows (general.conf): the shadow ray is then attenuated by the opacity, so the
// faded arm casts a fading shadow. Replaces hand_opaque / hand_fade / FLAG_ALPHA_FADE for the Hand while on.
// 0 = old (hand_opaque etc.). [objects] hand_wrist_fade_alt=A-B,... (diagnostic): camera frames where it is flipped.
static bool handWristFade = false;
// [objects] hand_shadow_mark=1 (8 Dec 2026, with hand_wrist_fade): the Hand's blended pass carries texture factor
// 0xFFFEFDF4, so the renderer (rtx.bwMarkedBlendShadow) lets it alone cast its (fading) shadow while
// rtx.enableDirectAlphaBlendShadows stays False for every other blended surface. 0 = no mark (old).
static bool handShadowMark = false;
static LONG wristAltFrom[8] = {}, wristAltTo[8] = {}; static int wristAltCount = 0;
static volatile LONG wristDrawn = 0;
static bool WristFadeNow() {
    bool on = handWristFade;
    if (wristAltCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < wristAltCount; ++k) if (camera >= wristAltFrom[k] && camera <= wristAltTo[k]) { on = !on; break; }
    }
    return on;
}
// The draw states of the one blended pass; Restore puts the game's back.
struct WristStates {
    DWORD v[10] = {};
    void Set(IDirect3DDevice7* d) {
        d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &v[0]); d->GetRenderState(D3DRENDERSTATE_SRCBLEND, &v[1]);
        d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &v[2]); d->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &v[3]);
        d->GetRenderState(D3DRENDERSTATE_CULLMODE, &v[4]); d->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &v[5]);
        d->GetTextureStageState(0, D3DTSS_ALPHAOP, &v[6]); d->GetTextureStageState(0, D3DTSS_ALPHAARG1, &v[7]);
        d->GetTextureStageState(0, D3DTSS_ALPHAARG2, &v[8]);
        if (handShadowMark) { d->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &v[9]); d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEFDF4u); }
        d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE); d->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA); d->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
        d->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE); d->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        InterlockedIncrement(&wristDrawn);
    }
    void Restore(IDirect3DDevice7* d) {
        d->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, v[0]); d->SetRenderState(D3DRENDERSTATE_SRCBLEND, v[1]);
        d->SetRenderState(D3DRENDERSTATE_DESTBLEND, v[2]); d->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, v[3]);
        d->SetRenderState(D3DRENDERSTATE_CULLMODE, v[4]); d->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, v[5]);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, v[6]); d->SetTextureStageState(0, D3DTSS_ALPHAARG1, v[7]);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG2, v[8]);
        if (handShadowMark) d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, v[9]);
    }
};
// Mean rgba (0..1) of a texture's top level, sampled on a 64 x 64 grid; cached per surface (figure diagnostics/rules).
static void TextureMean(IDirectDrawSurface7* texture, float out[4]) {
    static std::unordered_map<IDirectDrawSurface7*, std::array<float, 4>> cache;
    auto it = cache.find(texture);
    if (it != cache.end()) { for (int k = 0; k < 4; ++k) out[k] = it->second[k]; return; }
    std::array<float, 4> m = {0.f, 0.f, 0.f, 1.f};
    DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
    if (SUCCEEDED(texture->Lock(nullptr, &desc, DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, nullptr))) {
        const DDPIXELFORMAT& f = desc.ddpfPixelFormat;
        const DWORD bits = f.dwRGBBitCount, masks[4] = {f.dwRBitMask, f.dwGBitMask, f.dwBBitMask, (f.dwFlags & DDPF_ALPHAPIXELS) ? f.dwRGBAlphaBitMask : 0};
        auto channel = [](DWORD v, DWORD mk) { if (!mk) return 1.f; DWORD sh = 0; while (!((mk >> sh) & 1)) ++sh; return float((v & mk) >> sh) / float(mk >> sh); };
        if ((bits == 16 || bits == 32) && masks[0] && desc.dwWidth && desc.dwHeight && desc.lpSurface) {
            double s[4] = {}; int n = 0;
            for (DWORD y = 0; y < 64; ++y) for (DWORD x = 0; x < 64; ++x) {
                const size_t sy = (size_t(y) * desc.dwHeight + desc.dwHeight / 128) / 64, sx = (size_t(x) * desc.dwWidth + desc.dwWidth / 128) / 64;
                const unsigned char* row = static_cast<const unsigned char*>(desc.lpSurface) + sy * size_t(desc.lPitch);
                DWORD v = 0;
                if (bits == 32) memcpy(&v, row + sx * 4, 4); else memcpy(&v, row + sx * 2, 2);
                for (int k = 0; k < 4; ++k) s[k] += channel(v, masks[k]);
                ++n;
            }
            for (int k = 0; k < 4; ++k) m[size_t(k)] = float(s[k] / n);
        }
        texture->Unlock(nullptr);
    }
    if (cache.size() > 256) cache.clear();
    cache[texture] = m;
    for (int k = 0; k < 4; ++k) out[k] = m[size_t(k)];
}
static volatile LONG handLifted = 0;
static volatile LONG mirroredGroups = 0;
static volatile LONG handLogged = 0;
static volatile LONG tlUvDraws = 0;
// [objects] neutral_colour=RRGGBB (hex, 18 Nov 2026): the diffuse colour of
// whole-submitted objects replaced by this constant (alpha kept). The game's TL
// colour is its own software lighting: light colour x N.L plus ambient, tinted
// orange at dawn and dusk ([0xC37D8C] for unlit objects), which Remix then
// multiplies into the albedo and lights again. Empty = the game's colour.
static bool neutral = false;
static DWORD neutralColour = 0;
// [objects] neutral_opaque_only=1 (18 Nov 2026): neutral_colour only for
// opaque textured draws (alpha blending off, a texture on stage 0). Additive
// and blended effects (the village/temple influence beams) and untextured
// draws keep the game's colour, which is their only colour. 0 = every draw (old).
static bool neutralOpaqueOnly = false;
// [objects] neutral_blended=1 (19 Dec 2026, with neutral_opaque_only): textured alpha-blended draws
// that are not additive (destination blend not ONE: a model with soft or ragged alpha, e.g. the Celtic
// thatch eaves) take the neutral colour too, alpha kept. Their game colour is the same software
// lighting (warm at dawn and dusk), which the path-traced sun ([sky] game_light) now carries, so the
// original was tinted twice and disagreed with its replacement. 0 = they keep the game's colour (old).
static bool neutralBlended = false;
// [objects] forest_split=1 (18 Nov 2026): a ground-fitted draw whose
// per-vertex offsets fall into runs of one constant offset (a forest: the
// tree model repeated, each copy offset to its tree's position) is submitted
// as one draw per run: the run's model vertices, its triangles rebased, and
// WORLD = translate(offset) x the object's world. Each tree then has the
// model's own mesh hash. Refused (merged draw as before) when a triangle
// spans two runs or there is only one run. 0 = off (old).
static bool forestSplit = false;
// [objects] billboard_static=1 (20 Nov 2026): the far level of trees (4-vertex two-sided cards,
// submesh flags 0x8...) is turned to face the camera by the game every frame; Remix then sees
// every far tree's transform change each frame, the scene is never unchanged and the merged
// acceleration structure holding the mod's 3D far crowns is rebuilt every frame. With this the
// card keeps the object's own matrix (object +0x14, rotation and scale as placed), so a 3D
// replacement stands still. 0 = camera-facing as the game (old).
static bool billboardStatic = false;
static volatile LONG billboardsHeld = 0;
static volatile LONG forestDraws = 0, forestTrees = 0, forestRefused = 0;
// [objects] eyes_whole=1 (30 Nov 2026): the environment-mapped renderer 0x852C40 (creature eyeballs, Eyeball.l3d; read in
// the disassembly) is taken too (route 4). It is the two-pass sibling of 0x84BA90: primitive at [0xF0517C], model vertex
// stride 32 (xyz, uv +12, normal +20), the rigid branch transforms by [0xEA9EA0] (a skinned submesh by bone [0xE9FE48]+48b
// x camera [0xEA9E40]), TL vertex i = model vertex i at 0xE437E0 with stride 40 (FVF 0x2C4: uv0 = the model's, uv1 = a
// view-dependent sphere map from the normal for the glint pass), back faces and off-screen triangles dropped into 0xEA5DE0,
// then 0x82F920 draws both passes (DIP return 0x82A8D9, 0x853A31 at +0x64 / +0x68). Here both passes go to Remix with the
// model's positions and its whole index list, WORLD from the matrix, the game's colours and both uv sets from the TL buffer
// (the glint keeps moving with the view; texture coordinates are not in the mesh hash). Cull mode stays CCW as the game
// set it, so Remix drops the far half of the sphere itself. Not indoors (the temple's glass uses the same renderer and has
// its own [interior] handling). 0 = old path (screen-space culled triangles converted per frame).
// Whiskers are NOT taken (30 Nov 2026): they are camera-facing ribbons the strand method 0x847060 builds from
// spring-simulated points (0x8467C0) through 0x81C090 (DIP 0x82F919, 0x81C5B6 at +0x30, 0x84769B at +0x50), two TL
// vertices per point, 4 points per whisker. The points swing by up to 0.4 of the 0.58-unit length between frames
// (eyes_log, launch eyes-l2), so no fixed vertex list can carry them; a bind-pose ribbon skinned by D3D7 vertex blending
// (XYZB3, WORLD..WORLD3 one per point) crashed the Remix server on its first draw (renderer 76296a6, launch eyes-l3).
static bool eyesWhole = false;
// [objects] software_whole=1 (18 Dec 2026, agent "phials"): models drawn by the environment-mapped renderer 0x852C40 stay
// whole when the game draws them see-through. 0x852C40 draws the rigid primitives of such a model through 0x84BA90 (DIP
// 0x82F919, 0x84C3A1 at +0x30, 0x852C7F at +0xC0) and its two-pass ones itself (DIP 0x82A8D9, 0x853A31 at +0x64 / +0x68;
// eyes_whole above). The creature-spell phials inside a one-shot bubble come this way at a vertex alpha below 255 (the
// bubble's fade, 46-149 in run spells-cat2), so [objects] site_ghost=2 read them as building ghosts and left them on the
// old path: the camera-facing triangles only, a different mesh every frame, nothing a mod layer can key. With this option
// a see-through draw from 0x852C40 keeps the whole route (model-space positions, the whole index list, the game's colours
// and alpha from the TL buffer, cull mode as the game set it), so each of its primitives is one stable mesh. Building
// ghosts (drawn by 0x856D40 / 0x84BA90 / 0x859530 from the submesh loops) are not affected. Two more cases the same
// models meet (runs phial-c/-d): (1) drawn from the ordinary submesh loop (0x84BA90, 0x80D944 at +0xC0) the phial is
// blended SRCALPHA / INVSRCALPHA with TL alpha 0 but stage-0 alpha SELECTARG1 TEXTURE, so the vertex alpha is never read;
// site_ghost counted it a ghost all the same. A draw whose stage-0 alpha does not read the diffuse alpha is not a ghost
// here. (2) The potion primitive's v is moved by 0.25 per phial (its atlas row in tex 63), so the uv identity check
// refused it ("objects-not-this-primitive"); this option takes such rigid draws as [objects] uv_rewritten=1 does (the
// projection check proves the primitive; the game's uv are kept, and uv are not in the mesh key). 0 = old (default).
// software_log=A-B (diagnostic): one line per 0x852C40 draw in bridge frames A..B (route taken, alpha, ghost, digest).
static bool softwareWhole = false;
static LONG softwareLogFrom = 0, softwareLogTo = -1;
static bool envRoute = false;   // the draw being routed came from 0x852C40 (Recognise -> Draw)
static volatile LONG softwareKept = 0;
namespace phial_key {   // [objects] phial_potion_key (see the namespace's code below)
struct Rule { std::uint64_t card = 0; DWORD salt = 0; };
static std::vector<Rule> rules;
static LONG logFrom = 0, logTo = -1;
static volatile LONG salted = 0;
}  // namespace phial_key
static bool SoftwareLogNow() { return softwareLogTo >= softwareLogFrom && Frames >= softwareLogFrom && Frames <= softwareLogTo && LogFile; }
// Does stage 0's alpha read the vertex (diffuse) alpha? At stage 0 D3DTA_CURRENT is the diffuse colour too.
static bool StageAlphaReadsDiffuse(IDirect3DDevice7* device) {
    DWORD op = 0, a1 = 0, a2 = 0;
    if (FAILED(device->GetTextureStageState(0, D3DTSS_ALPHAOP, &op)) || FAILED(device->GetTextureStageState(0, D3DTSS_ALPHAARG1, &a1)) ||
        FAILED(device->GetTextureStageState(0, D3DTSS_ALPHAARG2, &a2))) return true;
    auto diffuse = [](DWORD a) { const DWORD sel = a & D3DTA_SELECTMASK; return sel == D3DTA_DIFFUSE || sel == D3DTA_CURRENT; };
    if (op == D3DTOP_DISABLE) return true;                 // alpha passes the diffuse alpha through
    if (op == D3DTOP_SELECTARG1) return diffuse(a1);
    if (op == D3DTOP_SELECTARG2) return diffuse(a2);
    return diffuse(a1) || diffuse(a2) || op == D3DTOP_BLENDDIFFUSEALPHA;
}
// [objects] reflect_whole=1 (8 Dec 2026, engine agent "statue"): the same renderer indoors (route 4 inside the temple). The
// options room's statue (Data\Citadel\engine\optionsdome_l3d.zzz submeshes 1-8) is drawn by it except the two chain sets
// (those go through the ordinary renderer 0x84BA90/0x856D40, already whole with [objects] whole=1). The figure, pans,
// rings and beam come in two passes: the base pass (+0x64 = 0x853A31; opaque for the figure, alpha-blended
// SRCALPHA/INVSRCALPHA for the brass parts, which [interior] glass makes opaque as before) and the reflection pass (+0x68,
// additive ONE/ONE, the room's reflection map on stage 0). Each pass goes whole as for the eyes, so each primitive has one
// mesh key per pass, stable across frames, cameras and launches: geometry hash (tools/buildings/mesh_keys.py) XOR the
// pass's texture key (base: the primitive's own texture embedded in the L3D; reflection: the reflection map). The
// reflection pass keeps its own key, so a mod that replaces the base key also replaces or drops (empty mesh) the
// reflection key; nothing is folded here. Panes larger than reflect_whole_max units across (model x/z extent: the dome
// glass, submesh 0, 71 units; the statue's largest part is 8.8) stay on the old path, so the glass keeps its [interior]
// glass/glass_transmit handling and look exactly. 0 = old path indoors (old).
//   reflect_whole_alt=A-B,... (diagnostic) camera frames where reflect_whole is flipped (same-run comparisons).
//   reflect_keys=1 (diagnostic) logs each primitive/pass's Remix mesh key (geometry hash as dxvk-remix computes it under
//   positions,indices,geometrydescriptor, XOR XXH3 of the stage-0 texture's top level): one line when first seen or when it
//   changes, and a summary with the counters.
// [objects] ground_fit (9 Dec 2026, engine agent "ground"): ground-fitted objects (renderer 0x859530: the village centre,
// storage pit, fields, the temple's outworks; forests are the xyz case) add a per-vertex offset before the transform:
// xyz (stride 12) when the object's vtable+0x1B0 returns non-zero, else y only (stride 4), read backwards from
// [0xF05180]. 0 (old): the layout is guessed from up to 8 probe vertices, xyz first; when the probes have zero lift both
// layouts reproduce them, xyz wins and the y-only offsets are read as xyz (the posts got another primitive's offsets,
// the arms and totem read out of range and stayed on the old path).
//   1: the layout is the object's own answer (the same virtual the renderer calls; the probes still have to agree);
//      offsets baked into the positions as before, so a fitted primitive's key is that of its fitted shape (one per
//      placement, stable across frames and launches).
//   2: as 1, but a y-only primitive whose UNFITTED key (model positions, = tools/buildings/mesh_keys.py's offline key,
//      the same for every placement and launch) is named by an installed mod (a "mesh_<KEY>" in any
//      rtx-remix\mods\*\*.usda, read once at start) is sent unfitted under that key: the mod's mesh replaces it at the
//      object's own transform, unlifted, so a replacement meets the ground by itself (author it to run into the earth,
//      as the houses do). Every other primitive is drawn fitted as in 1 (picture unchanged). With Remix's replacement
//      meshes switched off, a named primitive shows its original unfitted (lifts on Land 1: <= 0.54 units).
//      (Tried first, 9 Dec 2026, launch ground-g1: the lift put back by Remix through D3D7 vertex blending, XYZB1 with
//      WORLD/WORLD1 = lift translations, so the original stays fitted and replacements not: the Remix server crashed with
//      an access violation within a second of the first blended draw, as the whisker ribbons did in eyes-l3. Removed.)
//   ground_fit_alt=A-B:M,... (diagnostic) camera frames A..B use mode M instead (same-run comparisons).
//   ground_mods=<dir> (default <game>\rtx-remix\mods) where mode 2 reads the named keys.
// [objects] key_log=1 (diagnostic): one line per ground-fitted primitive and placement when first seen or when its key
//   changes (key as sent, key of the unfitted model, layout, lift), and a table with the counters.
// [objects] key_watch=x,z,r and key_watch_frames=A-B (diagnostic): in camera frames A..B one line per draw of the objects
//   whose position was within r of (x, z) when first seen (up to 8, followed wherever they go): route, Remix key, centre;
//   draws of those objects that miss the whole route are logged as old-path draws (key changes with every move).
static int groundFit = 0;
static LONG groundAltFrom[8] = {}, groundAltTo[8] = {}; static int groundAltMode[8] = {}, groundAltCount = 0;
static int GroundFitNow() {
    if (groundAltCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < groundAltCount; ++k) if (camera >= groundAltFrom[k] && camera <= groundAltTo[k]) return groundAltMode[k];
    }
    return groundFit;
}
static bool keyLog = false;
// [objects] key_texcoords=1 key_split=K1,K2,... (8 Dec 2026, engine agent "bridge fx"): the default hash rule ignores texcoords,
//   so primitives with the same positions, indices and texture but other texcoords share one key (mid-distance T_BEECH and
//   T_CEDAR: 4BF5317D84363311). A whole-drawn rigid primitive whose unfitted key (model positions XOR the stage-0 texture's
//   key, = tools/buildings/mesh_keys.py) is listed in key_split is sent with its index list changed by a texcoord hash (FNV-1a
//   64 of the used vertices' u,v): the first 21 triangles' corners rotated (winding kept) and 1-8 zero-area triangles (v,v,v)
//   on used vertices appended, so its key differs per texcoord set; the picture is unchanged. Every other key is unchanged.
//   New keys: `mesh_keys.py --collisions` (it also prints every colliding key as a key_split line). key_texcoords=2 splits
//   every whole rigid primitive (all keys change: not for use with the existing mod). key_split_log=1: one line per split
//   primitive. 0 = off (old).
static int keyTexcoords = 0;
static bool keySplitLog = false;
static LONG keySplitFrom = 0;   // key_split_from=F (diagnostic): split only from capture camera frame F (same-run before/after)
static std::unordered_set<std::uint64_t> keySplit;
static volatile LONG keySplitDraws = 0;
static float keyWatch[3] = {}; static bool keyWatchOn = false; static LONG keyWatchFrom = 0, keyWatchTo = -1;
static DWORD watchObjects[8] = {}; static int watchCount = 0;
static thread_local DWORD watchParent = 0;   // the dispatcher's caller (+0x30) of the last draw Recognise saw
// [objects] ground_pieces=1 (21 Nov 2026, engine agent "ground pieces"; needs ground_fit=2): a ground-fitted y-only primitive
//   may be replaced piece by piece. Its pieces are the connected parts of its own triangle list (triangles sharing a vertex
//   index: on the workshop's fence primitive every fence panel, the pole and the gable frame are pieces). A piece whose own key
//   (its vertices, unfitted model positions, compacted in ascending index order, its triangles in their order and re-indexed;
//   XOR the stage-0 texture's key: tools/buildings/mesh_keys.py --pieces) is named by an installed mod is drawn on its own,
//   unfitted, under that key, with WORLD = shear x the object's transform: y += a + b x + c z in model space, the plane that
//   fits the game's own lifts of that piece's vertices (least squares; the lift itself when they are constant), so the
//   replacement of a fence panel follows the ground under the original panel, its ends at their own heights. The rest of the
//   primitive is drawn fitted as before (one draw). A primitive whose whole key is named keeps ground_fit 2's unfitted route;
//   primitives with no named piece are untouched. 0 = off (old).
//   ground_pieces_off=A-B,... (diagnostic) camera frames where it is off (same-run comparisons).
// [objects] wheat_slope_fit=1: keep the game's height offsets on sloping
// T_WHEAT fields, so the flat toys_flora replacement cannot shadow wheat.usda.
static bool wheatSlopeFit = false;
static bool groundPieces = false;
static LONG piecesOffFrom[8] = {}, piecesOffTo[8] = {}; static int piecesOffCount = 0;
static volatile LONG groundPieceDraws = 0, groundPiecePrims = 0;
static bool GroundPiecesNow() {
    if (!groundPieces) return false;
    const LONG camera = bw_capture::CameraFrameNow();
    for (int k = 0; k < piecesOffCount; ++k) if (camera >= piecesOffFrom[k] && camera <= piecesOffTo[k]) return false;
    return true;
}
// [objects] ground_rewritten (26 Nov 2026, engine agent "grain heap"): ground-fitted primitives the game draws with texture
//   coordinates it rewrote (the TL buffer's uv differ from the model's; the store's food heap B_GRAIN below full stock).
//   The bridge refused them as "objects-not-this-primitive" and they reached Remix as screen-space triangles whose key
//   changed with the stock and the camera. 0 = refused (old).
//   1: taken when the model vertices plus the game's own ground offsets reproduce the game's projection of up to 64 unclipped
//      vertices (the ground_fit probe test; the positions are the model's, so it is this primitive), with the game's uv. Sent
//      UNFITTED (model positions: one key for every placement and stock level, = tools/buildings/mesh_keys.py's key of the
//      model, the same as the full heap's unfitted key) with WORLD = shear x the object's transform, the shear (y += a + b x
//      + c z in model space) being the plane that fits the game's lifts (least squares, as ground_pieces). Once a primitive
//      has been seen rewritten, every ground-fitted draw of it is taken the same way, so the full heap (whose uv are
//      unchanged; the mesh is shared by every store) joins the same route. (All ground-fitted primitives share material
//      type 2, so the type cannot tell them apart: launch gh1.) What the game does (gh1, ThreeGods): B_GRAIN is the same
//      141-vertex model at every stock, ground-fitted as usual; the stock is the object's own height: the heap object is
//      moved DOWN into the pit (y 3-6 units below full) and its texture v moved by 0.0387 per unit sunk (0.125-0.244), so
//      the grain stays put on the ground while less of the mound shows. So the object's matrix carries the stock level.
//   ground_rewritten_smooth=N (with 1): N PN-triangle steps (each splits every triangle in four, edge midpoints on the cubic
//      through the corners' smooth normals) and smooth normals, unless an installed mod names the unfitted key (then the
//      mod's mesh replaces it, sent untouched). The smoothed mesh carries the game's lifts per vertex (WORLD = the object's
//      transform), so its edge meets the ground exactly; its key is then one per placement (stable over stock and frames). Not while the tour key 'colour game' holds (the 2001 frame). 0 = none.
//   ground_rewritten_alt=A-B,... (diagnostic) camera frames where ground_rewritten is off (same-run comparisons).
//   ground_rewritten_log=1 (diagnostic): one line per object every 600 camera frames (and in dump frames) with every vertex:
//      model xyz uv, TL x y z rhw uv, clip code, the raw offsets, plus matrices and the primitive header.
static int groundRewritten = 0, groundRewrittenSmooth = 0;
static bool groundRewrittenLog = false;
static LONG rewrittenAltFrom[32] = {}, rewrittenAltTo[32] = {}; static int rewrittenAltCount = 0;
static std::unordered_set<DWORD> rewrittenPrims;   // primitives seen drawn with rewritten uv (the mesh is shared by every placement)
static volatile LONG rewrittenDrawn = 0, rewrittenRefused = 0, rewrittenNamed = 0;
static bool GroundRewrittenNow() {
    if (!groundRewritten) return false;
    const LONG camera = bw_capture::CameraFrameNow();
    for (int k = 0; k < rewrittenAltCount; ++k) if (camera >= rewrittenAltFrom[k] && camera <= rewrittenAltTo[k]) return false;
    return true;
}
// [objects] uv_rewritten (27 Nov 2026, engine agent "miracles r2"): rigid (kind 1) object draws whose texture coordinates the
//   game rewrote (the water miracle's rain cylinder scrolls its v every frame; the one-shot bubbles pick an atlas cell) were
//   refused as "objects-not-this-primitive" and reached Remix as per-frame screen-space triangles (the rain was never seen).
//   1: taken whole when the model vertices through the object's matrix reproduce the game's projection of at least 3 of up to
//   8 unclipped vertices (0.05 px, as the skinned check), sent with the game's uv. 0 = refused (old).
//   uv_rewritten_alt=A-B,... (diagnostic) camera frames where it is off (same-run comparisons).
static bool uvRewritten = false;
static LONG uvRewrittenAltFrom[16] = {}, uvRewrittenAltTo[16] = {}; static int uvRewrittenAltCount = 0;
static volatile LONG uvRewrittenDrawn = 0, uvRewrittenMismatch = 0;
static bool UvRewrittenNow() {
    if (!uvRewritten) return false;
    const LONG camera = bw_capture::CameraFrameNow();
    for (int k = 0; k < uvRewrittenAltCount; ++k) if (camera >= uvRewrittenAltFrom[k] && camera <= uvRewrittenAltTo[k]) return false;
    return true;
}
static volatile LONG groundUnfitted = 0, groundLayoutDisagree = 0;
static std::unordered_set<std::uint64_t> modMeshKeys;   // ground_fit 2: every mesh_<KEY> the installed mods name
static wchar_t groundModsDir[MAX_PATH] = {};
static void ReadModMeshKeys() {
    modMeshKeys.clear();
    wchar_t pattern[MAX_PATH];
    swprintf_s(pattern, L"%s\\*", groundModsDir);
    WIN32_FIND_DATAW dir = {};
    HANDLE dirs = FindFirstFileW(pattern, &dir);
    if (dirs == INVALID_HANDLE_VALUE) return;
    int files = 0;
    do {
        if (!(dir.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || dir.cFileName[0] == L'.') continue;
        wchar_t usda[MAX_PATH];
        swprintf_s(usda, L"%s\\%s\\*.usda", groundModsDir, dir.cFileName);
        WIN32_FIND_DATAW file = {};
        HANDLE found = FindFirstFileW(usda, &file);
        if (found == INVALID_HANDLE_VALUE) continue;
        do {
            wchar_t path[MAX_PATH];
            swprintf_s(path, L"%s\\%s\\%s", groundModsDir, dir.cFileName, file.cFileName);
            FILE* f = _wfsopen(path, L"rb", _SH_DENYNO);
            if (!f) continue;
            std::string text;
            char chunk[65536];
            size_t n;
            while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) text.append(chunk, n);
            fclose(f);
            ++files;
            for (size_t at = text.find("mesh_"); at != std::string::npos; at = text.find("mesh_", at + 5)) {
                if (at + 21 > text.size()) break;
                std::uint64_t k = 0; bool ok = true;
                for (size_t i = at + 5; i < at + 21 && ok; ++i) {
                    const char c = text[i];
                    const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                    ok = v >= 0; k = (k << 4) | std::uint64_t(v < 0 ? 0 : v);
                }
                if (ok) modMeshKeys.insert(k);
            }
        } while (FindNextFileW(found, &file));
        FindClose(found);
    } while (FindNextFileW(dirs, &dir));
    FindClose(dirs);
    if (LogFile) {
        wchar_t shown[MAX_PATH];
        wcscpy_s(shown, groundModsDir);
        for (wchar_t* c = shown; *c; ++c) if (*c == L'\\') *c = L'/';
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"ground-fit-mod-keys\",\"dir\":\"%ls\",\"files\":%d,\"keys\":%zu}\n", shown, files, modMeshKeys.size());
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
}
// [interior] room_whole=1 (20 Nov 2026, engine agent "room"): the temple rooms' own renderer 0x857B20 (called from the room
// submesh loop at 0x80A896/0x80A9B0; dispatcher return 0x858765 at +0x64 of the DIP 0x82A8D9; albedo pass +0x34 = 0x82F9B3,
// lightmap pass 0x82FA61) sent whole. Read in the disassembly: it is the two-uv-set sibling of 0x856D40: it stores its primitive
// at [0xF0517C], transforms model vertex i (stride 32, xyz +0, uv +12) by [0xEA9EA0] (scaled view space) into TL vertex i at
// 0xE437E0 (stride 40, FVF 0x2C4: uv0 from the model, remapped by the sub-rectangle at [0xF05178] when set; uv1 the lightmap's
// from a separate array), clips and drops back faces into 0xEA5DE0. So the eyes route applies unchanged: model positions, the
// whole index list, WORLD from the matrix, the game's colours and both uv sets from the TL buffer. Each room primitive then
// reaches Remix with one stable key, geometry (= tools/buildings/mesh_keys.py) XOR its stage-0 texture (the L3D's embedded
// texture), and mod meshes keyed that way (cave.usda: the palms) replace it. A primitive whose matrix mirrors (negative
// determinant: the rooms drawn again below a shiny floor) is sent with the cull mode reversed, as the screen-space winding
// reverses. 0 = old path (screen-space clipped triangles converted per frame; no stable key).
//   1: every room primitive whole. The rooms are then closed shells for the path tracer (the old path had only what was on
//      screen): light that escaped before now bounces, and the cave and the save room read brighter (launch room-on: the
//      save room's mean luminance 74 -> 154); the lights were tuned on the leaky rooms.
//   2: only the primitives an installed mod names (a "mesh_<KEY>" in any rtx-remix\mods\*\*.usda, as [objects]
//      ground_fit=2 reads them) go whole, so mod replacements apply and the rest of the room is drawn as before.
//   room_whole_alt=A-B,... (diagnostic) camera frames where room_whole is flipped (same-run comparisons).
//   [objects] reflect_keys=1 also logs the room primitives' keys (pass 10 albedo, 11 lightmap).
static int roomWhole = 0;
static LONG roomAltFrom[8] = {}, roomAltTo[8] = {}; static int roomAltCount = 0;
static volatile LONG roomDrawn = 0, roomRefused = 0, roomMirrored = 0, roomMirrorLeft = 0, roomNotNamed = 0;
static bool roomMirror = true;   // [interior] room_whole_mirror=0: mirrored primitives (negative determinant) stay on the old path
static bool RoomWholeNow() {
    bool on = roomWhole != 0;
    if (roomAltCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < roomAltCount; ++k) if (camera >= roomAltFrom[k] && camera <= roomAltTo[k]) { on = !on; break; }
    }
    return on;
}
static bool reflectWhole = false;
static float reflectWholeMax = 30.f;
static LONG reflectAltFrom[8] = {}, reflectAltTo[8] = {}; static int reflectAltCount = 0;
static bool reflectKeys = false;
static volatile LONG reflectDrawn = 0, reflectPanes = 0;
static thread_local int reflectPass = 0;   // set by Recognise indoors: 1 base pass (+0x64), 2 reflection pass (+0x68)
static bool ReflectWholeNow() {
    bool on = reflectWhole;
    if (reflectAltCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < reflectAltCount; ++k) if (camera >= reflectAltFrom[k] && camera <= reflectAltTo[k]) { on = !on; break; }
    }
    return on;
}
// [objects] object_tint (8 Dec 2026, engine agent "eyelids"): the game's object colour carried to Remix. Every object
// renderer (0x84BA90, 0x856D40, 0x85AB10, 0x859530, 0x85BA30, the Hand's 0x84C3C0) starts its TL colour from the
// global object colour [0xC37D8C] (x the primitive's own colour at +0x0C when its +0x08 is 0, 0x7ACF70), then
// multiplies by the vertex light; the caller sets it per object (object+0x4C). It is the scene light x the object's
// brightness for almost everything, but the creatures' eyelids (Eyelid.l3d, the eye atlas's near-white fur patch:
// ffb26020 by day against the body's ffedffff) and the wheat fields (T_WHEAT, fe92ae58..) carry their own colour
// there. The neutral colour (neutral_colour) drops it, and a Remix replacement mesh (creature_eyes.py's smooth lid)
// never sees a vertex colour at all, so the lids read white. With this on, a draw that gets the neutral colour and
// whose colour / scene light (TintOf) is off the light's hue has its stage-0 DIFFUSE argument (texture x diffuse)
// pointed at TFACTOR = that ratio, which Remix applies to the albedo of the original or replacement material alike. Draws that
// already carry a bridge texture-factor mark (figure_light, figure_matte) are left alone. Bits: 1 rigid draws,
// 2 skinned draws (incl. skinned_replace). 0 = off (old). object_tint_alternate=N (diagnostic): off where
// (camera frame / N) is odd. object_tint_log=A-B: one line per (primitive, colour) seen in camera frames A..B.
static int objectTint = 0;
static LONG objectTintAlternate = 0, objectTintLogFrom = 0, objectTintLogTo = -1;
static float objectTintHue = 0.9f;   // object_tint_hue: tint only draws whose colour/L has min/max channel below this
static bool buildingChar = false;    // [objects] building_char=1: preserve darkened neutral charring on damaged/burning buildings
static float buildingCharThreshold = 0.72f;
static volatile LONG objectTinted = 0;
static LONG eyesAlternate = 0;   // [objects] eyes_alternate=N (diagnostic): eyes_whole off in camera frames where (frame / N) is odd, for same-run comparisons
static LONG eyesLogFrom = 0, eyesLogTo = -1;  // [objects] eyes_log=A-B: one line per eye draw (and whisker strand) in bridge frames A..B
static volatile LONG eyesDrawn = 0, eyesRefused = 0;
static thread_local int route = 0;   // set by TraceIndexed (Recognise), consumed by IndexedAtCaller: 1 rigid, 2 ground-fitted
static volatile LONG drawn = 0, skinnedDrawn = 0, skinned = 0, refused = 0, oldTriangles = 0, wholeTriangles = 0;
static const char* lastRefusal = "";

static bool LogThisFrame(LONG frame) {
    if (DumpNow) return true;   // [dump] camera_frames / frame: object lines too
    for (int i = 0; i < logFrameCount; ++i) if (logFrames[i] == frame) return true;
    return false;
}
struct CachedCamera {
    float key[17] = {};
    bool have = false;
    CpuCamera cpu;
    float v2w[12] = {};
    float eye[3] = {};
    D3DMATRIX view = {};
    D3DMATRIX projection = {};
};
static const CachedCamera& CachedCpuCamera() {
    static thread_local CachedCamera cache;
    float cur[17];
    memcpy(cur, reinterpret_cast<const void*>(0x00ea1d28), 12 * sizeof(float));
    cur[12] = *reinterpret_cast<const float*>(0x00e83a00);
    cur[13] = *reinterpret_cast<const float*>(0x00e83a04);
    cur[14] = *reinterpret_cast<const float*>(0x00e839f0);
    cur[15] = *reinterpret_cast<const float*>(0x00e839f4);
    cur[16] = *reinterpret_cast<const float*>(0x00e839e0);
    if (cache.have && memcmp(cur, cache.key, sizeof(cur)) == 0) return cache;
    memcpy(cache.key, cur, sizeof(cur));
    cache.cpu = CpuCamera::Read();
    cache.have = true;
    if (cache.cpu.valid) {
        const CpuCamera& c = cache.cpu;
        for (int j = 0; j < 3; ++j) {
            cache.v2w[j] = c.inv[j] / c.cotX;
            cache.v2w[3 + j] = c.inv[3 + j] / c.cotY;
            cache.v2w[6 + j] = c.inv[6 + j];
            cache.v2w[9 + j] = -(c.t[0] * c.inv[j] + c.t[1] * c.inv[3 + j] + c.t[2] * c.inv[6 + j]);
            cache.eye[j] = cache.v2w[9 + j];
        }
        cache.view = c.View();
        cache.projection = c.Projection();
    }
    return cache;
}
#include "SkinnedReplace.inc"   // [objects] skinned_replace_dir (23 Nov 2026)
// Tour key 'colour game' (24 Nov 2026, capture\Tour.inc): while set, whole-submitted objects keep the game's own TL
// colour (no neutral_colour, no figure_light mark), so a raster frame in the same run shows the 2001
// picture (objects lit by the game at dusk and night) instead of the neutral grey Remix relights. 0 = as configured.
extern "C" volatile LONG BWTourGameColour = 0;
#include "TempleExterior.inc"   // [objects] temple_replace (16 Dec 2026): Option-A continuous temple morph + PBR v2
// [objects] figure_light=1 (24 Nov 2026, renderer rtx.bwFigureLight / bwFigureGradeKeep): living things at night carry the
// game's own lighting of them. The game lights every object in software (its TL colour: light x N.L plus its object
// ambient), and at night it gives a figure a near-neutral 0.4-0.45 (tiger at 0 h: 104/112/114) while the ground it stands
// on is drawn from a dark blue-tinted page, so in 2001 the creature reads about twice as bright as the ground and keeps
// its orange. The whole route sends figures with the neutral colour instead, so Remix lit them with the moon alone (grey,
// as dark as the ground). Now each skinned draw of a living thing (its LH3D object belongs to a game thing whose class or
// a base class is named in figure_classes) gets texture factor 0xFFFEFBnn, nn = 32 x figure_light_gain x the object's
// mean TL luminance (smoothed over frames, all its parts alike) x the night fraction (sky blend - 1, 0 by day and at
// dusk) ^ figure_light_power; the renderer adds texture x nn / 32 x rtx.bwFigureLight as emission and spares the pixel
// from the night grade. Outdoors only. 0 = off (old).
namespace figure_light {
static bool on = false;
static float gain = 1.f, power = 1.f;
// [objects] figure_light_tl_power=P (26 Nov 2026): the game's TL colour is display-referred (2001 drew texture x TL in
// display space), so the light it stands for is about TL^2.2 in linear terms; the mark takes level^P. With P = 1 (old) a
// dim-lit figure (pig, villager at night: TL 0.2-0.3) came out 3-4x the true 2001 brightness while the bright-lit creature
// (TL 0.6) matched (launch nf2, tour key 'colour game' frames). figure_light_alt=A-B,... (diagnostic): camera frames where
// gain and tl_power are 1 (old), for same-run comparisons.
static float tlPower = 1.f;
static LONG altFrom[16] = {}, altTo[16] = {}; static int altCount = 0;
static bool AltNow() {
    const LONG camera = bw_capture::CameraFrameNow();
    for (int k = 0; k < altCount; ++k) if (camera >= altFrom[k] && camera <= altTo[k]) return true;
    return false;
}
static int logOn = 0;
static std::vector<std::string> classes;   // [objects] figure_classes (comma list), default Living,Creature,Villager,Animal
static std::unordered_map<DWORD, bool> livingByVtable;
static std::unordered_map<DWORD, bool> livingObjects;   // LH3D object -> living (rebuilt every 8 frames)
static LONG builtFrame = -100;
static volatile LONG marked = 0, unmarkedSkinned = 0, logged = 0;
struct Fig { LONG frame = -1; double sum = 0; double n = 0; float smooth = -1.f; int mark = 0; float lastMean = 0; LONG seen = 0; };
static std::unordered_map<DWORD, Fig> figs;
static bool NameIsLiving(const char* raw) {
    const char* s = strncmp(raw, ".?AV", 4) == 0 ? raw + 4 : raw;
    for (const std::string& c : classes) {
        const size_t n = c.size();
        if (n && strncmp(s, c.c_str(), n) == 0 && s[n] == '@') return true;
    }
    return false;
}
// RTTI: vtable[-1] -> complete object locator; +0x10 class hierarchy descriptor (+8 count, +0xC base class array);
// each base class descriptor +0 -> type descriptor, name at +8. The class itself is the first entry.
static bool VtableIsLiving(DWORD vtable, std::string* names) {
    DWORD locator = 0, hierarchy = 0, count = 0, array = 0;
    if (!SafeCopy(&locator, reinterpret_cast<const void*>(static_cast<uintptr_t>(vtable) - 4), 4) ||
        !SafeCopy(&hierarchy, reinterpret_cast<const void*>(static_cast<uintptr_t>(locator) + 0x10), 4) ||
        !SafeCopy(&count, reinterpret_cast<const void*>(static_cast<uintptr_t>(hierarchy) + 8), 4) ||
        !SafeCopy(&array, reinterpret_cast<const void*>(static_cast<uintptr_t>(hierarchy) + 0xC), 4) || count > 64) return false;
    bool living = false;
    for (DWORD i = 0; i < count; ++i) {
        DWORD base = 0, type = 0; char raw[64] = {};
        if (!SafeCopy(&base, reinterpret_cast<const void*>(static_cast<uintptr_t>(array) + 4 * i), 4) ||
            !SafeCopy(&type, reinterpret_cast<const void*>(static_cast<uintptr_t>(base)), 4) ||
            !SafeCopy(raw, reinterpret_cast<const void*>(static_cast<uintptr_t>(type) + 8), sizeof(raw) - 1)) break;
        if (NameIsLiving(raw)) living = true;
        if (names) { if (!names->empty()) *names += ">"; const char* s = strncmp(raw, ".?AV", 4) == 0 ? raw + 4 : raw; size_t k = 0; while (s[k] && s[k] != '@' && k < 40) ++k; names->append(s, k); }
    }
    return living;
}
static void Rebuild() {
    if (Frames - builtFrame < 8 && Frames >= builtFrame) return;
    builtFrame = Frames;
    livingObjects.clear();
    skinned_replace::ForEachThing([&](DWORD thing) {
        DWORD vtable = 0, object = 0;
        if (!SafeCopy(&vtable, reinterpret_cast<const void*>(static_cast<uintptr_t>(thing)), 4) || vtable < 0x400000 || vtable > 0x1000000) return;
        auto it = livingByVtable.find(vtable);
        if (it == livingByVtable.end()) {
            std::string names;
            const bool living = VtableIsLiving(vtable, logOn ? &names : nullptr);
            it = livingByVtable.emplace(vtable, living).first;
            if (logOn && LogFile && livingByVtable.size() <= 96) {
                AcquireSRWLockExclusive(&LogLock);
                fprintf(LogFile, "{\"event\":\"figure-class\",\"frame\":%ld,\"vtable\":\"%08lx\",\"living\":%d,\"bases\":\"%s\"}\n", Frames, vtable, living ? 1 : 0, names.c_str());
                fflush(LogFile);
                ReleaseSRWLockExclusive(&LogLock);
            }
        }
        if (!it->second) return;
        if (SafeCopy(&object, reinterpret_cast<const void*>(static_cast<uintptr_t>(thing) + 0x40), 4) && object >= 0x10000) livingObjects[object] = true;
    });
    if ((Frames & 1023) == 0) for (auto f = figs.begin(); f != figs.end();) { if (Frames - f->second.seen > 600) f = figs.erase(f); else ++f; }
}
// The texture-factor mark for this skinned draw (0 = none).
static DWORD MarkFor(DWORD object, const unsigned char* tl, DWORD n) {
    if (!on || !object || !n || BWTourGameColour) return 0;
    const float blend = sky_time::Blend();
    float night = (std::min)(1.f, (std::max)(0.f, blend - 1.f));
    if (night <= 0.f || interior::Inside()) return 0;
    if (power != 1.f) night = std::pow(night, power);
    Rebuild();
    if (livingObjects.find(object) == livingObjects.end()) { InterlockedIncrement(&unmarkedSkinned); return 0; }
    // This draw's mean TL luminance (the game's own lighting of the part).
    static thread_local std::vector<unsigned char> tlCopy;
    tlCopy.resize(size_t(n) * 32);
    const bool bulkOk = SafeCopy(tlCopy.data(), tl, tlCopy.size());
    double s = 0; DWORD k = 0;
    const DWORD step = n > 256 ? n / 128 : 1;
    for (DWORD i = 0; i < n; i += step) {
        unsigned char c[4];
        if (bulkOk) memcpy(c, tlCopy.data() + size_t(i) * 32 + 16, 4);
        else if (!SafeCopy(c, tl + size_t(i) * 32 + 16, 4)) continue;
        s += (0.2126 * c[2] + 0.7152 * c[1] + 0.0722 * c[0]) / 255.0; ++k;
    }
    if (!k) return 0;
    Fig& f = figs[object];
    if (f.frame != Frames) {
        if (f.n > 0) { const float mean = float(f.sum / f.n); f.lastMean = mean; f.smooth = f.smooth < 0.f ? mean : f.smooth + 0.15f * (mean - f.smooth); }
        f.sum = 0; f.n = 0; f.frame = Frames;
    }
    f.sum += s / k * n; f.n += n; f.seen = Frames;
    const float level = f.smooth >= 0.f ? f.smooth : float(s / k);
    const bool old = AltNow();
    const float target = 32.f * (old ? 1.f : gain) * (old || tlPower == 1.f ? level : std::pow((std::max)(level, 0.f), tlPower)) * night;
    if (std::abs(target - float(f.mark)) > 0.75f || f.mark == 0) f.mark = int(std::lround((std::min)(255.f, (std::max)(0.f, target))));
    if (f.mark <= 0) return 0;
    InterlockedIncrement(&marked);
    if (logOn && LogFile && (LogThisFrame(Frames) || ((Frames % 300) == 0 && InterlockedIncrement(&logged) < 4000))) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"figure-light\",\"frame\":%ld,\"object\":\"%08lx\",\"verts\":%lu,\"tl_lum\":%.3f,\"smooth\":%.3f,\"night\":%.3f,\"mark\":%d,\"marked\":%ld,\"unmarked_skinned\":%ld}\n",
            Frames, object, n, s / k, level, night, f.mark, marked, unmarkedSkinned);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
    return 0xFFFEFB00u | DWORD(f.mark);
}
// [objects] figure_box_log=M:R (diagnostic, 26 Nov 2026): in camera frames F with F % M within 1 of R, one line per skinned draw
// of a living thing: its screen box (unclipped TL vertices) and the game's mean TL colour, so shots of moving figures can be
// measured inside the figure's own box. 0 = off.
static LONG boxMod = 0, boxRem = 0;
static void LogBox(DWORD object, int kind, const unsigned char* tl, DWORD n) {
    if (!boxMod || !object || !LogFile) return;
    const LONG camera = bw_capture::CameraFrameNow();
    const LONG r = camera % boxMod;
    if (r < boxRem - 1 || r > boxRem + 1) return;
    Rebuild();
    if (livingObjects.find(object) == livingObjects.end()) return;
    float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f}; double c[3] = {}; DWORD k = 0, seen = 0;
    for (DWORD i = 0; i < n; ++i) {
        float v[4]; unsigned char col[4]; DWORD code = 1;
        if (!SafeCopy(v, tl + size_t(i) * 32, 16) || !SafeCopy(col, tl + size_t(i) * 32 + 16, 4)) continue;
        c[0] += col[2]; c[1] += col[1]; c[2] += col[0]; ++k;
        if (!SafeCopy(&code, reinterpret_cast<const void*>(0x00e3b5e0 + 4 * i), 4) || code) continue;
        lo[0] = (std::min)(lo[0], v[0]); lo[1] = (std::min)(lo[1], v[1]); hi[0] = (std::max)(hi[0], v[0]); hi[1] = (std::max)(hi[1], v[1]); ++seen;
    }
    if (!k) return;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"figure-box\",\"camera\":%ld,\"object\":\"%08lx\",\"kind\":%d,\"verts\":%lu,\"seen\":%lu,\"box\":[%.1f,%.1f,%.1f,%.1f],\"tl\":[%.1f,%.1f,%.1f],\"game_colour\":%d}\n",
        camera, object, kind, n, seen, lo[0], lo[1], hi[0], hi[1], c[0] / k, c[1] / k, c[2] / k, BWTourGameColour ? 1 : 0);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
struct Scope {
    IDirect3DDevice7* d = nullptr; DWORD previous = 0;
    void Set(IDirect3DDevice7* device, DWORD mark) {
        if (!mark || FAILED(device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &previous))) return;
        if (SUCCEEDED(device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, mark))) d = device;
    }
    ~Scope() { if (d) d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, previous); }
};
static void Configure(const wchar_t* configuration) {
    on = GetPrivateProfileIntW(L"objects", L"figure_light", 0, configuration) != 0;
    logOn = GetPrivateProfileIntW(L"objects", L"figure_light_log", 0, configuration);
    wchar_t t[256] = {};
    GetPrivateProfileStringW(L"objects", L"figure_light_gain", L"1", t, 64, configuration); gain = float(_wtof(t));
    GetPrivateProfileStringW(L"objects", L"figure_light_power", L"1", t, 64, configuration); power = float(_wtof(t));
    if (!(gain >= 0.f)) gain = 1.f;
    if (!(power > 0.f)) power = 1.f;
    GetPrivateProfileStringW(L"objects", L"figure_light_tl_power", L"1", t, 64, configuration); tlPower = float(_wtof(t));
    if (!(tlPower > 0.f)) tlPower = 1.f;
    {
        wchar_t a[512] = {};
        GetPrivateProfileStringW(L"objects", L"figure_light_alt", L"", a, 512, configuration);
        altCount = 0;
        for (wchar_t* q = a; *q && altCount < 16;) {
            wchar_t* e = nullptr; const long x = wcstol(q, &e, 10);
            if (e == q || *e != L'-') break;
            const long y = wcstol(e + 1, &e, 10);
            altFrom[altCount] = x; altTo[altCount] = y; ++altCount;
            q = e; while (*q == L',' || *q == L' ') ++q;
        }
    }
    GetPrivateProfileStringW(L"objects", L"figure_box_log", L"", t, 64, configuration);
    boxMod = 0; boxRem = 0;
    if (t[0]) { wchar_t* e = nullptr; boxMod = wcstol(t, &e, 10); if (e && *e == L':') boxRem = wcstol(e + 1, nullptr, 10); if (boxMod < 0) boxMod = 0; }
    GetPrivateProfileStringW(L"objects", L"figure_classes", L"Living,Creature,Villager,Animal", t, 256, configuration);
    classes.clear();
    std::string cur;
    for (const wchar_t* p = t;; ++p) {
        if (*p == L',' || *p == 0) { if (!cur.empty()) classes.push_back(cur); cur.clear(); if (!*p) break; }
        else if (*p != L' ') cur.push_back(char(*p));
    }
    livingByVtable.clear();
}
} // namespace figure_light
static void Configure(const wchar_t* configuration) {
    figure_light::Configure(configuration);
    enabled = GetPrivateProfileIntW(L"objects", L"whole", 0, configuration) != 0;
    normals = GetPrivateProfileIntW(L"objects", L"normals", 0, configuration) != 0;
    groundOffsets = GetPrivateProfileIntW(L"objects", L"ground_offsets", 1, configuration) != 0;
    skinnedWhole = GetPrivateProfileIntW(L"objects", L"skinned", 0, configuration) != 0;
    skinnedRigid = GetPrivateProfileIntW(L"objects", L"skinned_rigid", 0, configuration) != 0;
    skinnedNormals = GetPrivateProfileIntW(L"objects", L"skinned_normals", 0, configuration) != 0;
    skinnedCreaseCos = std::cos(float(GetPrivateProfileIntW(L"objects", L"skinned_crease", 60, configuration)) * 3.14159265f / 180.f);
    groundLift = GetPrivateProfileIntW(L"objects", L"ground_lift", 0, configuration) != 0;
    heightLogEvery = GetPrivateProfileIntW(L"objects", L"height_log", 0, configuration);
    skinnedOpaque = GetPrivateProfileIntW(L"objects", L"skinned_opaque", 0, configuration) != 0;
    skinnedSmooth = GetPrivateProfileIntW(L"objects", L"skinned_smooth", 0, configuration) != 0;
    {
        const int d = int(GetPrivateProfileIntW(L"objects", L"skinned_smooth_crease", 0, configuration));
        skinnedSmoothCreaseCos = d > 0 && d < 180 ? std::cos(float(d) * 3.14159265f / 180.f) : 2.f;
    }
    skinnedTlUv = GetPrivateProfileIntW(L"objects", L"skinned_tl_uv", 0, configuration) != 0;
    hand = GetPrivateProfileIntW(L"objects", L"hand", 0, configuration) != 0;
    {
        wchar_t list[128] = {};
        GetPrivateProfileStringW(L"objects", L"extra_parents", L"", list, 128, configuration);
        extraParentCount = 0;
        for (wchar_t* q = list; *q && extraParentCount < 8;) {
            wchar_t* end = nullptr;
            const unsigned long v = wcstoul(q, &end, 16);
            if (end == q) { ++q; continue; }
            if (v) extraParents[extraParentCount++] = DWORD(v);
            q = end;
        }
    }
    skinnedMirror = GetPrivateProfileIntW(L"objects", L"skinned_mirror", 0, configuration) != 0;
    handFade = GetPrivateProfileIntW(L"objects", L"hand_fade", 0, configuration) != 0;
    handOpaque = GetPrivateProfileIntW(L"objects", L"hand_opaque", 0, configuration) != 0;
    handWristFade = GetPrivateProfileIntW(L"objects", L"hand_wrist_fade", 0, configuration) != 0;
    handShadowMark = GetPrivateProfileIntW(L"objects", L"hand_shadow_mark", 0, configuration) != 0;
    {
        wchar_t t[256] = {};
        GetPrivateProfileStringW(L"objects", L"hand_wrist_fade_alt", L"", t, 256, configuration);
        wristAltCount = 0;
        for (wchar_t* p = t; *p && wristAltCount < 8;) {
            wchar_t* e = nullptr;
            const long a = wcstol(p, &e, 10);
            if (e == p) { ++p; continue; }
            if (*e != L'-') { p = e; continue; }
            const long b = wcstol(e + 1, &e, 10);
            wristAltFrom[wristAltCount] = a; wristAltTo[wristAltCount] = b; ++wristAltCount;
            p = e;
        }
    }
    {
        wchar_t t[64] = {};
        GetPrivateProfileStringW(L"objects", L"hand_clear_test", L"", t, 64, configuration);
        wchar_t* e = nullptr;
        const long a = wcstol(t, &e, 10);
        if (e != t && *e == L'-') { const long b = wcstol(e + 1, &e, 10); if (*e == L':') { handTestFrom = a; handTestTo = b; handTestClear = float(_wtof(e + 1)); } }
    }
    {
        wchar_t t[32] = {};
        GetPrivateProfileStringW(L"objects", L"hand_clear", L"0", t, 32, configuration);
        handClear = float(_wtof(t));
    }
    skinnedRootSpace = GetPrivateProfileIntW(L"objects", L"skinned_root_space", 0, configuration) != 0;
    skinnedOpaqueNeutral = GetPrivateProfileIntW(L"objects", L"skinned_opaque_neutral", 0, configuration) != 0;
    neutralOpaqueOnly = GetPrivateProfileIntW(L"objects", L"neutral_opaque_only", 0, configuration) != 0;
    neutralBlended = GetPrivateProfileIntW(L"objects", L"neutral_blended", 0, configuration) != 0;
    forestSplit = GetPrivateProfileIntW(L"objects", L"forest_split", 0, configuration) != 0;
    billboardStatic = GetPrivateProfileIntW(L"objects", L"billboard_static", 0, configuration) != 0;
    eyesWhole = GetPrivateProfileIntW(L"objects", L"eyes_whole", 0, configuration) != 0;
    eyesAlternate = LONG(GetPrivateProfileIntW(L"objects", L"eyes_alternate", 0, configuration));
    softwareWhole = GetPrivateProfileIntW(L"objects", L"software_whole", 0, configuration) != 0;
    {
        wchar_t t[64] = {};
        GetPrivateProfileStringW(L"objects", L"software_log", L"", t, 64, configuration);
        wchar_t* e = nullptr;
        const long a = wcstol(t, &e, 10);
        if (e != t && *e == L'-') { softwareLogFrom = a; softwareLogTo = wcstol(e + 1, nullptr, 10); }
    }
    {
        wchar_t t[1024] = {};
        GetPrivateProfileStringW(L"objects", L"phial_potion_key", L"", t, 1024, configuration);
        phial_key::rules.clear();
        for (wchar_t* q = t; *q;) {
            while (*q == L',' || *q == L' ') ++q;
            if (!*q) break;
            wchar_t* e = nullptr;
            const unsigned long long card = _wcstoui64(q, &e, 16);
            if (e == q || *e != L':') break;
            q = e + 1;
            const unsigned long salt = wcstoul(q, &e, 10);
            if (e == q) break;
            if (card && salt) phial_key::rules.push_back({card, DWORD(salt)});
            q = e;
        }
        wchar_t r[64] = {};
        GetPrivateProfileStringW(L"objects", L"phial_potion_log", L"", r, 64, configuration);
        wchar_t* e0 = nullptr;
        const long a = wcstol(r, &e0, 10);
        if (e0 != r && *e0 == L'-') { phial_key::logFrom = a; phial_key::logTo = wcstol(e0 + 1, nullptr, 10); }
    }
    objectTint = int(GetPrivateProfileIntW(L"objects", L"object_tint", 0, configuration)) & 3;
    objectTintAlternate = LONG(GetPrivateProfileIntW(L"objects", L"object_tint_alternate", 0, configuration));
    {
        wchar_t t[64] = {};
        GetPrivateProfileStringW(L"objects", L"object_tint_log", L"", t, 64, configuration);
        wchar_t* e = nullptr;
        const long a = wcstol(t, &e, 10);
        if (e != t && *e == L'-') { objectTintLogFrom = a; objectTintLogTo = wcstol(e + 1, nullptr, 10); }
        GetPrivateProfileStringW(L"objects", L"object_tint_hue", L"0.9", t, 64, configuration);
        objectTintHue = float(_wtof(t));
    buildingChar = GetPrivateProfileIntW(L"objects", L"building_char", 0, configuration) != 0;
    GetPrivateProfileStringW(L"objects", L"building_char_threshold", L"", t, 32, configuration); if (t[0]) buildingCharThreshold = (std::max)(0.2f, (std::min)(0.95f, float(_wtof(t))));
    }
    reflectWhole = GetPrivateProfileIntW(L"objects", L"reflect_whole", 0, configuration) != 0;
    reflectKeys = GetPrivateProfileIntW(L"objects", L"reflect_keys", 0, configuration) != 0;    {
        wchar_t t[256] = {};
        GetPrivateProfileStringW(L"objects", L"reflect_whole_max", L"30", t, 32, configuration);
        reflectWholeMax = float(_wtof(t));
        GetPrivateProfileStringW(L"objects", L"reflect_whole_alt", L"", t, 256, configuration);
        reflectAltCount = 0;
        for (wchar_t* p = t; *p && reflectAltCount < 8;) {
            wchar_t* e = nullptr;
            const long a = wcstol(p, &e, 10);
            if (e == p) { ++p; continue; }
            if (*e != L'-') { p = e; continue; }
            const long b = wcstol(e + 1, &e, 10);
            reflectAltFrom[reflectAltCount] = a; reflectAltTo[reflectAltCount] = b; ++reflectAltCount;
            p = e;
        }
    }
    roomWhole = int(GetPrivateProfileIntW(L"interior", L"room_whole", 0, configuration));   // [interior] room_whole (see roomWhole)
    roomMirror = GetPrivateProfileIntW(L"interior", L"room_whole_mirror", 1, configuration) != 0;
    {
        wchar_t t[256] = {};
        GetPrivateProfileStringW(L"interior", L"room_whole_alt", L"", t, 256, configuration);
        roomAltCount = 0;
        for (wchar_t* p = t; *p && roomAltCount < 8;) {
            wchar_t* e = nullptr;
            const long a = wcstol(p, &e, 10);
            if (e == p) { ++p; continue; }
            if (*e != L'-') { p = e; continue; }
            const long b = wcstol(e + 1, &e, 10);
            roomAltFrom[roomAltCount] = a; roomAltTo[roomAltCount] = b; ++roomAltCount;
            p = e;
        }
    }
    {
        wchar_t t[64] = {};
        GetPrivateProfileStringW(L"objects", L"eyes_log", L"", t, 64, configuration);
        wchar_t* e = nullptr;
        const long a = wcstol(t, &e, 10);
        if (e != t && *e == L'-') { eyesLogFrom = a; eyesLogTo = wcstol(e + 1, nullptr, 10); }
    }
    skinned_replace::Configure(configuration);
    temple_exterior::Configure(configuration);
    groundFit = int(GetPrivateProfileIntW(L"objects", L"ground_fit", 0, configuration));
    wheatSlopeFit = GetPrivateProfileIntW(L"objects", L"wheat_slope_fit", 0, configuration) == 1;
    groundPieces = GetPrivateProfileIntW(L"objects", L"ground_pieces", 0, configuration) != 0;
    {
        wchar_t t[256] = {};
        GetPrivateProfileStringW(L"objects", L"ground_pieces_off", L"", t, 256, configuration);
        piecesOffCount = 0;
        for (wchar_t* q = t; *q && piecesOffCount < 8;) {
            wchar_t* e = nullptr; const long a = wcstol(q, &e, 10);
            if (e == q || *e != L'-') break;
            const long b = wcstol(e + 1, &e, 10);
            piecesOffFrom[piecesOffCount] = a; piecesOffTo[piecesOffCount] = b; ++piecesOffCount;
            q = e; while (*q == L',' || *q == L' ') ++q;
        }
    }
    groundRewritten = int(GetPrivateProfileIntW(L"objects", L"ground_rewritten", 0, configuration));
    groundRewrittenSmooth = (std::min)(3, int(GetPrivateProfileIntW(L"objects", L"ground_rewritten_smooth", 0, configuration)));
    groundRewrittenLog = GetPrivateProfileIntW(L"objects", L"ground_rewritten_log", 0, configuration) != 0;
    {
        wchar_t t[1024] = {};
        GetPrivateProfileStringW(L"objects", L"ground_rewritten_alt", L"", t, 1024, configuration);
        rewrittenAltCount = 0;
        for (wchar_t* q = t; *q && rewrittenAltCount < 32;) {
            wchar_t* e = nullptr; const long a = wcstol(q, &e, 10);
            if (e == q || *e != L'-') break;
            const long b = wcstol(e + 1, &e, 10);
            rewrittenAltFrom[rewrittenAltCount] = a; rewrittenAltTo[rewrittenAltCount] = b; ++rewrittenAltCount;
            q = e; while (*q == L',' || *q == L' ') ++q;
        }
    }
    uvRewritten = GetPrivateProfileIntW(L"objects", L"uv_rewritten", 0, configuration) != 0;
    {
        wchar_t t[512] = {};
        GetPrivateProfileStringW(L"objects", L"uv_rewritten_alt", L"", t, 512, configuration);
        uvRewrittenAltCount = 0;
        for (wchar_t* q = t; *q && uvRewrittenAltCount < 16;) {
            wchar_t* e = nullptr; const long a = wcstol(q, &e, 10);
            if (e == q || *e != L'-') break;
            const long b = wcstol(e + 1, &e, 10);
            uvRewrittenAltFrom[uvRewrittenAltCount] = a; uvRewrittenAltTo[uvRewrittenAltCount] = b; ++uvRewrittenAltCount;
            q = e; while (*q == L',' || *q == L' ') ++q;
        }
    }
    keyLog = GetPrivateProfileIntW(L"objects", L"key_log", 0, configuration) != 0;
    keyTexcoords = (std::max)(0, (std::min)(2, int(GetPrivateProfileIntW(L"objects", L"key_texcoords", 0, configuration))));
    keySplitLog = GetPrivateProfileIntW(L"objects", L"key_split_log", 0, configuration) != 0;
    keySplitFrom = LONG(GetPrivateProfileIntW(L"objects", L"key_split_from", 0, configuration));
    {
        wchar_t t[4096] = {};
        GetPrivateProfileStringW(L"objects", L"key_split", L"", t, 4096, configuration);
        keySplit.clear();
        for (wchar_t* q = t; *q;) {
            while (*q == L',' || *q == L' ') ++q;
            if (!*q) break;
            wchar_t* e = nullptr;
            const unsigned long long k = _wcstoui64(q, &e, 16);
            if (e == q) break;
            keySplit.insert(k);
            q = e;
        }
    }
    GetPrivateProfileStringW(L"objects", L"ground_mods", L"", groundModsDir, MAX_PATH, configuration);
    if (!groundModsDir[0] && GetModuleFileNameW(nullptr, groundModsDir, MAX_PATH)) {
        wchar_t* slash = wcsrchr(groundModsDir, L'\\');
        if (slash) wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - groundModsDir), L"rtx-remix\\mods"); else groundModsDir[0] = 0;
    }
    {
        wchar_t t[256] = {};
        GetPrivateProfileStringW(L"objects", L"ground_fit_alt", L"", t, 256, configuration);
        groundAltCount = 0;
        for (wchar_t* p = t; *p && groundAltCount < 8;) {
            wchar_t* e = nullptr;
            const long a = wcstol(p, &e, 10);
            if (e == p) { ++p; continue; }
            if (*e != L'-') { p = e; continue; }
            const long b = wcstol(e + 1, &e, 10);
            int mode = 0;
            if (*e == L':') mode = int(wcstol(e + 1, &e, 10));
            groundAltFrom[groundAltCount] = a; groundAltTo[groundAltCount] = b; groundAltMode[groundAltCount] = mode; ++groundAltCount;
            p = e;
        }
        GetPrivateProfileStringW(L"objects", L"key_watch", L"", t, 256, configuration);
        keyWatchOn = t[0] && swscanf_s(t, L"%f,%f,%f", &keyWatch[0], &keyWatch[1], &keyWatch[2]) == 3;
        GetPrivateProfileStringW(L"objects", L"key_watch_frames", L"", t, 256, configuration);
        wchar_t* e = nullptr;
        const long a = wcstol(t, &e, 10);
        if (e != t && *e == L'-') { keyWatchFrom = a; keyWatchTo = wcstol(e + 1, nullptr, 10); }
    }
    {
        wchar_t colourText[16] = {};
        GetPrivateProfileStringW(L"objects", L"neutral_colour", L"", colourText, 16, configuration);
        neutral = colourText[0] != 0;
        if (neutral) neutralColour = DWORD(wcstoul(colourText, nullptr, 16)) & 0xffffffu;
    }
    siteGhost = int(GetPrivateProfileIntW(L"objects", L"site_ghost", 0, configuration));
    siteGhostFrom = LONG(GetPrivateProfileIntW(L"objects", L"site_ghost_from", 0, configuration));
    {
        wchar_t t[64] = {};
        GetPrivateProfileStringW(L"objects", L"site_ghost_log", L"", t, 64, configuration);
        wchar_t* e = nullptr;
        const long a = wcstol(t, &e, 10);
        if (e != t && *e == L'-') { siteGhostLogFrom = a; siteGhostLogTo = wcstol(e + 1, nullptr, 10); }
    }
    wchar_t text[128] = {};
    GetPrivateProfileStringW(L"objects", L"log_frames", L"", text, 128, configuration);
    logFrameCount = 0;
    for (wchar_t* p = text; *p && logFrameCount < 8;) {
        wchar_t* end = nullptr;
        const long v = wcstol(p, &end, 10);
        if (end == p) { ++p; continue; }
        if (v > 0) logFrames[logFrameCount++] = v;
        p = end;
    }
}
// Is this DIP (return 0x82F919) one of the four primitive renderers'? Their
// dispatcher call returns (at +0x30 from the DIP return slot): 0x8573E8
// (0x856D40, unlit) and 0x84C3A1 (0x84BA90, vertex-lit), reached through the
// submesh loop 0x80D910; 0x85BEF7 (0x85BA30, unlit) and 0x85B23D (0x85AB10,
// vertex-lit), reached through 0x80E4F0 (the game picks that loop for objects
// at a distance and for the sky objects). Mist billboards are left alone.
// 0x859D85 (0x859530, from the submesh loop 0x87FB60) is the same with a
// per-vertex ground offset added to the model vertex before the transform
// (buildings fitted to the terrain): xyz floats (stride 12) when the object's
// vtable+0x1B0 says so, else y only (stride 4), read from [0xF05180], which
// the loop advances past this primitive's offsets before the draw.
static int Recognise(void* caller, const void* returnSlot, int knownIsMist = -1) {
    extraRoute = false;
    envRoute = false;
    if (enabled && caller == reinterpret_cast<void*>(0x0082a8d9) && interior::Inside()) {
        DWORD a = 0, b = 0;
        StackReadDword(returnSlot, 0x64u, a);
        StackReadDword(returnSlot, 0x68u, b);
        // [interior] room_whole: the room renderer's passes (see roomWhole).
        if (a == 0x00858765u) {
            if (!RoomWholeNow()) return 0;
            DWORD pass = 0;
            StackReadDword(returnSlot, 0x34u, pass);
            reflectPass = pass == 0x0082f9b3u ? 10 : 11;
            return 5;
        }
        // [objects] reflect_whole: the environment-mapped renderer's passes indoors (the statue; see reflectWhole).
        if (!ReflectWholeNow()) return 0;
        reflectPass = a == 0x00853a31u ? 1 : b == 0x00853a31u ? 2 : 0;
        return reflectPass ? 4 : 0;
    }
    if (eyesWhole && enabled && caller == reinterpret_cast<void*>(0x0082a8d9) && !interior::Inside()) {
        // [objects] eyes_whole: either pass of the environment-mapped renderer 0x852C40 (see eyesWhole).
        DWORD a = 0, b = 0;
        StackReadDword(returnSlot, 0x64u, a);
        StackReadDword(returnSlot, 0x68u, b);
        if (eyesAlternate > 0 && (bw_capture::CameraFrameNow() / eyesAlternate) % 2 == 1) return 0;
        const int kind = a == 0x00853a31u || b == 0x00853a31u ? 4 : 0;
        if (SoftwareLogNow()) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"software-recognise\",\"frame\":%ld,\"caller\":\"82a8d9\",\"kind\":%d,\"p64\":\"%08lx\",\"p68\":\"%08lx\"}\n", Frames, kind, a, b);
            ReleaseSRWLockExclusive(&LogLock);
        }
        return kind;
    }
    if (!enabled || caller != reinterpret_cast<void*>(0x0082f919)) return 0;
    DWORD parent = 0;
    if (!StackReadDword(returnSlot, 0x30u, parent)) return 0;
    watchParent = parent;   // [objects] key_watch: which renderer an old-path draw came from
    extraRoute = false;
    if (parent == 0x00859d85u) return 2;
    if (parent == 0x0084c9edu) return hand ? 3 : 0;   // [objects] hand: the Hand's renderer 0x84C3C0
    if (parent == 0x0084ce0bu) return softwareWhole ? 6 : 0;   // [objects] software_whole: the shine pass 0x84CE0B (DrawShine)
    bool extra = false;
    for (int i = 0; i < extraParentCount; ++i) extra = extra || parent == extraParents[i];
    extraRoute = extra;
    if (!extra && parent != 0x008573e8u && parent != 0x0084c3a1u && parent != 0x0085bef7u && parent != 0x0085b23du) return 0;
    if (parent == 0x0084c3a1u && (softwareWhole || softwareLogTo >= softwareLogFrom)) {
        DWORD env = 0;   // 0x84BA90 called from the environment-mapped renderer 0x852C40 (see softwareWhole)
        envRoute = StackReadDword(returnSlot, 0xc0u, env) && env == 0x00852c7fu;
        if (SoftwareLogNow()) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"software-recognise\",\"frame\":%ld,\"caller\":\"82f919\",\"pc0\":\"%08lx\",\"env\":%d}\n", Frames, env, envRoute ? 1 : 0);
            ReleaseSRWLockExclusive(&LogLock);
        }
    }
    const bool mist = knownIsMist >= 0 ? (knownIsMist != 0) : sky_time::IsMist(caller, returnSlot);
    return mist ? 0 : 1;
}
static std::uint64_t Fnv(std::uint64_t h, const void* data, size_t bytes) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < bytes; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
static bool Refuse(const char* reason) {
    lastRefusal = reason;
    InterlockedIncrement(&refused);
    LogConversionRefusal(reason);
    if (DumpNow && LogFile) {   // 27 Nov 2026 (miracles r2): which object draw went to the old path, and why (dump frames only)
        DWORD prim = 0, object = 0, counts[4] = {};
        SafeCopy(&prim, reinterpret_cast<const void*>(0x00f0517c), 4);
        SafeCopy(&object, reinterpret_cast<const void*>(0x00ea1ae8), 4);
        if (prim) SafeCopy(counts, reinterpret_cast<const void*>(static_cast<uintptr_t>(prim) + 0x10), 16);
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"objects-refused\",\"frame\":%ld,\"seq\":%ld,\"reason\":\"%s\",\"prim\":\"%08lx\",\"object\":\"%08lx\",\"verts\":%lu,\"tris\":%lu}\n",
            Frames, DumpSequence, reason, prim, object, counts[0] & 0xffffu, counts[2]);
        ReleaseSRWLockExclusive(&LogLock);
    }
    return false;
}
struct Primitive {
    DWORD address = 0, submesh = 0, submeshFlags = 0, matrixAddress = 0;
    unsigned char header[0x28] = {};
    DWORD vertexCount = 0, vertexAddress = 0, triangleCount = 0, triangleAddress = 0;
    bool twoSided = false;
};
// Welded topology of a primitive (static: cached by primitive address and checked
// against a digest of its triangles and model positions).
struct Topology {
    DWORD vertices = 0, triangles = 0;
    std::uint64_t digest = 0;
    std::vector<int> groupOf;                    // vertex -> group of vertices at one model position
    std::vector<int> groupStart, groupMembers;   // CSR: members of each group
    std::vector<int> incStart, incFace;          // CSR: faces*3+corner at each vertex
    std::vector<float> rigidNormals;             // model-space normals of a rigid part
    // 23 Nov 2026 (cost): corner angles kept from the first smoothing of this topology (acos per corner
    // every frame was a large part of ~50 us per skinned part), and the PN edge table built once.
    std::vector<float> cornerAngles;
    std::vector<int> edgeOfCorner;                 // tris.size(): edge of corner k -> k+1
    std::vector<WORD> edgeLo, edgeHi;
    std::vector<unsigned char> edgeHard;           // [objects] skinned_smooth_crease: per edge, faces meet sharper than D
};
static std::unordered_map<DWORD, Topology> topologies;
static Topology* TopologyFor(DWORD address, const unsigned char* model, const std::vector<WORD>& tris, DWORD vertexCount) {
    std::uint64_t h = Fnv(1469598103934665603ull, tris.data(), tris.size() * 2);
    static thread_local std::vector<unsigned char> block;   // one guarded copy instead of one per vertex (23 Nov 2026)
    block.resize(size_t(vertexCount) * 32);
    if (!SafeCopy(block.data(), model, block.size())) return nullptr;
    for (DWORD i = 0; i < vertexCount; ++i) h = Fnv(h, block.data() + size_t(i) * 32, 12);
    Topology& t = topologies[address];
    if (t.digest == h && t.vertices == vertexCount && t.triangles == tris.size() / 3) return &t;
    t = Topology();
    t.vertices = vertexCount; t.triangles = DWORD(tris.size() / 3); t.digest = h;
    std::vector<std::array<std::uint32_t, 3>> key(vertexCount);
    for (DWORD i = 0; i < vertexCount; ++i) SafeCopy(key[i].data(), model + size_t(i) * 32, 12);
    std::vector<int> order(vertexCount);
    for (DWORD i = 0; i < vertexCount; ++i) order[i] = int(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return key[a] < key[b]; });
    t.groupOf.assign(vertexCount, 0);
    int groups = 0;
    for (DWORD k = 0; k < vertexCount; ++k) {
        if (k == 0 || key[order[k]] != key[order[k - 1]]) { t.groupStart.push_back(int(k)); ++groups; }
        t.groupOf[order[k]] = groups - 1;
        t.groupMembers.push_back(order[k]);
    }
    t.groupStart.push_back(int(vertexCount));
    t.incStart.assign(size_t(vertexCount) + 1, 0);
    for (WORD v : tris) ++t.incStart[size_t(v) + 1];
    for (DWORD i = 0; i < vertexCount; ++i) t.incStart[i + 1] += t.incStart[i];
    t.incFace.assign(tris.size(), 0);
    std::vector<int> fill(t.incStart.begin(), t.incStart.end() - 1);
    for (size_t k = 0; k < tris.size(); ++k) t.incFace[size_t(fill[tris[k]]++)] = int(k);
    return &t;
}
// Smooth normals of positions (stride bytes apart) into normalsOut (3 floats per vertex).
static void SmoothNormals(Topology& t, const std::vector<WORD>& tris, const unsigned char* positions, size_t stride, float* normalsOut) {
    const size_t faces = tris.size() / 3;
    static thread_local std::vector<float> fn, angle, own;
    fn.assign(faces * 3, 0.f); own.assign(size_t(t.vertices) * 3, 0.f);
    const bool haveAngles = t.cornerAngles.size() == faces * 3;
    if (haveAngles) angle = t.cornerAngles; else angle.assign(faces * 3, 0.f);
    auto P = [&](WORD v) { return reinterpret_cast<const float*>(positions + size_t(v) * stride); };
    for (size_t f = 0; f < faces; ++f) {
        const float* a = P(tris[f * 3]); const float* b = P(tris[f * 3 + 1]); const float* c = P(tris[f * 3 + 2]);
        const float e0[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e1[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        float n[3] = {e0[1] * e1[2] - e0[2] * e1[1], e0[2] * e1[0] - e0[0] * e1[2], e0[0] * e1[1] - e0[1] * e1[0]};
        const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (!(len > 1e-12f)) continue;
        for (int k = 0; k < 3; ++k) fn[f * 3 + k] = n[k] / len;
        const float* p[3] = {a, b, c};
        if (haveAngles) {
            for (int k = 0; k < 3; ++k) { const WORD v = tris[f * 3 + k]; for (int j = 0; j < 3; ++j) own[size_t(v) * 3 + j] += angle[f * 3 + k] * fn[f * 3 + j]; }
            continue;
        }
        for (int k = 0; k < 3; ++k) {
            const float* o = p[k]; const float* u = p[(k + 1) % 3]; const float* w = p[(k + 2) % 3];
            float d0[3] = {u[0] - o[0], u[1] - o[1], u[2] - o[2]}, d1[3] = {w[0] - o[0], w[1] - o[1], w[2] - o[2]};
            const float l0 = std::sqrt(d0[0] * d0[0] + d0[1] * d0[1] + d0[2] * d0[2]), l1 = std::sqrt(d1[0] * d1[0] + d1[1] * d1[1] + d1[2] * d1[2]);
            if (!(l0 > 0) || !(l1 > 0)) continue;
            const float c0 = (std::max)(-1.f, (std::min)(1.f, (d0[0] * d1[0] + d0[1] * d1[1] + d0[2] * d1[2]) / (l0 * l1)));
            angle[f * 3 + k] = std::acos(c0);
            const WORD v = tris[f * 3 + k];
            for (int j = 0; j < 3; ++j) own[size_t(v) * 3 + j] += angle[f * 3 + k] * fn[f * 3 + j];
        }
    }
    if (!haveAngles) t.cornerAngles = angle;
    for (DWORD v = 0; v < t.vertices; ++v) {
        float o[3] = {own[size_t(v) * 3], own[size_t(v) * 3 + 1], own[size_t(v) * 3 + 2]};
        const float ol = std::sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
        float* out = normalsOut + size_t(v) * 3;
        if (!(ol > 1e-12f)) { out[0] = 0; out[1] = 1; out[2] = 0; continue; }
        for (int j = 0; j < 3; ++j) o[j] /= ol;
        float sum[3] = {0, 0, 0};
        const int g = t.groupOf[v];
        for (int m = t.groupStart[g]; m < t.groupStart[size_t(g) + 1]; ++m) {
            const int u = t.groupMembers[size_t(m)];
            for (int k = t.incStart[size_t(u)]; k < t.incStart[size_t(u) + 1]; ++k) {
                const int corner = t.incFace[size_t(k)];
                const size_t f = size_t(corner) / 3;
                const float* n = &fn[f * 3];
                if (n[0] * o[0] + n[1] * o[1] + n[2] * o[2] < skinnedCreaseCos) continue;
                for (int j = 0; j < 3; ++j) sum[j] += angle[size_t(corner)] * n[j];
            }
        }
        const float sl = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
        for (int j = 0; j < 3; ++j) out[j] = sl > 1e-12f ? sum[j] / sl : o[j];
    }
}
// One PN-triangle step over 40-byte vertices (xyz, normal, diffuse, specular, uv).
static void PnSubdivide(Topology& t, const std::vector<WORD>& tris, const std::vector<unsigned char>& in, DWORD vertexCount,
        std::vector<unsigned char>& outV, std::vector<WORD>& outT) {
    const size_t stride = 40;
    // Group-averaged normals (one per model position).
    static thread_local std::vector<float> gn;
    const size_t groups = t.groupStart.size() - 1;
    gn.assign(groups * 3, 0.f);
    for (DWORD v = 0; v < vertexCount; ++v) {
        const float* n = reinterpret_cast<const float*>(in.data() + v * stride + 12);
        for (int j = 0; j < 3; ++j) gn[size_t(t.groupOf[v]) * 3 + j] += n[j];
    }
    for (size_t g = 0; g < groups; ++g) {
        float* n = &gn[g * 3];
        const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (l > 1e-12f) for (int j = 0; j < 3; ++j) n[j] /= l;
    }
    outV.assign(in.begin(), in.begin() + size_t(vertexCount) * stride);
    outT.clear(); outT.reserve(tris.size() * 4);
    if (t.edgeOfCorner.size() != tris.size()) {
        std::unordered_map<DWORD, int> ids;
        t.edgeOfCorner.assign(tris.size(), 0); t.edgeLo.clear(); t.edgeHi.clear();
        for (size_t k = 0; k < tris.size(); ++k) {
            const WORD a = tris[k], b = tris[k - k % 3 + (k % 3 + 1) % 3];
            const DWORD key = a < b ? (DWORD(a) << 16 | b) : (DWORD(b) << 16 | a);
            auto it = ids.emplace(key, int(t.edgeLo.size())).first;
            if (it->second == int(t.edgeLo.size())) { t.edgeLo.push_back(a < b ? a : b); t.edgeHi.push_back(a < b ? b : a); }
            t.edgeOfCorner[k] = it->second;
        }
        t.edgeHard.clear();
    }
    const bool crease = skinnedSmoothCreaseCos <= 1.f;
    if (crease && t.edgeHard.size() != t.edgeLo.size()) {
        // Faces round each edge by model position (a hard edge splits its vertices); hard if two of them
        // meet sharper than the crease angle. Normals from the posed positions of the first draw.
        auto P = [&](WORD v) { return reinterpret_cast<const float*>(in.data() + size_t(v) * stride); };
        std::unordered_map<std::uint64_t, std::vector<int>> facesAt;
        std::vector<float> fn(tris.size(), 0.f);
        for (size_t f = 0; f + 2 < tris.size(); f += 3) {
            const float* a = P(tris[f]); const float* b = P(tris[f + 1]); const float* c = P(tris[f + 2]);
            const float e0[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e1[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            float n[3] = {e0[1] * e1[2] - e0[2] * e1[1], e0[2] * e1[0] - e0[0] * e1[2], e0[0] * e1[1] - e0[1] * e1[0]};
            const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (l > 1e-12f) for (int j = 0; j < 3; ++j) fn[f + j] = n[j] / l;
            for (int k = 0; k < 3; ++k) {
                const std::uint64_t g0 = std::uint64_t(t.groupOf[tris[f + k]]), g1 = std::uint64_t(t.groupOf[tris[f + (k + 1) % 3]]);
                facesAt[g0 < g1 ? (g0 << 32 | g1) : (g1 << 32 | g0)].push_back(int(f));
            }
        }
        t.edgeHard.assign(t.edgeLo.size(), 0);
        for (size_t e = 0; e < t.edgeLo.size(); ++e) {
            const std::uint64_t g0 = std::uint64_t(t.groupOf[t.edgeLo[e]]), g1 = std::uint64_t(t.groupOf[t.edgeHi[e]]);
            const auto it = facesAt.find(g0 < g1 ? (g0 << 32 | g1) : (g1 << 32 | g0));
            if (it == facesAt.end()) continue;
            const std::vector<int>& fs = it->second;
            for (size_t i = 0; i < fs.size() && !t.edgeHard[e]; ++i)
                for (size_t j = i + 1; j < fs.size(); ++j) {
                    const float* a = &fn[size_t(fs[i])]; const float* b = &fn[size_t(fs[j])];
                    if (a[0] * b[0] + a[1] * b[1] + a[2] * b[2] < skinnedSmoothCreaseCos) { t.edgeHard[e] = 1; break; }
                }
        }
    }
    auto mid = [&](WORD lo, WORD hi, bool hard) -> WORD {
        const unsigned char* A = in.data() + size_t(lo) * stride; const unsigned char* B = in.data() + size_t(hi) * stride;
        const float* p0 = reinterpret_cast<const float*>(A); const float* p1 = reinterpret_cast<const float*>(B);
        static const float zero[3] = {0.f, 0.f, 0.f};
        const float* n0 = hard ? zero : crease ? reinterpret_cast<const float*>(A + 12) : &gn[size_t(t.groupOf[lo]) * 3];
        const float* n1 = hard ? zero : crease ? reinterpret_cast<const float*>(B + 12) : &gn[size_t(t.groupOf[hi]) * 3];
        const float d[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]};
        const float w01 = d[0] * n0[0] + d[1] * n0[1] + d[2] * n0[2], w10 = -(d[0] * n1[0] + d[1] * n1[1] + d[2] * n1[2]);
        unsigned char v[40];
        float q[3], nn[3];
        for (int j = 0; j < 3; ++j) {
            const float b1 = (2 * p0[j] + p1[j] - w01 * n0[j]) / 3.f, b2 = (2 * p1[j] + p0[j] - w10 * n1[j]) / 3.f;
            q[j] = (p0[j] + 3 * b1 + 3 * b2 + p1[j]) / 8.f;
        }
        const float* m0 = reinterpret_cast<const float*>(A + 12); const float* m1 = reinterpret_cast<const float*>(B + 12);
        for (int j = 0; j < 3; ++j) nn[j] = m0[j] + m1[j];
        const float nl = std::sqrt(nn[0] * nn[0] + nn[1] * nn[1] + nn[2] * nn[2]);
        for (int j = 0; j < 3; ++j) nn[j] = nl > 1e-12f ? nn[j] / nl : m0[j];
        memcpy(v, q, 12); memcpy(v + 12, nn, 12);
        for (int k = 24; k < 32; ++k) v[k] = static_cast<unsigned char>((unsigned(A[k]) + unsigned(B[k]) + 1) / 2);
        float uv[2]; const float* u0 = reinterpret_cast<const float*>(A + 32); const float* u1 = reinterpret_cast<const float*>(B + 32);
        uv[0] = .5f * (u0[0] + u1[0]); uv[1] = .5f * (u0[1] + u1[1]);
        memcpy(v + 32, uv, 8);
        const WORD index = WORD(outV.size() / stride);
        outV.insert(outV.end(), v, v + 40);
        return index;
    };
    static thread_local std::vector<WORD> edgeVertex;
    edgeVertex.resize(t.edgeLo.size());
    for (size_t e = 0; e < t.edgeLo.size(); ++e) edgeVertex[e] = mid(t.edgeLo[e], t.edgeHi[e], crease && t.edgeHard[e] != 0);
    for (size_t f = 0; f + 2 < tris.size(); f += 3) {
        const WORD a = tris[f], b = tris[f + 1], c = tris[f + 2];
        const WORD ab = edgeVertex[size_t(t.edgeOfCorner[f])], bc = edgeVertex[size_t(t.edgeOfCorner[f + 1])], ca = edgeVertex[size_t(t.edgeOfCorner[f + 2])];
        outT.insert(outT.end(), {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca});
    }
}
// Submits primitive [0xF0517C] whole. Returns false to leave the draw to the old path.
static bool EyesLogNow() { return eyesLogTo >= eyesLogFrom && Frames >= eyesLogFrom && Frames <= eyesLogTo && LogFile; }
static bool RefuseEye(const char* reason) { InterlockedIncrement(&eyesRefused); return Refuse(reason); }
// [objects] reflect_keys: the Remix mesh key of a whole-submitted draw (positions xyz at stride bytes, index list).
// Geometry as dxvk-remix hashes it (tools/buildings/meshhash.c: used positions in ascending index order, chained XXH3; XXH3
// of the uint16 indices; descriptor chain of index count, vertex count, topology 3, index type 0; combined by XXH64), the
// texture as XXH3 of the stage-0 surface's top level (tight rows), key = geometry XOR texture.
struct ReflectKey { DWORD prim = 0; int pass = 0; DWORD verts = 0, tris = 0, texture = 0; std::uint64_t geo = 0, tex = 0, key = 0; LONG draws = 0, changes = 0, first = 0, last = 0; };
static std::vector<ReflectKey> reflectKeyTable;
static std::uint64_t GeometryHash(const unsigned char* positions, size_t stride, DWORD vertexCount, const std::vector<WORD>& tris) {
    static thread_local std::vector<unsigned char> used;
    used.assign(vertexCount, 0);
    for (WORD v : tris) if (v < vertexCount) used[v] = 1;
    XXH64_hash_t hp = 0;
    for (DWORD v = 0; v < vertexCount; ++v) if (used[v]) hp = XXH3_64bits_withSeed(positions + size_t(v) * stride, 12, hp);
    const XXH64_hash_t hi = XXH3_64bits(tris.data(), tris.size() * 2);
    const unsigned int icount = unsigned(tris.size()), vcount = vertexCount, topo = 3, itype = 0;
    XXH64_hash_t hd = XXH3_64bits_withSeed(&icount, 4, 0);
    hd = XXH3_64bits_withSeed(&vcount, 4, hd);
    hd = XXH3_64bits_withSeed(&topo, 4, hd);
    hd = XXH3_64bits_withSeed(&itype, 4, hd);
    XXH64_hash_t c = hp;
    c = XXH64(&hi, 8, c);
    c = XXH64(&hd, 8, c);
    return c;
}
static std::uint64_t TextureKey(IDirect3DDevice7* device) {
    IDirectDrawSurface7* s = nullptr;
    if (FAILED(device->GetTexture(0, &s)) || !s) return 0;
    std::uint64_t h = 0;
    DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
    if (SUCCEEDED(s->Lock(nullptr, &desc, DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, nullptr))) {
        const DWORD bits = desc.ddpfPixelFormat.dwRGBBitCount;
        if (!(desc.ddpfPixelFormat.dwFlags & DDPF_FOURCC) && (bits == 16 || bits == 32) && desc.lpSurface && desc.dwWidth && desc.dwHeight) {
            const size_t row = size_t(desc.dwWidth) * (bits / 8);
            static thread_local std::vector<unsigned char> texels;
            texels.resize(row * desc.dwHeight);
            for (DWORD y = 0; y < desc.dwHeight; ++y)
                memcpy(texels.data() + row * y, static_cast<const unsigned char*>(desc.lpSurface) + size_t(desc.lPitch) * y, row);
            h = XXH3_64bits(texels.data(), texels.size());
        }
        s->Unlock(nullptr);
    }
    s->Release();
    return h;
}
// [objects] key_texcoords: the index list sent for a primitive whose key is split (nullptr: not split). Cached per primitive
// and texture surface (the hashes are computed once). Same rule as tools/buildings/mesh_keys.py split_tris.
static const std::vector<WORD>* SplitIndices(IDirect3DDevice7* device, DWORD prim, const unsigned char* model, DWORD vertexCount, const std::vector<WORD>& tris) {
    if (!keyTexcoords || tris.empty() || (keyTexcoords == 1 && keySplit.empty())) return nullptr;
    IDirectDrawSurface7* s = nullptr;
    if (FAILED(device->GetTexture(0, &s))) s = nullptr;
    const std::uint64_t cacheKey = (std::uint64_t(prim) << 32) | std::uint64_t(reinterpret_cast<uintptr_t>(s));
    if (s) s->Release();
    struct Entry { DWORD verts = 0; size_t count = 0; bool split = false; std::vector<WORD> list; };
    static std::unordered_map<std::uint64_t, Entry> cache;
    auto it = cache.find(cacheKey);
    if (it != cache.end() && it->second.verts == vertexCount && it->second.count == tris.size()) return it->second.split ? &it->second.list : nullptr;
    if (cache.size() > 8192) cache.clear();
    Entry& e = cache[cacheKey];
    e = Entry(); e.verts = vertexCount; e.count = tris.size();
    static thread_local std::vector<unsigned char> m;
    m.resize(size_t(vertexCount) * 32);
    if (!SafeCopy(m.data(), model, m.size())) return nullptr;
    const std::uint64_t tex = TextureKey(device), oldKey = GeometryHash(m.data(), 32, vertexCount, tris) ^ tex;
    if (keyTexcoords == 1 && !keySplit.count(oldKey)) return nullptr;
    std::vector<unsigned char> used(vertexCount, 0);
    for (WORD v : tris) if (v < vertexCount) used[v] = 1;
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (DWORD v = 0; v < vertexCount; ++v) if (used[v]) h = Fnv(h, m.data() + size_t(v) * 32 + 12, 8);
    e.list = tris;
    for (size_t k = 0; k < 21 && 3 * k + 2 < e.list.size(); ++k) {
        int r = int(((h >> (3 * k)) & 7u) % 3u);
        if (k == 0 && r == 0) r = 1;
        WORD* t = e.list.data() + 3 * k;
        if (r) std::rotate(t, t + r, t + 3);
    }
    std::uint64_t h2 = h * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull;
    h2 ^= h2 >> 29;
    const int extra = 1 + int(h2 & 7u);
    for (int j = 0; j < extra; ++j) {
        const WORD v = tris[size_t((h2 >> (8 + 7 * j)) & 0x7Fu) % tris.size()];
        e.list.insert(e.list.end(), {v, v, v});
    }
    e.split = true;
    if (keySplitLog && LogFile) {
        const std::uint64_t newKey = GeometryHash(m.data(), 32, vertexCount, e.list) ^ tex;
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"key-split\",\"frame\":%ld,\"prim\":\"%08lx\",\"verts\":%lu,\"tris\":%zu,\"texcoords\":\"%016llX\",\"key_old\":\"%016llX\",\"key_new\":\"%016llX\"}\n",
            Frames, prim, vertexCount, tris.size() / 3, static_cast<unsigned long long>(h), static_cast<unsigned long long>(oldKey), static_cast<unsigned long long>(newKey));
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    return &e.list;
}
// [objects] phial_potion_key=CARD:SALT[,CARD:SALT...] (19 Dec 2026, agent "freeze"): a creature-spell phial's potion
//   (primitive 1, tex 63) gets a key of its own, chosen by the potion type its card shows. The 2001 phials (S_PHILE_*) share
//   the glass, potion and caps keys within a key set (FREEZE with BIG, FAT, FRIGHTEN, HUNGRY, ILL, INVISIBLE, ITCHY, LOVE,
//   THIN, THIRSTY, TIRED); only the card (primitive 3, 4 vertices / 2 triangles) differs, by its glyph's texture
//   coordinates, which Remix does not hash. The type is the card's signature: FNV-1a 64 of its 4 model texcoords (float32
//   u,v in vertex order; tools/buildings/phial_model.py card_signature), read from the drawn primitive's own submesh
//   ([0xFA93BC] +4 count, +8 primitive array: this primitive at index 1, the card at index 3), so it is fixed per phial
//   model, the same every frame and launch, and never depends on the object colour (FREEZE pulses navy to pale cyan).
//   A listed potion is sent with its index list salted as [objects] key_split does (picture unchanged): the first
//   triangle's corners rotated by 1 + (SALT / 8) % 2 (winding kept) and 1 + SALT % 8 zero-area triangles (v0,v0,v0)
//   appended (phial_model.py salt_tris). FREEZE: 0F750D650E70CC69 (the plain S_PHILE card is the same, never drawn).
//   Empty = off (old): every key as before. phial_potion_log=A-B (diagnostic): one line per phial potion draw in camera
//   frames A..B (card signature, salt, key sent, object colour), plus one dump of each phial object seen.
namespace phial_key {
// The card signature if p is primitive 1 of a four-primitive phial submesh whose primitive 3 is a 4-vertex card; else 0.
static std::uint64_t CardOf(const Primitive& p) {
    DWORD count = 0, array = 0, prims[4] = {};
    if (!SafeCopy(&count, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.submesh) + 4), 4) || count != 4 ||
        !SafeCopy(&array, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.submesh) + 8), 4) || !array ||
        !SafeCopy(prims, reinterpret_cast<const void*>(static_cast<uintptr_t>(array)), sizeof(prims)) || prims[1] != p.address || !prims[3]) return 0;
    unsigned char h[0x28] = {};
    if (!SafeCopy(h, reinterpret_cast<const void*>(static_cast<uintptr_t>(prims[3])), sizeof(h))) return 0;
    DWORD vc = 0, va = 0, tc = 0;
    memcpy(&vc, h + 0x10, 4); memcpy(&va, h + 0x14, 4); memcpy(&tc, h + 0x18, 4);
    if ((vc & 0xffffu) != 4 || tc != 2 || !va) return 0;
    std::uint64_t s = 0xCBF29CE484222325ull;
    for (DWORD i = 0; i < 4; ++i) {
        unsigned char uv[8];
        if (!SafeCopy(uv, reinterpret_cast<const void*>(static_cast<uintptr_t>(va) + 32 * i + 12), 8)) return 0;
        s = Fnv(s, uv, 8);
    }
    return s;
}
static DWORD SaltFor(std::uint64_t card) {
    if (!card) return 0;
    for (const Rule& r : rules) if (r.card == card) return r.salt;
    return 0;
}
// The salted index list (cached per primitive and salt).
static const std::vector<WORD>* Salted(DWORD prim, DWORD salt, const std::vector<WORD>& tris) {
    if (!salt || tris.size() < 3) return nullptr;
    struct Entry { size_t count = 0; DWORD salt = 0; std::vector<WORD> list; };
    static std::unordered_map<DWORD, Entry> cache;
    Entry& e = cache[prim];
    if (e.count == tris.size() && e.salt == salt && !e.list.empty()) return &e.list;
    if (cache.size() > 256) { cache.clear(); return Salted(prim, salt, tris); }
    e.count = tris.size(); e.salt = salt; e.list = tris;
    std::rotate(e.list.begin(), e.list.begin() + 1 + int((salt / 8u) % 2u), e.list.begin() + 3);
    const WORD v = tris[0];
    for (DWORD j = 0; j < 1 + salt % 8u; ++j) e.list.insert(e.list.end(), {v, v, v});
    return &e.list;
}
static bool LogNow() { const LONG c = bw_capture::CameraFrameNow(); return LogFile && logTo >= logFrom && c >= logFrom && c <= logTo; }
static void Log(IDirect3DDevice7* device, const Primitive& p, std::uint64_t card, DWORD salt, const unsigned char* positions, size_t stride,
        const WORD* list, DWORD listCount, const D3DMATRIX& world) {
    static thread_local std::vector<WORD> l;
    l.assign(list, list + listCount);
    const std::uint64_t tex = TextureKey(device), key = GeometryHash(positions, stride, p.vertexCount, l) ^ tex;
    DWORD object = 0, colour = 0, tf = 0;
    SafeCopy(&object, reinterpret_cast<const void*>(0x00ea1ae8), 4);
    SafeCopy(&colour, reinterpret_cast<const void*>(0x00c37d8c), 4);
    device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &tf);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"phial-potion\",\"frame\":%ld,\"camera\":%ld,\"object\":\"%08lx\",\"prim\":\"%08lx\",\"card\":\"%016llX\",\"salt\":%lu,\"key\":\"%016llX\",\"texture\":\"%016llX\",\"object_colour\":\"%08lx\",\"tfactor\":\"%08lx\",\"at\":[%.2f,%.2f,%.2f]}\n",
        Frames, bw_capture::CameraFrameNow(), object, p.address, static_cast<unsigned long long>(card), salt, static_cast<unsigned long long>(key),
        static_cast<unsigned long long>(tex), colour, tf, world._41, world._42, world._43);
    static std::unordered_set<DWORD> dumped;
    if (object && dumped.size() < 64 && dumped.insert(object).second) {
        DWORD w[64] = {};
        if (SafeCopy(w, reinterpret_cast<const void*>(static_cast<uintptr_t>(object)), sizeof(w))) {
            fprintf(LogFile, "{\"event\":\"phial-object\",\"object\":\"%08lx\",\"card\":\"%016llX\",\"words\":[", object, static_cast<unsigned long long>(card));
            for (int k = 0; k < 64; ++k) fprintf(LogFile, "%s\"%08lx\"", k ? "," : "", w[k]);
            fputs("]}\n", LogFile);
        }
    }
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
}  // namespace phial_key
static void NoteReflectKey(IDirect3DDevice7* device, const Primitive& p, const unsigned char* positions, size_t stride, const std::vector<WORD>& tris) {
    const std::uint64_t geo = GeometryHash(positions, stride, p.vertexCount, tris), tex = TextureKey(device);
    DWORD texture = 0; memcpy(&texture, p.header + 8, 4);
    ReflectKey* e = nullptr;
    for (ReflectKey& k : reflectKeyTable) if (k.prim == p.address && k.pass == reflectPass) { e = &k; break; }
    const char* what = nullptr;
    if (!e) {
        if (reflectKeyTable.size() >= 1024) return;
        reflectKeyTable.push_back(ReflectKey()); e = &reflectKeyTable.back();
        e->prim = p.address; e->pass = reflectPass; e->first = bw_capture::CameraFrameNow(); what = "reflect-key-new";
    } else if (e->geo != geo || e->tex != tex) { ++e->changes; what = "reflect-key-change"; }
    e->verts = p.vertexCount; e->tris = p.triangleCount; e->texture = texture; e->geo = geo; e->tex = tex; e->key = geo ^ tex;
    ++e->draws; e->last = bw_capture::CameraFrameNow();
    if (what && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"%s\",\"frame\":%ld,\"camera_frame\":%ld,\"prim\":\"%08lx\",\"pass\":%d,\"verts\":%lu,\"tris\":%lu,\"prim_texture\":\"%08lx\",\"geometry\":\"%016llX\",\"texture\":\"%016llX\",\"key\":\"%016llX\"}\n",
            what, Frames, e->last, e->prim, e->pass, e->verts, e->tris, e->texture, static_cast<unsigned long long>(geo), static_cast<unsigned long long>(tex), static_cast<unsigned long long>(e->key));
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
}
// [objects] ground_fit 1/2: the object's own answer to "are my offsets xyz?" (its vtable+0x1B0, which 0x859530 calls with
// ECX = [0xEA1AE8] and no arguments just before reading the offsets). -1 = could not ask.
static int ObjectOffsetsXyz(DWORD object) {
    DWORD vtable = 0, fn = 0;
    if (!object || !SafeCopy(&vtable, reinterpret_cast<const void*>(static_cast<uintptr_t>(object)), 4) || !vtable ||
        !SafeCopy(&fn, reinterpret_cast<const void*>(static_cast<uintptr_t>(vtable) + 0x1b0), 4) || fn < 0x00401000u || fn >= 0x008a9000u) return -1;
    int answer = -1;
    __try { answer = reinterpret_cast<int(__fastcall*)(DWORD, DWORD)>(static_cast<uintptr_t>(fn))(object, 0) ? 1 : 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { answer = -1; }
    return answer;
}
// [objects] ground_fit 2: is this primitive's unfitted key (model positions XOR the stage-0 texture's key) named by an
// installed mod? Cached per primitive and texture surface (the hash is computed once).
static bool ModNamesUnfitted(IDirect3DDevice7* device, DWORD prim, const unsigned char* model, DWORD vertexCount, DWORD triangleAddress, DWORD triangleCount,
                             bool sloping = false, bool* wheat = nullptr) {
    static bool read = false;
    if (!read) { read = true; ReadModMeshKeys(); }
    if (modMeshKeys.empty()) return false;
    IDirectDrawSurface7* s = nullptr;
    if (FAILED(device->GetTexture(0, &s))) s = nullptr;
    const std::uint64_t cacheKey = (std::uint64_t(prim) << 32) | std::uint64_t(reinterpret_cast<uintptr_t>(s));
    if (s) s->Release();
    // The cache is shared by placements of the same primitive. Apply the slope
    // rule per draw, including cache hits, and never cache the first plot's fit.
    struct Match { bool named = false, flatWheat = false; };
    static std::unordered_map<std::uint64_t, Match> cache;
    const auto it = cache.find(cacheKey);
    if (it != cache.end()) {
        if (wheat) *wheat = it->second.named && it->second.flatWheat;
        return it->second.named && !(sloping && it->second.flatWheat);
    }
    static thread_local std::vector<WORD> t;
    t.resize(size_t(triangleCount) * 3);
    Match match;
    if (SafeCopy(t.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(triangleAddress)), t.size() * 2)) {
        static thread_local std::vector<unsigned char> m;
        m.resize(size_t(vertexCount) * 32);
        if (SafeCopy(m.data(), model, m.size())) {
            const auto texture = TextureKey(device);
            const auto key = GeometryHash(m.data(), 32, vertexCount, t) ^ texture;
            match.named = modMeshKeys.count(key) != 0;
            match.flatWheat = vertexCount == 24 && triangleCount == 12 &&
                texture == 0x491C0CE39C8098B8ull && key == 0x361BC049B6B2F9BDull;
        }
    }
    cache[cacheKey] = match;
    if (wheat) *wheat = match.named && match.flatWheat;
    return match.named && !(sloping && match.flatWheat);
}
// [objects] ground_pieces: a primitive's pieces (connected by shared vertex index) and which of them a mod names. Cached per
// primitive and texture surface, checked against the vertex and triangle counts.
struct GroundPieceSet {
    DWORD verts = 0, tris = 0; bool any = false;
    std::vector<std::vector<DWORD>> vertsOf;   // per piece: its vertices, ascending
    std::vector<std::vector<WORD>> trisOf;     // per piece: its triangles, re-indexed to the piece's vertices
    std::vector<char> named;
    std::vector<WORD> rest;                    // the unnamed pieces' triangles (original indices)
};
static const GroundPieceSet* GroundPiecesOf(IDirect3DDevice7* device, DWORD prim, const unsigned char* model, DWORD vertexCount, DWORD triangleAddress, DWORD triangleCount) {
    static bool read = false;
    if (!read) { read = true; if (modMeshKeys.empty()) ReadModMeshKeys(); }
    if (modMeshKeys.empty()) return nullptr;
    IDirectDrawSurface7* s = nullptr;
    if (FAILED(device->GetTexture(0, &s))) s = nullptr;
    const std::uint64_t cacheKey = (std::uint64_t(prim) << 32) | std::uint64_t(reinterpret_cast<uintptr_t>(s));
    if (s) s->Release();
    static std::unordered_map<std::uint64_t, GroundPieceSet> cache;
    auto it = cache.find(cacheKey);
    if (it != cache.end() && it->second.verts == vertexCount && it->second.tris == triangleCount) return it->second.any ? &it->second : nullptr;
    if (cache.size() > 4096) cache.clear();
    GroundPieceSet& g = cache[cacheKey];
    g = GroundPieceSet(); g.verts = vertexCount; g.tris = triangleCount;
    std::vector<WORD> t(size_t(triangleCount) * 3);
    std::vector<unsigned char> m(size_t(vertexCount) * 32);
    if (!SafeCopy(t.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(triangleAddress)), t.size() * 2) || !SafeCopy(m.data(), model, m.size())) return nullptr;
    for (WORD v : t) if (v >= vertexCount) return nullptr;
    std::vector<DWORD> parent(vertexCount);
    for (DWORD i = 0; i < vertexCount; ++i) parent[i] = i;
    auto find = [&](DWORD a) { while (parent[a] != a) { parent[a] = parent[parent[a]]; a = parent[a]; } return a; };
    for (size_t k = 0; k + 2 < t.size(); k += 3) {
        const DWORD a = find(t[k]), b = find(t[k + 1]), c = find(t[k + 2]);
        parent[b] = a; parent[find(c)] = find(a);
    }
    std::unordered_map<DWORD, int> pieceOf;   // root -> piece, numbered by first triangle
    std::vector<int> triPiece(t.size() / 3);
    for (size_t k = 0; k + 2 < t.size(); k += 3) {
        const DWORD r = find(t[k]);
        auto f = pieceOf.find(r);
        int pc = 0;
        if (f == pieceOf.end()) { pc = int(g.vertsOf.size()); pieceOf[r] = pc; g.vertsOf.emplace_back(); g.trisOf.emplace_back(); } else pc = f->second;
        triPiece[k / 3] = pc;
    }
    if (g.vertsOf.size() < 2) return nullptr;   // one piece: the whole key (ground_fit 2) covers it
    std::vector<int> local(vertexCount, -1);
    for (size_t pc = 0; pc < g.vertsOf.size(); ++pc) {
        std::vector<char> used(vertexCount, 0);
        for (size_t k = 0; k < triPiece.size(); ++k) if (triPiece[k] == int(pc)) for (int c = 0; c < 3; ++c) used[t[k * 3 + size_t(c)]] = 1;
        for (DWORD i = 0; i < vertexCount; ++i) if (used[i]) { local[i] = int(g.vertsOf[pc].size()); g.vertsOf[pc].push_back(i); }
        for (size_t k = 0; k < triPiece.size(); ++k) if (triPiece[k] == int(pc)) for (int c = 0; c < 3; ++c) g.trisOf[pc].push_back(WORD(local[t[k * 3 + size_t(c)]]));
    }
    const std::uint64_t tex = TextureKey(device);
    g.named.assign(g.vertsOf.size(), 0);
    std::vector<unsigned char> pos;
    for (size_t pc = 0; pc < g.vertsOf.size(); ++pc) {
        pos.resize(g.vertsOf[pc].size() * 12);
        for (size_t j = 0; j < g.vertsOf[pc].size(); ++j) memcpy(pos.data() + j * 12, m.data() + size_t(g.vertsOf[pc][j]) * 32, 12);
        const std::uint64_t key = GeometryHash(pos.data(), 12, DWORD(g.vertsOf[pc].size()), g.trisOf[pc]) ^ tex;
        g.named[pc] = modMeshKeys.count(key) ? 1 : 0;
        g.any = g.any || g.named[pc];
        if (LogFile && keyLog) {
            float c[3] = {};
            for (DWORD v : g.vertsOf[pc]) for (int j = 0; j < 3; ++j) c[j] += reinterpret_cast<const float*>(m.data() + size_t(v) * 32)[j] / float(g.vertsOf[pc].size());
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"ground-piece-key\",\"prim\":\"%08lx\",\"piece\":%zu,\"verts\":%zu,\"tris\":%zu,\"centre\":[%.2f,%.2f,%.2f],\"key\":\"%016llX\",\"named\":%d}\n",
                prim, pc, g.vertsOf[pc].size(), g.trisOf[pc].size() / 3, c[0], c[1], c[2], static_cast<unsigned long long>(key), int(g.named[pc]));
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
    }
    for (size_t k = 0; k < triPiece.size(); ++k) if (!g.named[size_t(triPiece[k])]) for (int c = 0; c < 3; ++c) g.rest.push_back(t[k * 3 + size_t(c)]);
    if (g.any) InterlockedIncrement(&groundPiecePrims);
    return g.any ? &g : nullptr;
}
// [objects] ground_pieces: the shear (model space y += a + b x + c z) that fits a piece's lifts.
// Vertical pieces (a fence panel: its vertices stand on one line in plan) get the line fit along that line; a piece standing
// on one spot (a pole) gets its mean lift.
static void PieceShear(const unsigned char* model, const std::vector<float>& offsets, const std::vector<DWORD>& verts, float& a, float& b, float& c) {
    const double n = double((std::max)(size_t(1), verts.size()));
    double mx = 0, mz = 0, my = 0;
    for (DWORD v : verts) { float q[3]; memcpy(q, model + size_t(v) * 32, 12); mx += q[0]; mz += q[2]; my += offsets[size_t(v) * 3 + 1]; }
    mx /= n; mz /= n; my /= n;
    double cxx = 0, cxz = 0, czz = 0, cxy = 0, czy = 0;
    for (DWORD v : verts) {
        float q[3]; memcpy(q, model + size_t(v) * 32, 12);
        const double dx = q[0] - mx, dz = q[2] - mz, dy = offsets[size_t(v) * 3 + 1] - my;
        cxx += dx * dx; cxz += dx * dz; czz += dz * dz; cxy += dx * dy; czy += dz * dy;
    }
    a = float(my); b = c = 0.f;
    const double tr = cxx + czz, det = cxx * czz - cxz * cxz;
    const double disc = std::sqrt((std::max)(0.0, tr * tr / 4.0 - det));
    const double lmax = tr / 2.0 + disc, lmin = tr / 2.0 - disc;
    double bb = 0, cc = 0;
    if (lmax <= 1e-8 * n) return;                       // one spot in plan: mean lift
    if (lmin > 1e-3 * lmax) {                           // spread in plan: plane fit
        bb = (cxy * czz - czy * cxz) / det; cc = (czy * cxx - cxy * cxz) / det;
    } else {                                            // a line in plan: fit along it
        double ux = cxz, uz = lmax - cxx;
        if (std::abs(ux) + std::abs(uz) < 1e-12) { ux = lmax - czz; uz = cxz; }
        if (std::abs(ux) + std::abs(uz) < 1e-12) { ux = 1; uz = 0; }
        const double ul = std::sqrt(ux * ux + uz * uz); ux /= ul; uz /= ul;
        const double k = (cxy * ux + czy * uz) / lmax;
        bb = k * ux; cc = k * uz;
    }
    if (!std::isfinite(bb) || !std::isfinite(cc)) return;
    b = float(bb); c = float(cc); a = float(my - bb * mx - cc * mz);
}
// [objects] key_log: ground-fitted primitives per placement.
struct GroundKey { DWORD object = 0, prim = 0, mesh = 0; int sub = -1, index = -1, layout = 0, mode = 0; DWORD verts = 0, tris = 0; float lo = 0, hi = 0;
    std::uint64_t sent = 0, unfit = 0, tex = 0; LONG draws = 0, changes = 0, first = 0, last = 0; };
static std::vector<GroundKey> groundKeyTable;
static void NoteGroundKey(const GroundKey& now) {
    GroundKey* e = nullptr;
    for (GroundKey& k : groundKeyTable) if (k.object == now.object && k.prim == now.prim) { e = &k; break; }
    const char* what = nullptr;
    if (!e) {
        if (groundKeyTable.size() >= 512) return;
        groundKeyTable.push_back(now); e = &groundKeyTable.back(); e->first = bw_capture::CameraFrameNow(); what = "ground-key-new";
    } else if (e->sent != now.sent || e->unfit != now.unfit) {
        const LONG draws = e->draws, changes = e->changes + 1, first = e->first;
        *e = now; e->draws = draws; e->changes = changes; e->first = first; what = "ground-key-change";
    }
    ++e->draws; e->last = bw_capture::CameraFrameNow();
    if (what && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"%s\",\"frame\":%ld,\"camera_frame\":%ld,\"object\":\"%08lx\",\"mesh\":\"%08lx\",\"submesh\":%d,\"prim_index\":%d,\"prim\":\"%08lx\",\"verts\":%lu,\"tris\":%lu,\"mode\":%d,\"layout\":%d,\"lift\":[%.3f,%.3f],\"texture\":\"%016llX\",\"key_sent\":\"%016llX\",\"key_unfitted\":\"%016llX\"}\n",
            what, Frames, e->last, e->object, e->mesh, e->sub, e->index, e->prim, e->verts, e->tris, e->mode, e->layout, e->lo, e->hi,
            static_cast<unsigned long long>(e->tex), static_cast<unsigned long long>(e->sent), static_cast<unsigned long long>(e->unfit));
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
}
// [objects] key_watch: is this object watched (latching objects near the point while the window is open)?
static bool KeyWatchFrame() { const LONG c = bw_capture::CameraFrameNow(); return keyWatchOn && c >= keyWatchFrom && c <= keyWatchTo && LogFile; }
static int WatchSlot(DWORD object, bool mayLatch) {
    if (!object) return -1;
    for (int k = 0; k < watchCount; ++k) if (watchObjects[k] == object) return k;
    if (!mayLatch || watchCount >= 8) return -1;
    float t[3];
    if (!SafeCopy(t, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 0x38), 12)) return -1;
    const float dx = t[0] - keyWatch[0], dz = t[2] - keyWatch[1];
    if (!(dx * dx + dz * dz <= keyWatch[2] * keyWatch[2])) return -1;
    watchObjects[watchCount] = object;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"key-watch-latch\",\"frame\":%ld,\"camera_frame\":%ld,\"slot\":%d,\"object\":\"%08lx\",\"at\":[%.2f,%.2f,%.2f]}\n", Frames, bw_capture::CameraFrameNow(), watchCount, object, t[0], t[1], t[2]);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
    return watchCount++;
}
static void WatchLine(int slot, const char* how, int kind, DWORD object, DWORD prim, DWORD verts, std::uint64_t key, const float* centre, const char* note) {
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"key-watch\",\"frame\":%ld,\"camera_frame\":%ld,\"slot\":%d,\"object\":\"%08lx\",\"route\":\"%s\",\"kind\":%d,\"prim\":\"%08lx\",\"verts\":%lu,\"key\":\"%016llX\",\"centre\":[%.2f,%.2f,%.2f],\"note\":\"%s\"}\n",
        Frames, bw_capture::CameraFrameNow(), slot, object, how, kind, prim, verts, static_cast<unsigned long long>(key), centre[0], centre[1], centre[2], note);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
// Called by the bridge for a dispatcher draw that did not go whole (old path): logged when it belongs to a watched object.
static void WatchOldPath(void* caller, DWORD count, int routeKind) {
    if (!KeyWatchFrame()) return;
    if (caller != reinterpret_cast<void*>(0x0082f919) && caller != reinterpret_cast<void*>(0x0082a8d9)) return;
    DWORD object = 0, prim = 0, verts = 0;
    SafeCopy(&object, reinterpret_cast<const void*>(0x00ea1ae8), 4);
    const int slot = WatchSlot(object, false);
    if (slot < 0) return;
    SafeCopy(&prim, reinterpret_cast<const void*>(0x00f0517c), 4);
    if (prim) SafeCopy(&verts, reinterpret_cast<const void*>(static_cast<uintptr_t>(prim) + 0x10), 4);
    float t[3] = {};
    SafeCopy(t, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 0x38), 12);
    char note[160];
    sprintf_s(note, "%s; caller %08lx parent %08lx; %lu TL vertices", routeKind ? lastRefusal : "renderer not taken",
        static_cast<unsigned long>(reinterpret_cast<uintptr_t>(caller)), caller == reinterpret_cast<void*>(0x0082f919) ? watchParent : 0ul, count);
    WatchLine(slot, "old", routeKind, object, prim, verts & 0xffffu, 0, t, note);
}
// [objects] eyes_whole: route 4 (see eyesWhole above).
static bool DrawEyes(IDirect3DDevice7* device, D3DPRIMITIVETYPE type, DWORD fvf, void* vertices, DWORD count, DWORD indexCount, DWORD flags, HRESULT& result, bool room = false) {
    if (room) InterlockedIncrement(&roomRefused);   // undone below when drawn
    if (!room && SoftwareLogNow()) {
        DWORD prim = 0; SafeCopy(&prim, reinterpret_cast<const void*>(0x00f0517c), 4);
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"software-eyes\",\"frame\":%ld,\"prim\":\"%08lx\",\"type\":%d,\"fvf\":\"%lx\",\"vb\":\"%p\",\"count\":%lu,\"indices\":%lu,\"foreground\":%d}\n",
            Frames, prim, int(type), fvf, vertices, count, indexCount, foreground::active ? 1 : 0);
        ReleaseSRWLockExclusive(&LogLock);
    }
    if (type != D3DPT_TRIANGLELIST || fvf != 0x2c4u || vertices != reinterpret_cast<void*>(0x00e437e0)) return RefuseEye("eyes-shape");
    if (foreground::active) return RefuseEye("eyes-foreground");   // drawn after the depth-reset quad: old path (moved toward the camera there)
    Primitive p;
    if (!SafeCopy(&p.address, reinterpret_cast<const void*>(0x00f0517c), 4) ||
        !SafeCopy(&p.submesh, reinterpret_cast<const void*>(0x00fa93bc), 4) ||
        !SafeCopy(&p.matrixAddress, reinterpret_cast<const void*>(0x00ea9ea0), 4) ||
        !p.address || !p.submesh || !p.matrixAddress ||
        !SafeCopy(&p.submeshFlags, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.submesh)), 4) ||
        !SafeCopy(p.header, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.address)), sizeof(p.header))) return RefuseEye("eyes-unreadable");
    memcpy(&p.vertexCount, p.header + 0x10, 4); memcpy(&p.vertexAddress, p.header + 0x14, 4);
    memcpy(&p.triangleCount, p.header + 0x18, 4); memcpy(&p.triangleAddress, p.header + 0x1c, 4);
    p.vertexCount &= 0xffffu;
    if (!p.vertexCount || p.vertexCount > count || !p.triangleCount || p.triangleCount > 21845 || !p.vertexAddress || !p.triangleAddress)
        return RefuseEye("eyes-counts");
    const auto* model = reinterpret_cast<const unsigned char*>(static_cast<uintptr_t>(p.vertexAddress));
    const auto* tl = static_cast<const unsigned char*>(vertices);
    const DWORD tlStride = 40;
    // [interior] room_whole=2: only the room primitives a mod names go whole; the rest stays on the old path (not a refusal).
    if (room && roomWhole == 2 && !ModNamesUnfitted(device, p.address, model, p.vertexCount, p.triangleAddress, p.triangleCount)) {
        InterlockedDecrement(&roomRefused); InterlockedIncrement(&roomNotNamed); return false;
    }
    // The TL buffer must hold this primitive: vertex i's first uv set is model vertex i's (the room renderer may remap uv0
    // into a sub-rectangle, [0xF05178]: there the projection check below alone identifies the primitive).
    DWORD uvRemap = 0;
    if (room) SafeCopy(&uvRemap, reinterpret_cast<const void*>(0x00f05178), 4);
    if (!uvRemap) for (DWORD i : {DWORD(0), p.vertexCount / 2, p.vertexCount - 1}) {
        DWORD a[2] = {}, b[2] = {};
        if (!SafeCopy(a, model + i * 32 + 12, 8) || !SafeCopy(b, tl + i * tlStride + 24, 8)) return RefuseEye("eyes-unreadable");
        if (a[0] != b[0] || a[1] != b[1]) return RefuseEye("eyes-not-this-primitive");
    }
    // The model-to-(scaled)view matrix: [0xEA9EA0], or for a skinned submesh its one bone x camera.
    float m[12];
    float eyeCameraT[3] = {};   // SkinnedCheck.h: set when a bone in world space is multiplied by the camera
    const bool skinnedPart = (p.submeshFlags & 1u) != 0;
    if (skinnedPart) {
        DWORD groupCount = 0, groupAddress = 0, bones = 0;
        memcpy(&groupCount, p.header + 0x20, 4); memcpy(&groupAddress, p.header + 0x24, 4);
        if (!SafeCopy(&bones, reinterpret_cast<const void*>(0x00e9fe48), 4) || !bones || !groupAddress || !groupCount || groupCount > 4096) return RefuseEye("eyes-skin-groups");
        int bone = -1; DWORD covered = 0;
        for (DWORD g = 0; g < groupCount; ++g) {
            WORD group[2] = {};
            if (!SafeCopy(group, reinterpret_cast<const void*>(static_cast<uintptr_t>(groupAddress) + 4 * g), 4)) return RefuseEye("eyes-unreadable");
            if (!group[0]) continue;
            if (bone < 0) bone = group[1]; else if (bone != group[1]) return RefuseEye("eyes-skin-several-bones");
            covered += group[0];
        }
        float b[12], c[12];
        if (bone < 0 || covered < p.vertexCount ||
            !SafeCopy(b, reinterpret_cast<const void*>(static_cast<uintptr_t>(bones) + 48u * DWORD(bone)), sizeof(b)) ||
            !SafeCopy(c, reinterpret_cast<const void*>(0x00ea9e40), sizeof(c))) return RefuseEye("eyes-skin-bone");
        for (int row = 0; row < 4; ++row)
            for (int j = 0; j < 3; ++j)
                m[row * 3 + j] = b[row * 3] * c[j] + b[row * 3 + 1] * c[3 + j] + b[row * 3 + 2] * c[6 + j] + (row == 3 ? c[9 + j] : 0.f);
        memcpy(eyeCameraT, c + 9, sizeof(eyeCameraT));
    } else if (!SafeCopy(m, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.matrixAddress)), sizeof(m))) return RefuseEye("eyes-unreadable");
    for (float v : m) if (!std::isfinite(v)) return RefuseEye("eyes-matrix");
    const CpuCamera cpu = CpuCamera::Read();
    if (!cpu.valid) return RefuseEye("eyes-camera");
    // The matrix must reproduce the game's own projection of the unclipped vertices.
    int checked = 0;
    for (DWORD i = 0; i < p.vertexCount && checked < 8; ++i) {
        DWORD code = 1; float seen[2] = {}; float q[3] = {};
        if (!SafeCopy(&code, reinterpret_cast<const void*>(0x00e3b5e0 + 4 * i), 4) || !SafeCopy(seen, tl + i * tlStride, 8) || !SafeCopy(q, model + i * 32, 12)) return RefuseEye("eyes-unreadable");
        if (code || seen[0] <= .5f || seen[1] <= .5f || seen[0] >= 2 * cpu.halfW - 1.5f || seen[1] >= 2 * cpu.halfH - 1.5f) continue;
        float o[3];
        for (int j = 0; j < 3; ++j) o[j] = q[0] * m[j] + q[1] * m[3 + j] + q[2] * m[6 + j] + m[9 + j];
        if (!(o[2] > 0)) return RefuseEye("eyes-mismatch");
        const float sx = (o[0] / o[2] + 1) * cpu.halfW, sy = cpu.halfH - cpu.halfH * o[1] / o[2];
        if (std::abs(sx - seen[0]) > skinned_check::Limit(.05f, eyeCameraT, o[2], cpu.halfW) ||
            std::abs(sy - seen[1]) > skinned_check::Limit(.05f, eyeCameraT, o[2], cpu.halfH)) return RefuseEye("eyes-mismatch");
        ++checked;
    }
    // A room primitive with no unclipped vertex on screen (a wall seen from inside, all its corners off screen) is still taken
    // when the uv identity check above held: otherwise it would drop to the old path, and its key with it, for such frames.
    if (!checked && !(room && !uvRemap)) return RefuseEye("eyes-unchecked");
    D3DMATRIX world = {};
    {
        float* o = &world._11;
        for (int r = 0; r < 4; ++r) {
            float row[3] = {m[r * 3] / cpu.cotX, m[r * 3 + 1] / cpu.cotY, m[r * 3 + 2]};
            if (r == 3) for (int k = 0; k < 3; ++k) row[k] -= cpu.t[k];
            for (int j = 0; j < 3; ++j) o[r * 4 + j] = row[0] * cpu.inv[j] + row[1] * cpu.inv[3 + j] + row[2] * cpu.inv[6 + j];
            o[r * 4 + 3] = r == 3 ? 1.f : 0.f;
        }
    }
    // Vertices: model xyz, the game's diffuse/specular and both uv sets (XYZ | DIFFUSE | SPECULAR | TEX2).
    const DWORD outFvf = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX2, stride = 36;
    static thread_local std::vector<unsigned char> out;
    static thread_local std::vector<WORD> tris;
    try { out.resize(size_t(p.vertexCount) * stride); tris.resize(size_t(p.triangleCount) * 3); } catch (...) { return RefuseEye("eyes-memory"); }
    for (DWORD i = 0; i < p.vertexCount; ++i) {
        unsigned char* d = out.data() + size_t(i) * stride;
        if (!SafeCopy(d, model + size_t(i) * 32, 12) || !SafeCopy(d + 12, tl + size_t(i) * tlStride + 16, 24)) return RefuseEye("eyes-unreadable");
    }
    if (!SafeCopy(tris.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(p.triangleAddress)), tris.size() * 2)) return RefuseEye("eyes-unreadable");
    for (WORD index : tris) if (index >= p.vertexCount) return RefuseEye("eyes-index");
    if (!room && skinned_replace::creatureIris && p.vertexCount==42 && p.triangleCount==80) {
        std::uint64_t h = 1469598103934665603ull;
        for (DWORD i=0;i<42;++i) h=Fnv(h,out.data()+i*stride,12);
        h=Fnv(h,tris.data(),tris.size()*2);
        if (h==0xd8e70c2b15e74cc1ull) {
            const unsigned style=skinned_replace::IrisNear(world._41,world._42,world._43,nullptr,&world);
            // Cyclic corner rotations preserve winding, geometry and gaze. The glint
            // pass has a different texture key so never matches the new meshes.
            for (unsigned bits=style,j=0; bits; bits>>=1,j+=3)
                if (bits&1) std::rotate(tris.begin()+j,tris.begin()+j+1,tris.begin()+j+3);
            if (EyesLogNow()) {
                const auto* skin=skinned_replace::irisPair.skin;
                skinned_replace::Log("{\"event\":\"iris\",\"frame\":%ld,\"style\":%u,\"skin\":%u,\"actor\":%lu}\n",
                    Frames,style,skin && skin->frame==Frames ? skin->style : 0u,skin ? skin->object : 0ul);
            }
        }
    }
    const bool indoors = interior::Inside();
    if (room) {
        if (reflectKeys) NoteReflectKey(device, p, out.data(), stride, tris);
    } else if (indoors) {
        // [objects] reflect_whole: large panes (the dome glass) stay on the old path with their [interior] glass handling.
        float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
        for (DWORD i = 0; i < p.vertexCount; ++i) {
            const float* q = reinterpret_cast<const float*>(out.data() + size_t(i) * stride);
            lo[0] = (std::min)(lo[0], q[0]); hi[0] = (std::max)(hi[0], q[0]);
            lo[1] = (std::min)(lo[1], q[2]); hi[1] = (std::max)(hi[1], q[2]);
        }
        if ((std::max)(hi[0] - lo[0], hi[1] - lo[1]) > reflectWholeMax) { InterlockedIncrement(&reflectPanes); lastRefusal = "reflect-pane"; return false; }
        if (reflectKeys) NoteReflectKey(device, p, out.data(), stride, tris);
        {   // [interior] metal_lights: the primitive's world box (the game's chrome renderer marks its polished metal)
            float mlo[3] = {1e30f, 1e30f, 1e30f}, mhi[3] = {-1e30f, -1e30f, -1e30f};
            for (DWORD i = 0; i < p.vertexCount; ++i) {
                const float* q = reinterpret_cast<const float*>(out.data() + size_t(i) * stride);
                for (int j = 0; j < 3; ++j) { mlo[j] = (std::min)(mlo[j], q[j]); mhi[j] = (std::max)(mhi[j], q[j]); }
            }
            {   // the base texture's Remix key, once per primitive (as mesh_keys.py / the layers key it)
                std::uint64_t key = 0; bool known = false;
                for (const interior::MetalBox& o : interior::metalBoxes) if (o.prim == p.address) { key = o.texKey; known = true; break; }
                if (!known && reflectPass == 1) key = TextureKey(device);
                if (p.vertexCount && (known || reflectPass == 1)) interior::NoteMetal(p.address, key, world, mlo, mhi);
            }
        }
        // NOT YET A MATCH (launches statue-b-on, -c-cull, -d-uv): with the route on the statue reads brighter and more
        // faceted than on the old path (chrome where the 2001 picture is dark brown, glints moved on the pans). Tried and
        // ruled out: colour 0 on vertices used only by back faces of the blended pass (no visible change) and copying the
        // reflection pass's uv set 1 (stage 0 TEXCOORDINDEX 1) into set 0 (no visible change). Hence reflect_whole stays 0
        // in the tracked ini.
    }
    if (EyesLogNow()) {
        std::uint64_t h = 1469598103934665603ull;
        for (DWORD i = 0; i < p.vertexCount; ++i) h = Fnv(h, out.data() + size_t(i) * stride, 12);
        h = Fnv(h, tris.data(), tris.size() * 2);
        DWORD texture = 0, blend = 0, cull = 0; memcpy(&texture, p.header + 8, 4);
        device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend); device->GetRenderState(D3DRENDERSTATE_CULLMODE, &cull);
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"eyes-whole-draw\",\"frame\":%ld,\"prim\":\"%08lx\",\"sub_flags\":\"%08lx\",\"skinned\":%d,\"texture\":\"%08lx\",\"blend\":%lu,\"cull\":%lu,\"verts\":%lu,\"tris\":%lu,\"game_indices\":%lu,\"checked\":%d,\"digest\":\"%016llx\",\"at\":[%.3f,%.3f,%.3f],\"x_axis\":[%.4f,%.4f,%.4f]}\n",
            Frames, p.address, p.submeshFlags, skinnedPart ? 1 : 0, texture, blend, cull, p.vertexCount, p.triangleCount, indexCount, checked,
            static_cast<unsigned long long>(h), world._41, world._42, world._43, world._11, world._12, world._13);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
    D3DMATRIX savedWorld, savedView, savedProjection; DWORD savedLighting = 0;
    if (FAILED(device->GetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld)) ||
        FAILED(device->GetTransform(D3DTRANSFORMSTATE_VIEW, &savedView)) ||
        FAILED(device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &savedProjection)) ||
        FAILED(device->GetRenderState(D3DRENDERSTATE_LIGHTING, &savedLighting))) return RefuseEye("eyes-device-query");
    D3DMATRIX view = cpu.View(), projection = cpu.Projection();
    // A mirroring matrix reverses the screen-space winding: the cull mode is reversed with it (the room drawn below a mirror).
    DWORD savedCull = 0; bool cullSwapped = false;
    {
        const float det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
        if (room && det < 0 && !roomMirror) { InterlockedIncrement(&roomMirrorLeft); lastRefusal = "room-mirror"; return false; }
        if (det < 0 && SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_CULLMODE, &savedCull)) && savedCull != D3DCULL_NONE) {
            device->SetRenderState(D3DRENDERSTATE_CULLMODE, savedCull == D3DCULL_CCW ? D3DCULL_CW : D3DCULL_CCW);
            cullSwapped = true;
            if (room) InterlockedIncrement(&roomMirrored);
        }
    }
    DWORD savedFactor = 0; bool clearedFactor = false;
    if (!room && indoors && SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &savedFactor)) &&
        (savedFactor & 0xFFFFFF00u) == 0xFFFEFC00u) {
        device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFFFFFFu);
        clearedFactor = true;
    }
    if (SUCCEEDED(device->SetTransform(D3DTRANSFORMSTATE_WORLD, &world)) &&
        SUCCEEDED(device->SetTransform(D3DTRANSFORMSTATE_VIEW, &view)) &&
        SUCCEEDED(reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &projection)) &&
        SUCCEEDED(device->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE)))
        result = reinterpret_cast<IndexedFn>(OriginalTable[26])(device, type, outFvf, out.data(), p.vertexCount, tris.data(), DWORD(tris.size()), flags);
    else result = E_FAIL;
    device->SetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld);
    device->SetTransform(D3DTRANSFORMSTATE_VIEW, &savedView);
    device->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &savedProjection);
    device->SetRenderState(D3DRENDERSTATE_LIGHTING, savedLighting);
    if (cullSwapped) device->SetRenderState(D3DRENDERSTATE_CULLMODE, savedCull);
    if (clearedFactor) device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, savedFactor);
    if (FAILED(result)) return RefuseEye("eyes-device-set");
    if (room) { InterlockedDecrement(&roomRefused); InterlockedIncrement(&roomDrawn); }
    else InterlockedIncrement(indoors ? &reflectDrawn : &eyesDrawn);
    InterlockedIncrement(&AdaptedCalls);
    return true;
}
// [objects] software_whole: the shine pass (route 6). Renderer 0x84CE0B (DIP 0x82F919, 0x84CE0B at +0x30) draws an additive
// view-dependent glint (its own texture, generated uv) over a rigid primitive [0xF0517C] after its base pass. It writes three
// TL vertices per model triangle (TL vertex 3k+c = corner c of triangle k: 18 / 90 / 168 / 6 vertices for the phial's 6 / 30 /
// 56 / 2 triangles in run phial-c) and indexes the camera-facing ones, so on the old path it is a different mesh every frame
// and sits on the 2001 facets over any replacement. Here it is submitted whole: corner (k, c) at model vertex triangle[k][c]'s
// position, indices 0..3n-1, the game's colours and uv from TL vertex 3k+c, WORLD from [0xEA9EA0] (as DrawEyes), states as
// the game set them. The mesh is then one key per primitive (positions + sequential indices; uv are not hashed), so a mod
// layer that replaces the primitive's base mesh can switch its shine off with an empty override of that key, or leave it.
// Taken only when every on-screen TL corner checked (up to 16) reproduces the game's projection of its model vertex.
static volatile LONG shineDrawn = 0, shineRefused = 0;
static void SoftwareStates(IDirect3DDevice7* device, char* out, size_t n) {   // diagnostic: the draw's blend and depth states
    DWORD b = 0, sb = 0, db = 0, z = 0, zw = 0, zf = 0, at = 0, cull = 0;
    device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &b); device->GetRenderState(D3DRENDERSTATE_SRCBLEND, &sb);
    device->GetRenderState(D3DRENDERSTATE_DESTBLEND, &db); device->GetRenderState(D3DRENDERSTATE_ZENABLE, &z);
    device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zw); device->GetRenderState(D3DRENDERSTATE_ZFUNC, &zf);
    device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &at); device->GetRenderState(D3DRENDERSTATE_CULLMODE, &cull);
    snprintf(out, n, "\"states\":[%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu],\"texture\":\"%016llX\"", b, sb, db, z, zw, zf, at, cull,
        static_cast<unsigned long long>(TextureKey(device)));
}
static bool RefuseShine(const char* reason) {
    InterlockedIncrement(&shineRefused);
    if (SoftwareLogNow()) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"software-shine-refused\",\"frame\":%ld,\"reason\":\"%s\"}\n", Frames, reason);
        ReleaseSRWLockExclusive(&LogLock);
    }
    return Refuse(reason);
}
static bool DrawShine(IDirect3DDevice7* device, D3DPRIMITIVETYPE type, DWORD fvf, void* vertices, DWORD count, DWORD indexCount, DWORD flags, HRESULT& result) {
    if (type != D3DPT_TRIANGLELIST || fvf != 0x1c4u || !vertices) return RefuseShine("shine-shape");
    if (foreground::active) return RefuseShine("shine-foreground");
    Primitive p;
    if (!SafeCopy(&p.address, reinterpret_cast<const void*>(0x00f0517c), 4) ||
        !SafeCopy(&p.submesh, reinterpret_cast<const void*>(0x00fa93bc), 4) ||
        !SafeCopy(&p.matrixAddress, reinterpret_cast<const void*>(0x00ea9ea0), 4) ||
        !p.address || !p.submesh || !p.matrixAddress ||
        !SafeCopy(&p.submeshFlags, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.submesh)), 4) ||
        !SafeCopy(p.header, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.address)), sizeof(p.header))) return RefuseShine("shine-unreadable");
    if (p.submeshFlags & 1u) return RefuseShine("shine-skinned");
    memcpy(&p.vertexCount, p.header + 0x10, 4); memcpy(&p.vertexAddress, p.header + 0x14, 4);
    memcpy(&p.triangleCount, p.header + 0x18, 4); memcpy(&p.triangleAddress, p.header + 0x1c, 4);
    p.vertexCount &= 0xffffu;
    if (!p.vertexCount || !p.triangleCount || p.triangleCount > 21845 || !p.vertexAddress || !p.triangleAddress || count < 3 * p.triangleCount)
        return RefuseShine("shine-counts");
    static thread_local std::vector<WORD> modelTris;
    static thread_local std::vector<unsigned char> model, tl, out;
    static thread_local std::vector<WORD> seq;
    const DWORD corners = 3 * p.triangleCount, tlStride = 32, stride = 28;
    try { modelTris.resize(corners); model.resize(size_t(p.vertexCount) * 32); tl.resize(size_t(corners) * tlStride); out.resize(size_t(corners) * stride); seq.resize(corners); }
    catch (...) { return RefuseShine("shine-memory"); }
    if (!SafeCopy(modelTris.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(p.triangleAddress)), size_t(corners) * 2) ||
        !SafeCopy(model.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(p.vertexAddress)), model.size()) ||
        !SafeCopy(tl.data(), vertices, tl.size())) return RefuseShine("shine-unreadable");
    for (WORD v : modelTris) if (v >= p.vertexCount) return RefuseShine("shine-index");
    float m[12];
    if (!SafeCopy(m, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.matrixAddress)), sizeof(m))) return RefuseShine("shine-unreadable");
    for (float v : m) if (!std::isfinite(v)) return RefuseShine("shine-matrix");
    const CpuCamera cpu = CpuCamera::Read();
    if (!cpu.valid) return RefuseShine("shine-camera");
    // TL corner 3k+c must be the game's projection of model vertex triangle[k][c].
    int checked = 0;
    const DWORD step = (std::max)(DWORD(1), corners / 16);
    for (DWORD i = 0; i < corners && checked < 16; i += step) {
        float seen[4]; memcpy(seen, tl.data() + size_t(i) * tlStride, 16);
        if (!(seen[3] > 0) || seen[0] <= .5f || seen[1] <= .5f || seen[0] >= 2 * cpu.halfW - 1.5f || seen[1] >= 2 * cpu.halfH - 1.5f) continue;
        const float* q = reinterpret_cast<const float*>(model.data() + size_t(modelTris[i]) * 32);
        float o[3];
        for (int j = 0; j < 3; ++j) o[j] = q[0] * m[j] + q[1] * m[3 + j] + q[2] * m[6 + j] + m[9 + j];
        if (!(o[2] > 0)) return RefuseShine("shine-mismatch");
        const float sx = (o[0] / o[2] + 1) * cpu.halfW, sy = cpu.halfH - cpu.halfH * o[1] / o[2];
        if (std::abs(sx - seen[0]) > .05f || std::abs(sy - seen[1]) > .05f) {
            if (SoftwareLogNow()) {
                AcquireSRWLockExclusive(&LogLock);
                fprintf(LogFile, "{\"event\":\"software-shine-mismatch\",\"frame\":%ld,\"prim\":\"%08lx\",\"corner\":%lu,\"count\":%lu,\"tris\":%lu,\"seen\":[%.2f,%.2f],\"model\":[%.2f,%.2f]}\n",
                    Frames, p.address, i, count, p.triangleCount, seen[0], seen[1], sx, sy);
                ReleaseSRWLockExclusive(&LogLock);
            }
            return RefuseShine("shine-mismatch");
        }
        ++checked;
    }
    if (!checked) return RefuseShine("shine-unchecked");
    for (DWORD i = 0; i < corners; ++i) {
        unsigned char* d = out.data() + size_t(i) * stride;
        memcpy(d, model.data() + size_t(modelTris[i]) * 32, 12);        // model xyz
        memcpy(d + 12, tl.data() + size_t(i) * tlStride + 16, 16);      // diffuse, specular, uv
        seq[i] = WORD(i);
    }
    D3DMATRIX world = {};
    {
        float* o = &world._11;
        for (int r = 0; r < 4; ++r) {
            float row[3] = {m[r * 3] / cpu.cotX, m[r * 3 + 1] / cpu.cotY, m[r * 3 + 2]};
            if (r == 3) for (int k = 0; k < 3; ++k) row[k] -= cpu.t[k];
            for (int j = 0; j < 3; ++j) o[r * 4 + j] = row[0] * cpu.inv[j] + row[1] * cpu.inv[3 + j] + row[2] * cpu.inv[6 + j];
            o[r * 4 + 3] = r == 3 ? 1.f : 0.f;
        }
    }
    if (SoftwareLogNow()) {
        std::uint64_t h = 1469598103934665603ull;
        for (DWORD i = 0; i < corners; ++i) h = Fnv(h, out.data() + size_t(i) * stride, 12);
        char st[160]; SoftwareStates(device, st, sizeof(st));
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"software-shine\",\"frame\":%ld,\"prim\":\"%08lx\",\"verts\":%lu,\"tris\":%lu,\"tl_count\":%lu,\"game_indices\":%lu,\"checked\":%d,\"digest\":\"%016llx\",%s}\n",
            Frames, p.address, p.vertexCount, p.triangleCount, count, indexCount, checked, static_cast<unsigned long long>(h), st);
        ReleaseSRWLockExclusive(&LogLock);
    }
    // The glint lies exactly on surfaces already drawn; through the game's TL its depth equalled theirs, through our transform
    // it need not, so it is drawn without writing depth (it adds light, it never occludes).
    D3DMATRIX savedWorld, savedView, savedProjection; DWORD savedLighting = 0, savedZWrite = 0;
    if (FAILED(device->GetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld)) ||
        FAILED(device->GetTransform(D3DTRANSFORMSTATE_VIEW, &savedView)) ||
        FAILED(device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &savedProjection)) ||
        FAILED(device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &savedZWrite)) ||
        FAILED(device->GetRenderState(D3DRENDERSTATE_LIGHTING, &savedLighting))) return RefuseShine("shine-device-query");
    D3DMATRIX view = cpu.View(), projection = cpu.Projection();
    const DWORD outFvf = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1;
    if (SUCCEEDED(device->SetTransform(D3DTRANSFORMSTATE_WORLD, &world)) &&
        SUCCEEDED(device->SetTransform(D3DTRANSFORMSTATE_VIEW, &view)) &&
        SUCCEEDED(reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &projection)) &&
        SUCCEEDED(device->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, FALSE)) &&
        SUCCEEDED(device->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE)))
        result = reinterpret_cast<IndexedFn>(OriginalTable[26])(device, type, outFvf, out.data(), corners, seq.data(), corners, flags);
    else result = E_FAIL;
    device->SetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld);
    device->SetTransform(D3DTRANSFORMSTATE_VIEW, &savedView);
    device->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &savedProjection);
    device->SetRenderState(D3DRENDERSTATE_LIGHTING, savedLighting);
    device->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, savedZWrite);
    if (FAILED(result)) return RefuseShine("shine-device-set");
    InterlockedIncrement(&shineDrawn);
    InterlockedIncrement(&AdaptedCalls);
    return true;
}
// [objects] eyes_log (diagnostic): the creature's whisker strands (camera-facing ribbons built by 0x81C090 from
// 0x84769B, drawn through 0x82F919 with 0x81C5B6 at +0x30) logged as world points (unprojected from the TL buffer).
static void NoteStrand(void* caller, const void* returnSlot, const void* vertices, DWORD count, DWORD fvf) {
    if (!EyesLogNow() || caller != reinterpret_cast<void*>(0x0082f919) || fvf != 0x1c4u || !vertices || count > 64) return;
    DWORD parent = 0, grand = 0;
    SafeCopy(&parent, static_cast<const unsigned char*>(returnSlot) + 0x30, 4);
    SafeCopy(&grand, static_cast<const unsigned char*>(returnSlot) + 0x50, 4);
    if (parent != 0x0081c5b6u) return;
    const CpuCamera cpu = CpuCamera::Read();
    const float nearZ = *reinterpret_cast<const float*>(0x00e839e0);
    if (!cpu.valid) return;
    std::string text;
    char one[96];
    for (DWORD i = 0; i < count; ++i) {
        TLVertex v = {};
        if (!SafeCopy(&v, static_cast<const unsigned char*>(vertices) + size_t(i) * 32, sizeof(v)) || !(v.rhw > 0)) return;
        const float z = nearZ / v.rhw, x = (v.x / cpu.halfW - 1) * z, y = (cpu.halfH - v.y) / cpu.halfH * z;
        const float pv[3] = {x / cpu.cotX - cpu.t[0], y / cpu.cotY - cpu.t[1], z - cpu.t[2]};
        float w[3];
        for (int j = 0; j < 3; ++j) w[j] = pv[0] * cpu.inv[j] + pv[1] * cpu.inv[3 + j] + pv[2] * cpu.inv[6 + j];
        snprintf(one, sizeof(one), "%s[%.4f,%.4f,%.4f]", i ? "," : "", w[0], w[1], w[2]);
        text += one;
    }
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"strand\",\"frame\":%ld,\"grand\":\"%08lx\",\"count\":%lu,\"v\":[%s]}\n", Frames, grand, count, text.c_str());
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
// [objects] ground_rewritten_log: every vertex of a rewritten ground-fitted draw (see groundRewritten).
static void LogRewritten(const Primitive& p, const unsigned char* model, const unsigned char* tl, const float* m, bool mismatch) {
    DWORD object = 0;
    SafeCopy(&object, reinterpret_cast<const void*>(0x00ea1ae8), 4);
    static std::unordered_map<DWORD, LONG> last;
    const LONG camera = bw_capture::CameraFrameNow();
    auto it = last.find(object);
    if (!DumpNow && it != last.end() && camera - it->second < 600) return;
    if (last.size() > 256) return;
    last[object] = camera;
    DWORD next = 0;
    SafeCopy(&next, reinterpret_cast<const void*>(0x00f0517c + 4), 4);
    const DWORD start = next - 4 * p.vertexCount;
    float om[12] = {}, scale = 0;
    if (object) { SafeCopy(om, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 0x14), sizeof(om)); SafeCopy(&scale, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 0x44), 4); }
    std::string text;
    char one[256];
    for (DWORD i = 0; i < p.vertexCount; ++i) {
        float q[5] = {}, t[8] = {}, off = 0; DWORD code = 0;
        SafeCopy(q, model + size_t(i) * 32, 20); SafeCopy(t, tl + size_t(i) * 32, 32);
        SafeCopy(&code, reinterpret_cast<const void*>(0x00e3b5e0 + 4 * i), 4);
        SafeCopy(&off, reinterpret_cast<const void*>(static_cast<uintptr_t>(start + 4 * i)), 4);
        snprintf(one, sizeof(one), "%s[%.4f,%.4f,%.4f,%.4f,%.4f,%.2f,%.2f,%.5f,%.6f,%.4f,%.4f,%lu,%.4f]", i ? "," : "",
            q[0], q[1], q[2], q[3], q[4], t[0], t[1], t[2], t[3], t[6], t[7], code, off);
        text += one;
    }
    char header[0x28 * 2 + 1] = {};
    for (int k = 0; k < 0x28; ++k) snprintf(header + 2 * k, 3, "%02x", p.header[k]);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"ground-rewritten-verts\",\"frame\":%ld,\"camera\":%ld,\"object\":\"%08lx\",\"prim\":\"%08lx\",\"mismatch\":%d,\"header\":\"%s\",\"scale\":%.4f,"
        "\"object_matrix\":[%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.3f,%.3f,%.3f],\"view_matrix\":[%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.4f,%.4f,%.4f],"
        "\"v\":[%s]}\n", Frames, camera, object, p.address, mismatch ? 1 : 0, header, scale,
        om[0], om[1], om[2], om[3], om[4], om[5], om[6], om[7], om[8], om[9], om[10], om[11],
        m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], text.c_str());
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
// [objects] object_tint (see objectTint).
namespace object_tint {
// The colour the game's renderer starts this primitive's TL colour from (BGRA as D3D colours): [0xC37D8C], times the
// primitive's own colour when its +0x08 is 0 (0x7ACF70, per channel, /255).
static DWORD ColourOf(const Primitive& p, DWORD* global = nullptr) {
    DWORD c = 0xffffffffu;
    SafeCopy(&c, reinterpret_cast<const void*>(0x00c37d8c), 4);
    if (global) *global = c;
    DWORD own = 0, flag = 0;
    memcpy(&flag, p.header + 8, 4); memcpy(&own, p.header + 0x0c, 4);
    if (flag) return c;
    DWORD e = 0;
    for (int k = 0; k < 4; ++k) e |= DWORD(((c >> (8 * k)) & 0xffu) * ((own >> (8 * k)) & 0xffu) / 255u) << (8 * k);
    return e;
}
// The scene's light colour: [0xC37D8C] is not a pure object colour but the light on the object x its brightness x its
// own tint (launch eyelid-el1, Land 1 day: the creature body, houses, trees ffedffff or a dimmer grey of that hue; the
// eyelids ffb26020/ffa56020, wheat fields fe92ae58..; nothing else off that hue). L = the per-channel maximum of the
// colour over the previous bridge frame's object draws; a draw's tint is its colour / L.
static LONG lightFrame = -1;
static unsigned lightNext[3] = {}, light[3] = {};
static DWORD Note(const Primitive& p) {
    if (!objectTint) return 0xffffffffu;
    const LONG f = Frames;
    if (f != lightFrame) { lightFrame = f; for (int k = 0; k < 3; ++k) { light[k] = lightNext[k]; lightNext[k] = 0; } }
    const DWORD c = ColourOf(p);
    for (int k = 0; k < 3; ++k) lightNext[k] = (std::max)(lightNext[k], unsigned((c >> (8 * k)) & 0xffu));
    return c;
}
// The tint for this draw (BGR as D3D colours, alpha 255), or white when its colour has the scene light's hue
// (min/max of colour/L at or above objectTintHue) or the light is unknown.
static DWORD TintOf(const Primitive& p, bool allowChar = false, DWORD knownColour = 0, bool haveKnown = false) {
    const DWORD c = haveKnown ? knownColour : ColourOf(p);
    float r[3], hi = 0.f, lo = 1e9f;
    for (int k = 0; k < 3; ++k) {
        if (light[k] < 32) return 0xffffffffu;
        r[k] = (std::min)(1.f, float((c >> (8 * k)) & 0xffu) / float(light[k]));
        hi = (std::max)(hi, r[k]); lo = (std::min)(lo, r[k]);
    }
    if (hi <= 0.f) return 0xffffffffu;
    if (lo / hi >= objectTintHue) {
        if (!allowChar || !buildingChar || hi >= buildingCharThreshold) return 0xffffffffu;
        const float s = (std::max)(0.20f, hi / buildingCharThreshold);
        const DWORD v = DWORD(std::lround(s * 255.f));
        return 0xff000000u | (v << 16) | (v << 8) | v;
    }
    DWORD t = 0xff000000u;
    for (int k = 0; k < 3; ++k) t |= DWORD(std::lround(r[k] * 255.f)) << (8 * k);
    return t;
}
static bool Now() {
    if (!objectTint || BWTourGameColour) return false;
    if (objectTintAlternate > 0 && ((bw_capture::CameraFrameNow() / objectTintAlternate) & 1)) return false;
    return true;
}
struct Scope {
    IDirect3DDevice7* d = nullptr; DWORD tf = 0, a1 = 0, a2 = 0;
    // Points stage 0's DIFFUSE argument at TFACTOR = colour (rgb; alpha 255) for one draw.
    bool Set(IDirect3DDevice7* device, DWORD colour, bool allowCurrent=false) {
        if ((colour & 0xffffffu) == 0xffffffu) return false;
        DWORD op = 0;
        if (FAILED(device->GetTextureStageState(0, D3DTSS_COLOROP, &op)) || FAILED(device->GetTextureStageState(0, D3DTSS_COLORARG1, &a1)) ||
            FAILED(device->GetTextureStageState(0, D3DTSS_COLORARG2, &a2)) || FAILED(device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &tf))) return false;
        if (op != D3DTOP_MODULATE && op != D3DTOP_MODULATE2X && op != D3DTOP_MODULATE4X) return false;
        const bool first = (a1 & D3DTA_SELECTMASK) == D3DTA_DIFFUSE && !(a1 & ~DWORD(D3DTA_SELECTMASK));
        const bool second = a2 == D3DTA_DIFFUSE || (allowCurrent && a2 == D3DTA_CURRENT);
        if (!first && !second) return false;
        DWORD mark = 0xff000000u | (colour & 0xffffffu);
        if ((mark & 0xffff0000u) == 0xfffe0000u) mark |= 0x00ff0000u;   // never read as a bridge mark (0xFFFEFBnn, 0xFFFEFCnn, 0xFFFEFDnn)
        device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, mark);
        if (first) device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
        else device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_TFACTOR);
        d = device;
        InterlockedIncrement(&objectTinted);
        return true;
    }
    ~Scope() {
        if (!d) return;
        d->SetTextureStageState(0, D3DTSS_COLORARG1, a1); d->SetTextureStageState(0, D3DTSS_COLORARG2, a2);
        d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, tf);
    }
};
// [objects] object_tint_log: one line per (primitive, object colour) in the camera frames given.
static void Log(IDirect3DDevice7* device, const Primitive& p, int kind, bool skinnedDraw, const unsigned char* tl, bool neutralDraw, bool applied) {
    if (!LogFile || objectTintLogFrom > objectTintLogTo) return;
    const LONG camera = bw_capture::CameraFrameNow();
    if (camera < objectTintLogFrom || camera > objectTintLogTo) return;
    DWORD global = 0;
    const DWORD colour = ColourOf(p, &global);
    static std::unordered_set<std::uint64_t> seen;
    static SRWLOCK lock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lock);
    const bool fresh = seen.size() < 20000 && seen.insert((std::uint64_t(p.address) << 32) ^ colour ^ (std::uint64_t(applied) << 63)).second;
    ReleaseSRWLockExclusive(&lock);
    if (!fresh) return;
    double s[3] = {}; DWORD n = 0;
    for (DWORD i = 0; i < p.vertexCount; i += 1 + p.vertexCount / 64) {
        unsigned char c[4];
        if (!SafeCopy(c, tl + size_t(i) * 32 + 16, 4)) continue;
        s[0] += c[2]; s[1] += c[1]; s[2] += c[0]; ++n;
    }
    DWORD op = 0, a1 = 0, a2 = 0, tf = 0, object = 0, flag = 0, own = 0;
    device->GetTextureStageState(0, D3DTSS_COLOROP, &op); device->GetTextureStageState(0, D3DTSS_COLORARG1, &a1);
    device->GetTextureStageState(0, D3DTSS_COLORARG2, &a2); device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &tf);
    SafeCopy(&object, reinterpret_cast<const void*>(0x00ea1ae8), 4);
    memcpy(&flag, p.header + 8, 4); memcpy(&own, p.header + 0x0c, 4);
    const std::uint64_t texture = TextureKey(device);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"object-tint\",\"camera\":%ld,\"kind\":%d,\"skinned\":%d,\"object\":\"%08lx\",\"prim\":\"%08lx\",\"verts\":%lu,\"tris\":%lu,\"texture\":\"%016llX\",\"global\":\"%08lx\",\"prim8\":\"%08lx\",\"prim_colour\":\"%08lx\",\"colour\":\"%08lx\",\"tl\":[%.1f,%.1f,%.1f],\"op\":%lu,\"arg1\":%lu,\"arg2\":%lu,\"tfactor\":\"%08lx\",\"neutral\":%d,\"applied\":%d}\n",
        camera, kind, skinnedDraw ? 1 : 0, object, p.address, p.vertexCount, p.triangleCount, static_cast<unsigned long long>(texture), global, flag, own, colour,
        n ? s[0] / n : 0., n ? s[1] / n : 0., n ? s[2] / n : 0., op, a1, a2, tf, neutralDraw ? 1 : 0, applied ? 1 : 0);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
}  // namespace object_tint
namespace site_ghost {
static bool Now() {
    if (!siteGhost || BWTourGameColour) return false;
    return siteGhostFrom <= 0 || bw_capture::CameraFrameNow() >= siteGhostFrom;
}
// The draw's state: blended the standard way (SRCALPHA / INVSRCALPHA) and the TL vertex alpha (min, max, mean).
struct State { bool blended = false; DWORD lo = 255, hi = 0, mean = 255; };
static State Read(IDirect3DDevice7* device, const unsigned char* tl, DWORD n, int knownBlend = -1, bool needAlpha = false) {
    State s;
    DWORD blend = 0, src = 0, dst = 0;
    const bool blendOn = knownBlend >= 0 ? (knownBlend != 0) : (SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) && blend != 0);
    s.blended = blendOn &&
        SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src)) && src == D3DBLEND_SRCALPHA &&
        SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst)) && dst == D3DBLEND_INVSRCALPHA;
    if (!s.blended && !needAlpha) { s.lo = s.hi = s.mean = 255; return s; }
    static thread_local std::vector<unsigned char> tlCopy;
    tlCopy.resize(size_t(n) * 32);
    const bool bulkOk = n > 0 && SafeCopy(tlCopy.data(), tl, tlCopy.size());
    std::uint64_t sum = 0; DWORD count = 0;
    for (DWORD i = 0; i < n; ++i) {
        unsigned char a = 255;
        if (bulkOk) a = tlCopy[size_t(i) * 32 + 19];
        else if (!SafeCopy(&a, tl + size_t(i) * 32 + 19, 1)) continue;   // TL diffuse (BGRA) at +16: alpha at +19
        s.lo = (std::min)(s.lo, DWORD(a)); s.hi = (std::max)(s.hi, DWORD(a)); sum += a; ++count;
    }
    if (count) s.mean = DWORD((sum + count / 2) / count);
    else s.lo = s.hi = 255;
    return s;
}
static bool IsGhost(const State& s) { return s.blended && s.mean < 255; }
// Stage 0's alpha DIFFUSE argument pointed at TFACTOR, whose alpha is the draw's mean vertex alpha, for one draw.
struct Scope {
    IDirect3DDevice7* d = nullptr; DWORD tf = 0, a1 = 0, a2 = 0;
    bool Set(IDirect3DDevice7* device, DWORD alpha) {
        DWORD op = 0, c1 = 0, c2 = 0;
        if (FAILED(device->GetTextureStageState(0, D3DTSS_ALPHAOP, &op)) || FAILED(device->GetTextureStageState(0, D3DTSS_ALPHAARG1, &a1)) ||
            FAILED(device->GetTextureStageState(0, D3DTSS_ALPHAARG2, &a2)) || FAILED(device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &tf)) ||
            FAILED(device->GetTextureStageState(0, D3DTSS_COLORARG1, &c1)) || FAILED(device->GetTextureStageState(0, D3DTSS_COLORARG2, &c2))) return false;
        auto isDiffuse = [](DWORD a) { return (a & D3DTA_SELECTMASK) == D3DTA_DIFFUSE && !(a & ~DWORD(D3DTA_SELECTMASK)); };
        bool first = false, second = false;
        if (op == D3DTOP_MODULATE || op == D3DTOP_MODULATE2X || op == D3DTOP_MODULATE4X) { first = isDiffuse(a1); second = !first && isDiffuse(a2); }
        else if (op == D3DTOP_SELECTARG1) first = isDiffuse(a1);
        else if (op == D3DTOP_SELECTARG2) second = isDiffuse(a2);
        if (!first && !second) return false;
        // The colour keeps a texture factor that a colour argument reads ([objects] object_tint); else white.
        const bool colourReads = (c1 & D3DTA_SELECTMASK) == D3DTA_TFACTOR || (c2 & D3DTA_SELECTMASK) == D3DTA_TFACTOR;
        const DWORD rgb = colourReads ? (tf & 0xffffffu) : 0xffffffu;
        device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, (alpha << 24) | rgb);   // alpha < 255: never a bridge mark
        if (first) device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
        else device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_TFACTOR);
        d = device;
        InterlockedIncrement(&siteGhosted);
        return true;
    }
    ~Scope() {
        if (!d) return;
        d->SetTextureStageState(0, D3DTSS_ALPHAARG1, a1); d->SetTextureStageState(0, D3DTSS_ALPHAARG2, a2);
        d->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, tf);
    }
};
static void Log(IDirect3DDevice7* device, const Primitive& p, int kind, const State& s, int applied) {
    const LONG camera = bw_capture::CameraFrameNow();
    if (!LogFile || camera < siteGhostLogFrom || camera > siteGhostLogTo) return;
    if (!s.blended && s.lo == 255) {
        DWORD blend = 0;
        if (FAILED(device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) || !blend) return;
    }
    static std::unordered_set<std::uint64_t> seen;
    static SRWLOCK lock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lock);
    const bool fresh = seen.size() < 20000 && seen.insert((std::uint64_t(p.address) << 32) ^ (std::uint64_t(s.mean >> 3) << 8) ^ std::uint64_t(applied & 0xff)).second;
    ReleaseSRWLockExclusive(&lock);
    if (!fresh) return;
    DWORD blend = 0, src = 0, dst = 0, zw = 0, at = 0, aref = 0, cop = 0, c1 = 0, c2 = 0, aop = 0, a1 = 0, a2 = 0, tf = 0, object = 0, colour = 0;
    device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend); device->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src);
    device->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst); device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zw);
    device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &at); device->GetRenderState(D3DRENDERSTATE_ALPHAREF, &aref);
    device->GetTextureStageState(0, D3DTSS_COLOROP, &cop); device->GetTextureStageState(0, D3DTSS_COLORARG1, &c1); device->GetTextureStageState(0, D3DTSS_COLORARG2, &c2);
    device->GetTextureStageState(0, D3DTSS_ALPHAOP, &aop); device->GetTextureStageState(0, D3DTSS_ALPHAARG1, &a1); device->GetTextureStageState(0, D3DTSS_ALPHAARG2, &a2);
    device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &tf);
    SafeCopy(&object, reinterpret_cast<const void*>(0x00ea1ae8), 4);
    SafeCopy(&colour, reinterpret_cast<const void*>(0x00c37d8c), 4);
    DWORD build = 0; SafeCopy(&build, reinterpret_cast<const void*>(0x00fa93c0), 4);
    const std::uint64_t texture = TextureKey(device);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"site-ghost\",\"camera\":%ld,\"kind\":%d,\"object\":\"%08lx\",\"prim\":\"%08lx\",\"sub_flags\":\"%08lx\",\"fa93c0\":\"%08lx\",\"verts\":%lu,\"tris\":%lu,\"texture\":\"%016llX\",\"blend\":%lu,\"src\":%lu,\"dst\":%lu,\"zwrite\":%lu,\"alpha_test\":%lu,\"aref\":%lu,\"colorop\":%lu,\"c1\":%lu,\"c2\":%lu,\"alphaop\":%lu,\"a1\":%lu,\"a2\":%lu,\"tfactor\":\"%08lx\",\"object_colour\":\"%08lx\",\"alpha\":[%lu,%lu,%lu],\"ghost\":%d,\"applied\":%d}\n",
        camera, kind, object, p.address, p.submeshFlags, build, p.vertexCount, p.triangleCount, static_cast<unsigned long long>(texture), blend, src, dst, zw, at, aref, cop, c1, c2, aop, a1, a2, tf, colour,
        s.lo, s.hi, s.mean, IsGhost(s) ? 1 : 0, applied);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
}  // namespace site_ghost
static bool Draw(int kind, IDirect3DDevice7* device, D3DPRIMITIVETYPE type, DWORD fvf, void* vertices, DWORD count,
        WORD* indices, DWORD indexCount, DWORD flags, HRESULT& result) {
    (void)indices;
    if (kind == 4) return DrawEyes(device, type, fvf, vertices, count, indexCount, flags, result);
    if (kind == 5) return DrawEyes(device, type, fvf, vertices, count, indexCount, flags, result, true);   // [interior] room_whole
    if (kind == 6) return DrawShine(device, type, fvf, vertices, count, indexCount, flags, result);       // [objects] software_whole
    if (type != D3DPT_TRIANGLELIST || fvf != 0x1c4u || vertices != reinterpret_cast<void*>(0x00e437e0)) return Refuse("objects-shape");
    Primitive p;
    if (!SafeCopy(&p.address, reinterpret_cast<const void*>(0x00f0517c), 4) ||
        !SafeCopy(&p.submesh, reinterpret_cast<const void*>(0x00fa93bc), 4) ||
        !SafeCopy(&p.matrixAddress, reinterpret_cast<const void*>(0x00ea9ea0), 4) ||
        !p.address || !p.submesh || !p.matrixAddress ||
        !SafeCopy(&p.submeshFlags, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.submesh)), 4) ||
        !SafeCopy(p.header, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.address)), sizeof(p.header))) return Refuse("objects-unreadable");
    // Route 3 (the Hand's renderer) always skins by vertex group.
    const bool isSkinned = (p.submeshFlags & 1u) != 0 || kind == 3;
    if (isSkinned && (!skinnedWhole || (kind != 1 && kind != 3))) { InterlockedIncrement(&skinned); return false; }
    perf_sections::Section perfSkin(isSkinned ? perf_sections::Skinned : perf_sections::Objects);
    if (isSkinned && hideSkinned) { result = S_OK; return true; }
    memcpy(&p.vertexCount, p.header + 0x10, 4); memcpy(&p.vertexAddress, p.header + 0x14, 4);
    memcpy(&p.triangleCount, p.header + 0x18, 4); memcpy(&p.triangleAddress, p.header + 0x1c, 4);
    p.vertexCount &= 0xffffu;
    p.twoSided = (p.header[5] & 1) != 0;
    const DWORD tintColour = object_tint::Note(p);   // [objects] object_tint: the scene light from every object draw
    if (!p.vertexCount || p.vertexCount > count || !p.triangleCount || p.triangleCount > 21845 || !p.vertexAddress || !p.triangleAddress)
        return Refuse("objects-counts");
    const auto* model = reinterpret_cast<const unsigned char*>(static_cast<uintptr_t>(p.vertexAddress));
    // [forest] trees: a big forest's shells are hidden and drawn as trees. Checked before the
    // uv test: the game also draws the shells from its sorted translucent flush, whose
    // transformed buffer does not hold this primitive's uvs (those draws were refused and
    // reached Remix on the old path, covering the trees).
    float m[12] = {};
    bool haveMatrix = false;
    D3DMATRIX preWorld = {};
    bool havePreWorld = false;
    if (!isSkinned && (kind == 1 || kind == 2) && forest_trees::enabled) {
        const CachedCamera& fcam = CachedCpuCamera();
        const CpuCamera& fc = fcam.cpu;
        if (fc.valid && SafeCopy(m, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.matrixAddress)), sizeof(m))) {
            haveMatrix = true;
            float* o = &preWorld._11;
            for (int r = 0; r < 4; ++r) {
                float row[3] = {m[r * 3] / fc.cotX, m[r * 3 + 1] / fc.cotY, m[r * 3 + 2]};
                if (r == 3) for (int k = 0; k < 3; ++k) row[k] -= fc.t[k];
                for (int j = 0; j < 3; ++j) o[r * 4 + j] = row[0] * fc.inv[j] + row[1] * fc.inv[3 + j] + row[2] * fc.inv[6 + j];
                o[r * 4 + 3] = r == 3 ? 1.f : 0.f;
            }
            havePreWorld = true;
            if (forest_trees::Handle(device, p.address, p.submesh, preWorld, fc, result)) return true;
        }
    }
    const auto* tl = static_cast<const unsigned char*>(vertices);
    // The TL buffer must hold this primitive: vertex i's uv is model vertex i's, copied unchanged.
    bool tlUv = false;   // [objects] skinned_tl_uv: UVs differ, the posed projection check decides
    // [objects] ground_rewritten: a ground-fitted primitive with rewritten uv (or of a material type seen so).
    DWORD materialType = 0;
    memcpy(&materialType, p.header, 4);
    const bool rewrittenOn = kind == 2 && !isSkinned && GroundRewrittenNow();
    bool rewritten = rewrittenOn && rewrittenPrims.count(p.address) != 0, rewrittenMismatch = false;
    bool uvTake = false;   // [objects] uv_rewritten: a rigid object with the game's rewritten uv (projection check below)
    for (DWORD i : {DWORD(0), p.vertexCount / 2, p.vertexCount - 1}) {
        DWORD a[2] = {}, b[2] = {};
        if (!SafeCopy(a, model + i * 32 + 12, 8) || !SafeCopy(b, tl + i * 32 + 24, 8)) return Refuse("objects-unreadable");
        if (a[0] != b[0] || a[1] != b[1]) {
            if (isSkinned && skinnedTlUv) { tlUv = true; break; }
            if (rewrittenOn) { tlUv = true; rewritten = true; rewrittenMismatch = true; break; }
            if (!isSkinned && kind == 1 && (UvRewrittenNow() || softwareWhole)) { tlUv = true; uvTake = true; break; }   // software_whole: as uv_rewritten
            if (LogThisFrame(Frames) && LogFile) {
                float fa[2], fb[2]; memcpy(fa, a, 8); memcpy(fb, b, 8);
                AcquireSRWLockExclusive(&LogLock);
                fprintf(LogFile, "{\"event\":\"objects-refused-uv\",\"frame\":%ld,\"prim\":\"%08lx\",\"skinned\":%d,\"kind\":%d,\"verts\":%lu,\"tl_count\":%lu,\"vertex\":%lu,\"model_uv\":[%.4f,%.4f],\"tl_uv\":[%.4f,%.4f]}\n",
                    Frames, p.address, isSkinned ? 1 : 0, kind, p.vertexCount, count, i, fa[0], fa[1], fb[0], fb[1]);
                fflush(LogFile);
                ReleaseSRWLockExclusive(&LogLock);
            }
            return Refuse("objects-not-this-primitive");
        }
    }
    if (rewritten) tlUv = true;
    // Background objects (sky dome, sun, moon: drawn beyond the 5000 far plane)
    // keep the old path, which renders them as sky.
    float rhw0 = 0;
    if (SafeCopy(&rhw0, tl + 12, 4) && rhw0 > 0 && *reinterpret_cast<const float*>(0x00e839e0) / rhw0 > 6000.f) return false;
    // [objects] skinned_replace_dir: a replacement mesh skinned with this draw's bones instead.
    if (kind == 3) hand_probe::States(device, p.vertexCount, bw_capture::CameraFrameNow());
    // [objects] figure_light: a living thing at night marked with the game's own lighting of it (both routes below).
    figure_light::Scope figureMark;
    // Route 3 too: the creature is drawn by the Hand's renderer (0x84C3C0); the Hand itself and the advisors (drawn after
    // the depth-reset quad) are left out.
    DWORD skinnedObject = 0;
    bool haveSkinnedObject = false;
    if (isSkinned && figure_light::on && (kind == 1 || (kind == 3 && !skinned_replace::IsHand(p.address) && !foreground::active))) {
        SafeCopy(&skinnedObject, reinterpret_cast<const void*>(0x00ea1ae8), 4);
        haveSkinnedObject = true;
        figureMark.Set(device, figure_light::MarkFor(skinnedObject, tl, p.vertexCount));
        figure_light::LogBox(skinnedObject, kind, tl, p.vertexCount);
    }
    // [interior] figure_matte (InteriorLook.inc): the advisors indoors (skinned, drawn by the Hand's renderer, not the Hand) carry
    // texture factor 0xFFFEFDF8 for the renderer's rtx.bwMarkedSpecular. Not in the 2001 frame ('colour game').
    figure_light::Scope matteMark;
    if (isSkinned && kind == 3 && interior::Inside() && interior::look->figureMatte && !BWTourGameColour && !skinned_replace::IsHand(p.address))
        matteMark.Set(device, 0xFFFEFDF8u);
    // [objects] object_tint: the game's object colour as the draw's texture factor (skinned here, rigid below).
    object_tint::Scope tintMark;
    if (isSkinned) {
        if ((objectTint & 2) && neutral && object_tint::Now() && !figureMark.d && !matteMark.d) tintMark.Set(device, object_tint::TintOf(p, false, tintColour, true));
        object_tint::Log(device, p, kind, true, tl, neutral, tintMark.d != nullptr);
    }
    // Tour key 'colour game' (the 2001 frame): the original model, not a bridge-drawn replacement (26 Nov 2026; the replacement
    // was drawn with the neutral colour, so the "2001" tiger was the relit replacement).
    skinned_replace::worldBones = extraRoute;
    if (isSkinned && !BWTourGameColour && skinned_replace::TryDraw(kind, device, type, flags, p.address, p.header, model, vertices, result, skinnedObject, haveSkinnedObject)) {
        // [interior] figure_lights (18 Dec 2026): a replaced skinned model indoors (the advisors' sculpts) is a figure too,
        // boxed as drawn (the gathering further down is never reached for it). Not the Hand, as before its replacement.
        if (skinned_replace::drawnBoxValid && interior::Inside() && interior::look->figureLights > 0 && interior::figuresNow.size() < 32 &&
            !(kind == 3 && skinned_replace::IsHand(p.address))) {
            interior::Figure f = {{skinned_replace::drawnBox[0], skinned_replace::drawnBox[1], skinned_replace::drawnBox[2]},
                                  {skinned_replace::drawnBox[3], skinned_replace::drawnBox[4], skinned_replace::drawnBox[5]}};
            bool compact = true;
            for (int j = 0; j < 3; ++j) compact = compact && f.hi[j] - f.lo[j] <= 2.f * interior::look->figureMax;
            if (compact) {
                IDirectDrawSurface7* texture = nullptr;
                if (SUCCEEDED(device->GetTexture(0, &texture)) && texture) { TextureMean(texture, f.tex); texture->Release(); }
                f.w = float(p.vertexCount ? p.vertexCount : 1);
                interior::figuresNow.push_back(f);
                static std::unordered_map<DWORD, LONG> repFigLogged;
                LONG& last = repFigLogged[p.address];
                if (LogFile && (last == 0 || Frames - last >= 300)) {
                    last = Frames;
                    AcquireSRWLockExclusive(&LogLock);
                    fprintf(LogFile, "{\"event\":\"interior-figure-draw\",\"frame\":%ld,\"camera\":%ld,\"prim\":\"%08lx\",\"kind\":%d,\"route\":\"replacement\",\"centre\":[%.1f,%.1f,%.1f],\"half\":%.2f,\"tex\":[%.3f,%.3f,%.3f,%.3f]}\n",
                        Frames, bw_capture::CameraFrameNow(), p.address, kind, .5f * (f.lo[0] + f.hi[0]), .5f * (f.lo[1] + f.hi[1]), .5f * (f.lo[2] + f.hi[2]),
                        .5f * (std::max)(f.hi[0] - f.lo[0], (std::max)(f.hi[1] - f.lo[1], f.hi[2] - f.lo[2])), f.tex[0], f.tex[1], f.tex[2], f.tex[3]);
                    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
                }
            }
        }
        return true;
    }
    if (!haveMatrix && !SafeCopy(m, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.matrixAddress)), sizeof(m))) return Refuse("objects-unreadable");
    if (rewritten && groundRewrittenLog && LogFile) LogRewritten(p, model, tl, m, rewrittenMismatch);
    // Skinned: every vertex through its bone into scaled view space.
    static thread_local std::vector<float> skinnedView;
    bool rigidSkin = false;
    // Route 3: bone x camera (row vectors, 4x3: rows 0-2 rotation, row 3 translation).
    float handCamera[12] = {};
    if (kind == 3 && !SafeCopy(handCamera, reinterpret_cast<const void*>(0x00ea9e40), sizeof(handCamera))) return Refuse("objects-unreadable");
    auto boneToView = [&](float b[12]) {
        if (kind != 3) return;
        float r[12];
        for (int row = 0; row < 4; ++row)
            for (int j = 0; j < 3; ++j)
                r[row * 3 + j] = b[row * 3] * handCamera[j] + b[row * 3 + 1] * handCamera[3 + j] + b[row * 3 + 2] * handCamera[6 + j] + (row == 3 ? handCamera[9 + j] : 0.f);
        memcpy(b, r, sizeof(r));
    };
    float rootView[12] = {};   // [objects] skinned_root_space: the first group's bone in view space
    bool haveRoot = false;
    // [objects] skinned_mirror: the sign of the camera's (scaled view) determinant; a bone of the other sign mirrors.
    static thread_local std::vector<unsigned char> mirrored;
    static thread_local std::vector<WORD> groupOfVertex;
    static thread_local std::vector<float> groupBone;   // 12 floats per group: the bone in the game's scaled view space
    int groupsSeen = 0, groupsMirrored = 0;
    float cameraDet = 0.f;
    {
        float c[12];
        if (SafeCopy(c, reinterpret_cast<const void*>(0x00ea9e40), sizeof(c)))
            cameraDet = c[0] * (c[4] * c[8] - c[5] * c[7]) - c[1] * (c[3] * c[8] - c[5] * c[6]) + c[2] * (c[3] * c[7] - c[4] * c[6]);
    }
    auto det3 = [](const float* b) { return b[0] * (b[4] * b[8] - b[5] * b[7]) - b[1] * (b[3] * b[8] - b[5] * b[6]) + b[2] * (b[3] * b[7] - b[4] * b[6]); };
    if (isSkinned && skinnedRigid && !tlUv) {   // [objects] skinned_rigid: one bone for the whole submesh
        DWORD groupCount = 0, groupAddress = 0, bones = 0;
        memcpy(&groupCount, p.header + 0x20, 4); memcpy(&groupAddress, p.header + 0x24, 4);
        if (SafeCopy(&bones, reinterpret_cast<const void*>(0x00e9fe48), 4) && bones && groupAddress && groupCount && groupCount <= 4096) {
            int bone = -1; bool one = true; DWORD covered = 0;
            for (DWORD g = 0; g < groupCount && one; ++g) {
                WORD group[2] = {};
                if (!SafeCopy(group, reinterpret_cast<const void*>(static_cast<uintptr_t>(groupAddress) + 4 * g), 4)) { one = false; break; }
                if (!group[0]) continue;
                if (bone < 0) bone = group[1]; else if (bone != group[1]) one = false;
                covered += group[0];
            }
            float b[12];
            if (one && bone >= 0 && covered >= p.vertexCount &&
                SafeCopy(b, reinterpret_cast<const void*>(static_cast<uintptr_t>(bones) + 48u * DWORD(bone)), sizeof(b))) {
                boneToView(b);
                memcpy(m, b, sizeof(m));
                rigidSkin = true;
                InterlockedIncrement(&skinnedRigidDrawn);
            }
        }
    }
    if (isSkinned && !rigidSkin) {
        DWORD groupCount = 0, groupAddress = 0, bones = 0;
        memcpy(&groupCount, p.header + 0x20, 4); memcpy(&groupAddress, p.header + 0x24, 4);
        if (!SafeCopy(&bones, reinterpret_cast<const void*>(0x00e9fe48), 4) || !bones || !groupAddress || !groupCount || groupCount > 4096)
            return Refuse("objects-skin-groups");
        static thread_local std::vector<unsigned char> skinModelBuf;
        try { skinnedView.assign(size_t(p.vertexCount) * 3, 0.f); mirrored.assign(p.vertexCount, 0); groupOfVertex.assign(p.vertexCount, 0); groupBone.assign(size_t(groupCount) * 12, 0.f); skinModelBuf.resize(size_t(p.vertexCount) * 32); } catch (...) { return Refuse("objects-memory"); }
        if (!SafeCopy(skinModelBuf.data(), model, skinModelBuf.size())) return Refuse("objects-unreadable");
        DWORD v = 0;
        for (DWORD g = 0; g < groupCount && v < p.vertexCount; ++g) {
            WORD group[2] = {};
            float b[12];
            if (!SafeCopy(group, reinterpret_cast<const void*>(static_cast<uintptr_t>(groupAddress) + 4 * g), 4) ||
                !SafeCopy(b, reinterpret_cast<const void*>(static_cast<uintptr_t>(bones) + 48u * group[1]), sizeof(b))) return Refuse("objects-unreadable");
            boneToView(b);
            if (group[0]) {
                // [objects] skinned_root_space: the root is the group bone with the largest |det| (the first
                // group's bone before 22 Nov 2026; a bone scaled toward zero made its inverse huge).
                static thread_local float rootDet = 0.f;
                const float dd = std::abs(det3(b));
                if (!haveRoot || dd > rootDet) { memcpy(rootView, b, sizeof(b)); rootDet = dd; haveRoot = true; }
            }
            const bool flip = group[0] && cameraDet != 0.f && det3(b) * cameraDet < 0.f;
            if (group[0]) { ++groupsSeen; if (flip) ++groupsMirrored; }
            if (flip) for (DWORD i = 0; i < group[0] && v + i < p.vertexCount; ++i) mirrored[v + i] = 1;
            for (DWORD i = 0; i < group[0] && v + i < p.vertexCount; ++i) groupOfVertex[v + i] = WORD((std::min)(g, DWORD(0xffff)));
            memcpy(groupBone.data() + size_t(g) * 12, b, sizeof(b));
            for (DWORD i = 0; i < group[0] && v < p.vertexCount; ++i, ++v) {
                float q[3];
                memcpy(q, skinModelBuf.data() + size_t(v) * 32, 12);
                float* o = skinnedView.data() + size_t(v) * 3;
                for (int j = 0; j < 3; ++j) o[j] = q[0] * b[j] + q[1] * b[3 + j] + q[2] * b[6 + j] + b[9 + j];
                if (!std::isfinite(o[0]) || !std::isfinite(o[1]) || !std::isfinite(o[2])) return Refuse("objects-skin-matrix");
            }
        }
        if (v != p.vertexCount) return Refuse("objects-skin-cover");
        // Creatures: vertices blended toward a partner vertex (primitive +0x28/+0x2C, 23 Nov 2026).
        skinned_replace::ApplyBlends(p.address, skinnedView.data(), p.vertexCount);
    }
    const bool posed = isSkinned && !rigidSkin;   // skinned and moved vertex by vertex (world positions)
    for (float v : m) if (!std::isfinite(v)) return Refuse("objects-matrix");
    const CachedCamera& cam = CachedCpuCamera();
    const CpuCamera& cpu = cam.cpu;
    if (!cpu.valid) return Refuse("objects-camera");
    if (uvTake) {
        // [objects] uv_rewritten: the uv cannot say whether the TL buffer holds this primitive; its projection does.
        int checked = 0;
        for (DWORD i = 0; i < p.vertexCount && checked < 8; i += (std::max)(DWORD(1), p.vertexCount / 16)) {
            DWORD code = 1; TLVertex seen; float q[3];
            if (!SafeCopy(&code, reinterpret_cast<const void*>(0x00e3b5e0 + 4 * i), 4) || !SafeCopy(&seen, tl + size_t(i) * 32, sizeof(seen)) ||
                !SafeCopy(q, model + size_t(i) * 32, 12)) return Refuse("objects-unreadable");
            if (code) continue;
            if (seen.x <= .5f || seen.y <= .5f || seen.x >= 2 * cpu.halfW - 1.5f || seen.y >= 2 * cpu.halfH - 1.5f) continue;
            float o[3];
            for (int j = 0; j < 3; ++j) o[j] = q[0] * m[j] + q[1] * m[3 + j] + q[2] * m[6 + j] + m[9 + j];
            const float sx = o[2] > 0 ? (o[0] / o[2] + 1) * cpu.halfW : -1e9f, sy = o[2] > 0 ? cpu.halfH - cpu.halfH * o[1] / o[2] : -1e9f;
            if (!(std::abs(sx - seen.x) <= .05f && std::abs(sy - seen.y) <= .05f)) { InterlockedIncrement(&uvRewrittenMismatch); return Refuse("objects-not-this-primitive"); }
            ++checked;
        }
        if (checked < 3) return Refuse("objects-not-this-primitive");
        InterlockedIncrement(&uvRewrittenDrawn);
    }
    // M maps to the game's scaled view space (x * cotX, y * cotY: the renderers
    // project with sx = (x / z + 1) * halfW, no cot), so WORLD = M x S^-1 x
    // inverse(V) for row vectors: rotation M3 S^-1 inv, translation (Mt S^-1 - t) inv.
    // Skinned: check the bones against the game's own projection of some
    // unclipped vertices, then world positions (WORLD below is identity).
    static thread_local std::vector<float> skinnedWorld;
    if (posed) {
        int checked = 0;
        for (DWORD i = 0; i < p.vertexCount && checked < 8; i += (std::max)(DWORD(1), p.vertexCount / 16)) {
            DWORD code = 1; TLVertex seen;
            if (!SafeCopy(&code, reinterpret_cast<const void*>(0x00e3b5e0 + 4 * i), 4) || !SafeCopy(&seen, static_cast<const unsigned char*>(vertices) + i * 32, sizeof(seen))) return Refuse("objects-unreadable");
            if (code) continue;
            // The renderers clamp projected x/y to the screen; a vertex on the edge is no test (23 Nov 2026).
            if (seen.x <= .5f || seen.y <= .5f || seen.x >= 2 * cpu.halfW - 1.5f || seen.y >= 2 * cpu.halfH - 1.5f) continue;
            const float* o = skinnedView.data() + size_t(i) * 3;
            if (!(o[2] > 0)) return Refuse("objects-skin-mismatch");
            const float sx = (o[0] / o[2] + 1) * cpu.halfW, sy = cpu.halfH - cpu.halfH * o[1] / o[2];
            // SkinnedCheck.h: handCamera is zero unless the bones come in world space (kind 3).
            if (std::abs(sx - seen.x) > skinned_check::Limit(.05f, handCamera + 9, o[2], cpu.halfW) ||
                std::abs(sy - seen.y) > skinned_check::Limit(.05f, handCamera + 9, o[2], cpu.halfH)) return Refuse("objects-skin-mismatch");
            ++checked;
        }
        if (tlUv && checked < 3) return Refuse("objects-not-this-primitive");
        if (tlUv) InterlockedIncrement(&tlUvDraws);
        try { skinnedWorld.assign(skinnedView.size(), 0.f); } catch (...) { return Refuse("objects-memory"); }
        for (DWORD i = 0; i < p.vertexCount; ++i) {
            const float* o = skinnedView.data() + size_t(i) * 3;
            const float pv[3] = {o[0] / cpu.cotX - cpu.t[0], o[1] / cpu.cotY - cpu.t[1], o[2] - cpu.t[2]};
            for (int j = 0; j < 3; ++j) skinnedWorld[size_t(i) * 3 + j] = pv[0] * cpu.inv[j] + pv[1] * cpu.inv[3 + j] + pv[2] * cpu.inv[6 + j];
        }
    }
    auto viewToWorld = [&](const float* src, D3DMATRIX& dst) {
        dst = {};
        float* o = &dst._11;
        for (int r = 0; r < 4; ++r) {
            float row[3] = {src[r * 3] / cpu.cotX, src[r * 3 + 1] / cpu.cotY, src[r * 3 + 2]};
            if (r == 3) for (int k = 0; k < 3; ++k) row[k] -= cpu.t[k];
            for (int j = 0; j < 3; ++j) o[r * 4 + j] = row[0] * cpu.inv[0 * 3 + j] + row[1] * cpu.inv[1 * 3 + j] + row[2] * cpu.inv[2 * 3 + j];
            o[r * 4 + 3] = r == 3 ? 1.f : 0.f;
        }
    };
    D3DMATRIX world = {};
    float* w = &world._11;
    if (havePreWorld) world = preWorld;
    else viewToWorld(m, world);
    if (posed) { world = {}; world._11 = world._22 = world._33 = world._44 = 1.f; }
    // [objects] temple_replace=1: Option-A continuous 2D architectural morph + spline terrain fit for God Citadels.
    if (!isSkinned && kind == 1 && !BWTourGameColour && !interior::Inside() && !foreground::active &&
        temple_exterior::TryDraw(device, p.vertexCount, p.triangleCount, world, cpu, type, flags, result))
        return true;
    // [forest] trees: a big forest's shells are hidden and drawn as trees.
    // [objects] billboard_static: far-level cards keep the object's own matrix.
    if (billboardStatic && !isSkinned && kind == 1 && p.vertexCount == 4 && p.triangleCount == 2 && (p.submeshFlags >> 28) == 8u) {
        DWORD object = 0; float om[12];
        if (SafeCopy(&object, reinterpret_cast<const void*>(0x00ea1ae8), 4) && object &&
            SafeCopy(om, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 0x14), sizeof(om))) {
            bool finite = true;
            for (float v : om) finite = finite && std::isfinite(v);
            // The card must still be where the game draws it (same position, same size).
            const float sx = std::sqrt(om[0] * om[0] + om[1] * om[1] + om[2] * om[2]), sy = std::sqrt(om[3] * om[3] + om[4] * om[4] + om[5] * om[5]);
            const float wy = std::sqrt(world._21 * world._21 + world._22 * world._22 + world._23 * world._23);
            if (finite && std::abs(om[9] - world._41) < .5f && std::abs(om[10] - world._42) < .5f && std::abs(om[11] - world._43) < .5f &&
                sx > 1e-3f && std::abs(sy - wy) < .05f * (std::max)(wy, 1e-3f)) {
                world = {};
                world._11 = om[0]; world._12 = om[1]; world._13 = om[2];
                world._21 = om[3]; world._22 = om[4]; world._23 = om[5];
                world._31 = om[6]; world._32 = om[7]; world._33 = om[8];
                world._41 = om[9]; world._42 = om[10]; world._43 = om[11]; world._44 = 1.f;
                InterlockedIncrement(&billboardsHeld);
            }
        }
    }
    // [objects] ground_lift: mesh height minus the game's ground under the object.
    float lift = 0.f;
    DWORD liftObject = 0;
    // [objects] foreground_fit: no ground lift for things drawn over everything (the advisors).
    const bool foregroundNoLift = isSkinned && groundLift && foreground::active && foreground::FitNow();
    if (foregroundNoLift) InterlockedIncrement(&foreground::liftSkipped);
    // Not indoors (the land's ground is not under the figure), not the Hand or the advisors (kind 3, foreground).
    if (isSkinned && groundLift && !foregroundNoLift && kind == 1 && !foreground::active && !interior::Inside()) {
        float ox = NAN, oz = NAN, oy = NAN;
        if (SafeCopy(&liftObject, reinterpret_cast<const void*>(0x00ea1ae8), 4) && liftObject) {
            float om[12];
            if (SafeCopy(om, reinterpret_cast<const void*>(static_cast<uintptr_t>(liftObject) + 0x14), sizeof(om))) { ox = om[9]; oy = om[10]; oz = om[11]; }
        }
        if (!std::isfinite(ox) || !std::isfinite(oz) || ox < -100.f || oz < -100.f || ox > 5300.f || oz > 5300.f) {
            // The draw's centre in world space.
            float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
            for (DWORD i = 0; i < p.vertexCount; ++i) {
                float q[3];
                if (posed) memcpy(q, skinnedWorld.data() + size_t(i) * 3, 12);
                else {
                    float mq[3]; if (!SafeCopy(mq, model + size_t(i) * 32, 12)) break;
                    for (int j = 0; j < 3; ++j) q[j] = mq[0] * w[j] + mq[1] * w[4 + j] + mq[2] * w[8 + j] + w[12 + j];
                }
                lo[0] = (std::min)(lo[0], q[0]); hi[0] = (std::max)(hi[0], q[0]);
                lo[1] = (std::min)(lo[1], q[2]); hi[1] = (std::max)(hi[1], q[2]);
            }
            ox = .5f * (lo[0] + hi[0]); oz = .5f * (lo[1] + hi[1]); oy = NAN;
        }
        if (std::isfinite(ox) && std::isfinite(oz)) lift = terrain_mesh::FigureLift(ox, oz);
        if (!std::isfinite(lift) || std::abs(lift) > 5.f) lift = 0.f;
        if (lift != 0.f && std::isfinite(oy)) lift *= terrain_mesh::FloatWeight(ox, oy, oz);   // [objects] ground_lift_float
        if (lift != 0.f) {
            InterlockedIncrement(&lifted);
            if (posed) for (DWORD i = 0; i < p.vertexCount; ++i) skinnedWorld[size_t(i) * 3 + 1] += lift;
            else world._42 += lift;
        }
    }
    // The Hand (route 3): where it hangs over the ground (lowest vertex, ground under it).
    if (kind == 3 && posed && LogFile && (DumpNow || InterlockedIncrement(&handLogged) % 300 == 1)) {
        float low[3] = {0, 1e30f, 0}, c[3] = {0, 0, 0}, worst = 1e30f, worstAt[3] = {0, 0, 0};
        for (DWORD i = 0; i < p.vertexCount; ++i) {
            const float* q = skinnedWorld.data() + size_t(i) * 3;
            for (int j = 0; j < 3; ++j) c[j] += q[j] / float(p.vertexCount);
            if (q[1] < low[1]) memcpy(low, q, 12);
            const float g = terrain_mesh::DrawnHeight(q[0], q[2]);
            if (std::isfinite(g) && q[1] - g < worst) { worst = q[1] - g; memcpy(worstAt, q, 12); }
        }
        DWORD zf = 0, ze = 0, zw = 0, blend = 0;
        device->GetRenderState(D3DRENDERSTATE_ZFUNC, &zf); device->GetRenderState(D3DRENDERSTATE_ZENABLE, &ze);
        device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zw); device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend);
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"hand\",\"frame\":%ld,\"verts\":%lu,\"centre\":[%.2f,%.2f,%.2f],\"ground_centre\":%.2f,\"low\":[%.2f,%.2f,%.2f],\"ground_low\":%.2f,\"min_clear\":%.2f,\"min_clear_at\":[%.2f,%.2f,%.2f],\"zfunc\":%lu,\"zenable\":%lu,\"zwrite\":%lu,\"blend\":%lu,\"groups\":%d,\"mirrored\":%d}\n",
            Frames, p.vertexCount, c[0], c[1], c[2], terrain_mesh::DrawnHeight(c[0], c[2]), low[0], low[1], low[2], terrain_mesh::DrawnHeight(low[0], low[2]),
            worst, worstAt[0], worstAt[1], worstAt[2], zf, ze, zw, blend, groupsSeen, groupsMirrored);
        hand_probe::Write(device, LogFile);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    // [diagnostics] hand_states: every 25th camera frame the Hand's posed world vertices with the game's own
    // screen vertices (x, y, z, rhw), to compare the depth the game drew with the depth of the bones (25 Nov 2026).
    if (kind == 3 && posed && hand_probe::states && LogFile && skinned_replace::IsHand(p.address)) {
        const LONG camera = bw_capture::CameraFrameNow();
        static LONG lastDump = -1;
        if (camera % 25 == 0 && camera != lastDump) {
            lastDump = camera;
            std::string text;
            char one[128];
            const float eye[3] = {-(cpu.t[0] * cpu.inv[0] + cpu.t[1] * cpu.inv[3] + cpu.t[2] * cpu.inv[6]),
                -(cpu.t[0] * cpu.inv[1] + cpu.t[1] * cpu.inv[4] + cpu.t[2] * cpu.inv[7]), -(cpu.t[0] * cpu.inv[2] + cpu.t[1] * cpu.inv[5] + cpu.t[2] * cpu.inv[8])};
            for (DWORD i = 0; i < p.vertexCount; ++i) {
                TLVertex tv = {}; DWORD code = 0;
                SafeCopy(&tv, static_cast<const unsigned char*>(vertices) + size_t(i) * 32, sizeof(tv));
                SafeCopy(&code, reinterpret_cast<const void*>(0x00e3b5e0 + 4 * i), 4);
                const float* q = skinnedWorld.data() + size_t(i) * 3;
                snprintf(one, sizeof(one), "%s[%.3f,%.3f,%.3f,%.2f,%.2f,%.5f,%.6f,%lu]", i ? "," : "", q[0], q[1], q[2], tv.x, tv.y, tv.z, tv.rhw, code);
                text += one;
            }
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"hand-verts\",\"frame\":%ld,\"camera\":%ld,\"eye\":[%.3f,%.3f,%.3f],\"v\":[%s]}\n", Frames, camera, eye[0], eye[1], eye[2], text.c_str());
            fflush(LogFile);
            ReleaseSRWLockExclusive(&LogLock);
        }
    }
    float clearNow = handClear;
    if (handTestTo >= handTestFrom) { const LONG cf = bw_capture::CameraFrameNow(); if (cf >= handTestFrom && cf <= handTestTo) clearNow = handTestClear; }
    if (kind == 3 && posed && clearNow > 0.f && skinned_replace::IsHand(p.address)) {
        float worst = 1e30f;
        for (DWORD i = 0; i < p.vertexCount; ++i) {
            const float* q = skinnedWorld.data() + size_t(i) * 3;
            const float g = terrain_mesh::DrawnHeight(q[0], q[2]);
            if (std::isfinite(g)) worst = (std::min)(worst, q[1] - g);
        }
        if (worst < clearNow && worst > -50.f) {
            const float up = clearNow - worst;
            for (DWORD i = 0; i < p.vertexCount; ++i) skinnedWorld[size_t(i) * 3 + 1] += up;
            InterlockedIncrement(&handLifted);
        }
    }
    // [objects] skinned_root_space: posed vertices into the first group's bone space, WORLD = that bone.
    if (posed && skinnedRootSpace && haveRoot) {
        D3DMATRIX root;
        viewToWorld(rootView, root);
        const float a[9] = {root._11, root._12, root._13, root._21, root._22, root._23, root._31, root._32, root._33};
        const float det = a[0] * (a[4] * a[8] - a[5] * a[7]) - a[1] * (a[3] * a[8] - a[5] * a[6]) + a[2] * (a[3] * a[7] - a[4] * a[6]);
        if (std::isfinite(det) && std::abs(det) > 1e-12f) {
            // Row vectors: world = local x A + t, so local = (world - t) x inverse(A).
            float inv[9];
            inv[0] = (a[4] * a[8] - a[5] * a[7]) / det; inv[1] = (a[2] * a[7] - a[1] * a[8]) / det; inv[2] = (a[1] * a[5] - a[2] * a[4]) / det;
            inv[3] = (a[5] * a[6] - a[3] * a[8]) / det; inv[4] = (a[0] * a[8] - a[2] * a[6]) / det; inv[5] = (a[2] * a[3] - a[0] * a[5]) / det;
            inv[6] = (a[3] * a[7] - a[4] * a[6]) / det; inv[7] = (a[1] * a[6] - a[0] * a[7]) / det; inv[8] = (a[0] * a[4] - a[1] * a[3]) / det;
            for (DWORD i = 0; i < p.vertexCount; ++i) {
                float* q = skinnedWorld.data() + size_t(i) * 3;
                const float d[3] = {q[0] - root._41, q[1] - root._42, q[2] - root._43};
                for (int j = 0; j < 3; ++j) q[j] = d[0] * inv[j] + d[1] * inv[3 + j] + d[2] * inv[6 + j];
            }
            world = root;
        }
    }
    // Ground-fitted objects: find this primitive's offsets (xyz or y only) by
    // reproducing one unclipped TL vertex from model vertex + offset.
    std::vector<float> offsets;   // xyz per vertex
    float maxOffset = 0;
    const int fitMode = kind == 2 ? GroundFitNow() : 0;
    int layout = 0;   // the offsets' stride (12 xyz, 4 y only)
    if (kind == 2) {
        DWORD next = 0;
        if (!SafeCopy(&next, reinterpret_cast<const void*>(0x00f0517c + 4), 4)) return Refuse("objects-unreadable");   // 0xF05180
        // Up to 8 unclipped on-screen vertices (ground_fit 1/2: up to 64); a layout must reproduce all of them.
        DWORD probes[64]; int probeCount = 0;
        const int probeMax = fitMode ? 64 : 8;
        const float halfW = cpu.halfW, halfH = cpu.halfH;
        for (DWORD i = 0; i < p.vertexCount && probeCount < probeMax; ++i) {
            DWORD code = 1; TLVertex v;
            if (!SafeCopy(&code, reinterpret_cast<const void*>(0x00e3b5e0 + 4 * i), 4) || !SafeCopy(&v, tl + i * 32, sizeof(v))) return Refuse("objects-unreadable");
            if (!code && v.x > 1 && v.x < 2 * halfW - 1 && v.y > 1 && v.y < 2 * halfH - 1) probes[probeCount++] = i;
        }
        if (!probeCount) return Refuse("objects-ground-no-probe");
        int found = 0;
        int order[2] = {12, 4};
        if (fitMode) {
            DWORD object = 0;
            SafeCopy(&object, reinterpret_cast<const void*>(0x00ea1ae8), 4);
            const int xyz = ObjectOffsetsXyz(object);
            if (xyz < 0) return Refuse("objects-ground-layout");
            if (!xyz) { order[0] = 4; order[1] = 12; }
        }
        for (int candidate : order) {
            if (fitMode && candidate != order[0]) { InterlockedIncrement(&groundLayoutDisagree); break; }   // the object's layout must reproduce the probes
            const DWORD start = next - DWORD(candidate) * p.vertexCount;
            bool all = true;
            for (int k = 0; k < probeCount && all; ++k) {
                const DWORD probe = probes[k];
                TLVertex seen; float base[3], o[3] = {0, 0, 0};
                if (!SafeCopy(&seen, tl + probe * 32, sizeof(seen)) || !SafeCopy(base, model + probe * 32, 12) ||
                    !SafeCopy(candidate == 12 ? o : o + 1, reinterpret_cast<const void*>(static_cast<uintptr_t>(start + candidate * probe)), candidate)) { all = false; break; }
                const float q[3] = {base[0] + o[0], base[1] + o[1], base[2] + o[2]};
                const float x = q[0] * m[0] + q[1] * m[3] + q[2] * m[6] + m[9];
                const float y = q[0] * m[1] + q[1] * m[4] + q[2] * m[7] + m[10];
                const float z = q[0] * m[2] + q[1] * m[5] + q[2] * m[8] + m[11];
                const float sx = (x / z + 1) * halfW, sy = halfH - halfH * y / z;
                all = z > 0 && std::abs(sx - seen.x) < 0.05f && std::abs(sy - seen.y) < 0.05f;
            }
            if (all) {
                found = candidate;
                offsets.assign(size_t(p.vertexCount) * 3, 0.f);
                static thread_local std::vector<unsigned char> offRaw;
                offRaw.resize(size_t(p.vertexCount) * size_t(candidate));
                if (!SafeCopy(offRaw.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(start)), offRaw.size())) return Refuse("objects-unreadable");
                for (DWORD i = 0; i < p.vertexCount; ++i) {
                    float* d = offsets.data() + size_t(i) * 3;
                    memcpy(candidate == 12 ? d : d + 1, offRaw.data() + size_t(i) * size_t(candidate), size_t(candidate));
                    for (int k = 0; k < 3; ++k) {
                        if (!std::isfinite(d[k]) || std::abs(d[k]) > 4000.f) return Refuse("objects-ground-offset-range");
                        maxOffset = (std::max)(maxOffset, std::abs(d[k]));
                    }
                }
                break;
            }
        }
        if (!found) {
            if (rewritten) { InterlockedIncrement(&rewrittenRefused); return Refuse("objects-rewritten-offsets"); }
            return Refuse("objects-ground-offsets");
        }
        layout = found;
    }
    if (rewritten && layout != 4) { InterlockedIncrement(&rewrittenRefused); return Refuse("objects-rewritten-layout"); }
    if (rewritten && rewrittenMismatch) rewrittenPrims.insert(p.address);   // reproduced: this primitive is drawn with rewritten uv
    // [objects] ground_fit 2: a y-only primitive whose unfitted key an installed mod names goes unfitted (see groundFit).
    float liftLo = 0.f, liftHi = 0.f;
    if (layout == 4 && !offsets.empty()) {
        liftLo = liftHi = offsets[1];
        for (DWORD i = 0; i < p.vertexCount; ++i) { const float y = offsets[size_t(i) * 3 + 1]; liftLo = (std::min)(liftLo, y); liftHi = (std::max)(liftHi, y); }
    }
    bool wheat = false;
    const bool unfitted = !rewritten && fitMode == 2 && layout == 4 && !isSkinned &&
        ModNamesUnfitted(device, p.address, model, p.vertexCount, p.triangleAddress, p.triangleCount, wheatSlopeFit && liftHi - liftLo > .005f, wheatSlopeFit ? &wheat : nullptr);
    if (unfitted) InterlockedIncrement(&groundUnfitted);
    // [objects] ground_pieces: named pieces of a fitted primitive (see groundPieces).
    const GroundPieceSet* pieces = !rewritten && !unfitted && !wheat && fitMode == 2 && layout == 4 && !isSkinned && GroundPiecesNow()
        ? GroundPiecesOf(device, p.address, model, p.vertexCount, p.triangleAddress, p.triangleCount) : nullptr;
    const bool bakeOffsets = !offsets.empty() && groundOffsets && !unfitted && !rewritten;
    // Vertices: xyz [normal] diffuse specular uv.
    const bool smoothSkin = isSkinned && skinnedNormals;
    const bool withNormals = normals || smoothSkin;
    const DWORD outFvf = D3DFVF_XYZ | (withNormals ? D3DFVF_NORMAL : 0) | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1;
    const DWORD stride = withNormals ? 40 : 28, colourAt = withNormals ? 24 : 12;
    bool neutralHere = neutral;
    int knownBlend = -1;
    if (neutral && neutralOpaqueOnly) {
        DWORD blend = 0;
        IDirectDrawSurface7* texture = nullptr;
        const bool blendOk = SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend));
        if (blendOk) knownBlend = blend != 0 ? 1 : 0;
        const bool blended = !blendOk || blend != 0;
        const bool textured = SUCCEEDED(device->GetTexture(0, &texture)) && texture != nullptr;
        if (texture) texture->Release();
        DWORD destination = 0;
        const bool additive = blended && SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_DESTBLEND, &destination)) && destination == D3DBLEND_ONE;
        neutralHere = textured && (!blended || (neutralBlended && !additive));
    }
    if (BWTourGameColour) neutralHere = false;   // tour key 'colour game': the 2001 colours for a raster frame
    if (!isSkinned) {
        if ((objectTint & 1) && neutralHere && object_tint::Now() && !figureMark.d && !matteMark.d) {
            DWORD tint=object_tint::TintOf(p, !isSkinned, tintColour, true);
            if (skinned_replace::creatureIris && p.vertexCount==38 && p.triangleCount==48) {
                std::uint64_t h=1469598103934665603ull;
                for (DWORD i=0;i<38;++i) {
                    float pos[3];
                    if (!SafeCopy(pos,model+i*32,12)) { h=0; break; }
                    h=Fnv(h,pos,12);
                }
                if (h==0xb223623a8237cb70ull) {
                    DWORD lid=0;
                    unsigned style=skinned_replace::IrisNear(world._41,world._42,world._43,&lid,&world);
                    if (lid) tint=lid;
                    if (EyesLogNow()) skinned_replace::Log("{\"event\":\"iris-lid\",\"frame\":%ld,\"style\":%u,\"colour\":\"%08lx\"}\n",Frames,style,lid);
                }
            }
            tintMark.Set(device,tint);
        }
        object_tint::Log(device, p, kind, false, tl, neutralHere, tintMark.d != nullptr);
    }
    // [objects] site_ghost: a planned / part-built building's see-through draw keeps the game's opacity.
    site_ghost::Scope ghostMark;
    if (!isSkinned && (siteGhost || siteGhostLogTo >= siteGhostLogFrom)) {
        const bool ghostLogOn = LogFile != nullptr && siteGhostLogTo >= siteGhostLogFrom;
        const site_ghost::State gs = site_ghost::Read(device, tl, p.vertexCount, knownBlend, ghostLogOn);
        int applied = 0;
        // A mature T_WHEAT draw has TL alpha 253-254. Avoid treating this named,
        // near-opaque crop as a construction ghost. Retain any deliberate fade.
        const bool matureCrop = wheat && siteGhost == 2 && gs.lo >= 253;
        // [objects] software_whole: a see-through draw from the environment-mapped renderer is not a building ghost, nor is a
        // draw whose stage-0 alpha never reads the vertex alpha (the alpha comes from the texture alone, so the TL alpha,
        // 0 on the phials drawn from the submesh loop, changes nothing on screen).
        const bool envKept = softwareWhole && site_ghost::IsGhost(gs) && (envRoute || !StageAlphaReadsDiffuse(device));
        if (envKept) InterlockedIncrement(&softwareKept);
        if (SoftwareLogNow() && (envRoute || site_ghost::IsGhost(gs))) {
            char st[160]; SoftwareStates(device, st, sizeof(st));
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"software-base\",\"frame\":%ld,\"prim\":\"%08lx\",\"verts\":%lu,\"tris\":%lu,\"alpha\":[%lu,%lu,%lu],\"ghost\":%d,\"kept\":%d,%s}\n",
                Frames, p.address, p.vertexCount, p.triangleCount, gs.lo, gs.hi, gs.mean, site_ghost::IsGhost(gs) ? 1 : 0, envKept ? 1 : 0, st);
            ReleaseSRWLockExclusive(&LogLock);
        }
        if (!matureCrop && !envKept && site_ghost::IsGhost(gs) && site_ghost::Now()) {
            if (siteGhost == 2) {
                site_ghost::Log(device, p, kind, gs, 2);
                InterlockedIncrement(&siteGhostLeft);
                return false;   // the old path: the game's own ghost (no mesh key, so no replacement)
            }
            applied = ghostMark.Set(device, gs.mean) ? 1 : -1;
        }
        site_ghost::Log(device, p, kind, gs, applied);
    }
    static thread_local std::vector<unsigned char> out, modelBuf, tlBuf;
    static thread_local std::vector<WORD> tris;
    try {
        out.resize(size_t(p.vertexCount) * stride);
        tris.resize(size_t(p.triangleCount) * 3);
        modelBuf.resize(size_t(p.vertexCount) * 32);
        tlBuf.resize(size_t(p.vertexCount) * 32);
    } catch (...) { return Refuse("objects-memory"); }
    if (!SafeCopy(modelBuf.data(), model, modelBuf.size()) || !SafeCopy(tlBuf.data(), tl, tlBuf.size())) return Refuse("objects-unreadable");
    for (DWORD i = 0; i < p.vertexCount; ++i) {
        const unsigned char* source = modelBuf.data() + size_t(i) * 32;
        const unsigned char* tlRow = tlBuf.data() + size_t(i) * 32;
        unsigned char* d = out.data() + size_t(i) * stride;
        memcpy(d, posed ? static_cast<const void*>(skinnedWorld.data() + size_t(i) * 3) : static_cast<const void*>(source), 12);
        if (bakeOffsets) {
            float q[3]; memcpy(q, source, 12);
            for (int k = 0; k < 3; ++k) q[k] += offsets[size_t(i) * 3 + k];
            memcpy(d, q, 12);
        }
        if (withNormals) { if (posed) { const float up[3] = {0, 1, 0}; memcpy(d + 12, up, 12); } else memcpy(d + 12, source + 20, 12); }
        memcpy(d + colourAt, tlRow + 16, 8);
        if (neutralHere) { DWORD c; memcpy(&c, tlRow + 16, 4); c = (c & 0xff000000u) | neutralColour; memcpy(d + colourAt, &c, 4); }
        if (tlUv) memcpy(d + colourAt + 8, tlRow + 24, 8);
        else memcpy(d + colourAt + 8, source + 12, 8);
    }
    if (!SafeCopy(tris.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(p.triangleAddress)), tris.size() * 2)) return Refuse("objects-unreadable");
    for (WORD index : tris) if (index >= p.vertexCount) return Refuse("objects-index");
    if (reflectKeys && !posed && offsets.empty() && interior::Inside()) { reflectPass = 0; NoteReflectKey(device, p, out.data(), stride, tris); }   // [objects] reflect_keys: route-1 draws indoors too (pass 0)
    int groupsFlipped = 0;
    if (posed && skinnedMirror && groupOfVertex.size() == p.vertexCount && cpu.cotX > 0 && cpu.cotY > 0) {
        // Positions and normals in unscaled view space (the game's view space less cotX/cotY).
        static thread_local std::vector<int> votes;
        static thread_local std::vector<float> nrm;
        const size_t groups = groupBone.size() / 12;
        votes.assign(groups, 0);
        nrm.assign(size_t(p.vertexCount) * 3, 0.f);
        const float sx = 1.f / cpu.cotX, sy = 1.f / cpu.cotY;
        for (DWORD i = 0; i < p.vertexCount; ++i) {
            float n[3];
            memcpy(n, modelBuf.data() + size_t(i) * 32 + 20, 12);
            const WORD g = groupOfVertex[i];
            if (g >= groups) continue;
            const float* b = groupBone.data() + size_t(g) * 12;
            float* o = nrm.data() + size_t(i) * 3;
            for (int j = 0; j < 3; ++j) o[j] = n[0] * b[j] + n[1] * b[3 + j] + n[2] * b[6 + j];
            o[0] *= sx; o[1] *= sy;
        }
        auto P = [&](WORD v, float out[3]) { const float* q = skinnedView.data() + size_t(v) * 3; out[0] = q[0] * sx; out[1] = q[1] * sy; out[2] = q[2]; };
        for (size_t k = 0; k + 2 < tris.size(); k += 3) {
            float a[3], b[3], c[3]; P(tris[k], a); P(tris[k + 1], b); P(tris[k + 2], c);
            const float e0[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e1[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            const float f[3] = {e0[1] * e1[2] - e0[2] * e1[1], e0[2] * e1[0] - e0[0] * e1[2], e0[0] * e1[1] - e0[1] * e1[0]};
            float mean[3] = {0, 0, 0};
            for (int q = 0; q < 3; ++q) { const float* nn = nrm.data() + size_t(tris[k + q]) * 3; for (int j = 0; j < 3; ++j) mean[j] += nn[j]; }
            const float d = f[0] * mean[0] + f[1] * mean[1] + f[2] * mean[2];
            const WORD g = groupOfVertex[tris[k]];
            if (g < groups && std::isfinite(d) && d != 0.f) votes[g] += d < 0 ? 1 : -1;   // +1 = winds against its normals
        }
        static thread_local std::vector<unsigned char> flipGroup;
        flipGroup.assign(groups, 0);
        for (size_t g = 0; g < groups; ++g) if (votes[g] > 0) { flipGroup[g] = 1; ++groupsFlipped; }
        skinned_replace::FlipLog(p.address, flipGroup.data(), groups, votes.data());
        if (groupsFlipped) {
            InterlockedIncrement(&mirroredGroups);
            for (size_t k = 0; k + 2 < tris.size(); k += 3) {
                const WORD g0 = groupOfVertex[tris[k]], g1 = groupOfVertex[tris[k + 1]], g2 = groupOfVertex[tris[k + 2]];
                const int n = (g0 < groups && flipGroup[g0]) + (g1 < groups && flipGroup[g1]) + (g2 < groups && flipGroup[g2]);
                if (n >= 2) std::swap(tris[k + 1], tris[k + 2]);
            }
        }
    }
    // [forest] trees: the game's own tree primitives lend their data to the forests.
    if (!isSkinned && !posed && kind == 1 && offsets.empty())
        forest_trees::Observe(device, p.address, model, p.vertexCount, tris.data(), p.triangleCount, out.data(), stride, p.matrixAddress);
    if (ground_cover::enabled && !isSkinned && !posed && kind == 1 && offsets.empty() && !foreground::active &&
        (p.submeshFlags >> 28 & 2u) && p.vertexCount <= 128 && p.triangleCount <= 128 &&
        forest_trees::closeSignatures.count(forest_trees::Sig(out.data(), stride, p.vertexCount, tris.data(), p.triangleCount)))
        ground_cover::TreeAt(world._41, world._43);
    // [objects] skinned_normals: smooth normals of the submitted positions.
    Topology* smoothTopo = nullptr;
    if (smoothSkin && !tris.empty()) {
        Topology* topo = TopologyFor(p.address, model, tris, p.vertexCount);
        smoothTopo = topo;
        if (topo) {
            static thread_local std::vector<float> smoothN;
            const float* use = nullptr;
            if (posed) {
                smoothN.resize(size_t(p.vertexCount) * 3);
                SmoothNormals(*topo, tris, out.data(), stride, smoothN.data());
                use = smoothN.data();
            } else {
                if (topo->rigidNormals.size() != size_t(p.vertexCount) * 3) {
                    topo->rigidNormals.resize(size_t(p.vertexCount) * 3);
                    SmoothNormals(*topo, tris, out.data(), stride, topo->rigidNormals.data());
                }
                use = topo->rigidNormals.data();
            }
            for (DWORD i = 0; i < p.vertexCount; ++i) memcpy(out.data() + size_t(i) * stride + 12, use + size_t(i) * 3, 12);
        }
    }
    // Forest runs: vertices with one constant offset (see forest_split).
    static thread_local std::vector<DWORD> runFirst;            // first vertex of each run, plus the end
    static thread_local std::vector<std::vector<WORD>> runTris; // each run's triangles, rebased
    runFirst.clear();
    bool split = false;
    std::uint64_t runDigest0 = 0; int runDigestKinds = 0;
    if (kind == 2 && !offsets.empty() && !rewritten) {
        for (DWORD i = 0; i < p.vertexCount; ++i)
            if (!i || memcmp(&offsets[size_t(i) * 3], &offsets[size_t(i - 1) * 3], 12) != 0) runFirst.push_back(i);
        runFirst.push_back(p.vertexCount);
        const size_t runs = runFirst.size() - 1;
        bool crossing = false;
        if (runs >= 2) {
            static thread_local std::vector<DWORD> runOf;
            runOf.resize(p.vertexCount);
            for (size_t r = 0; r < runs; ++r) for (DWORD i = runFirst[r]; i < runFirst[r + 1]; ++i) runOf[i] = DWORD(r);
            if (runTris.size() < runs) runTris.resize(runs);
            for (size_t r = 0; r < runs; ++r) runTris[r].clear();
            for (size_t k = 0; k + 2 < tris.size(); k += 3) {
                const DWORD r = runOf[tris[k]];
                if (runOf[tris[k + 1]] != r || runOf[tris[k + 2]] != r) { crossing = true; break; }
                for (int c = 0; c < 3; ++c) runTris[r].push_back(WORD(tris[k + c] - runFirst[r]));
            }
            if (!crossing) {
                // Digest of each run as a model (local positions, rebased triangles), as the log's digest of a single object.
                std::uint64_t seen[8] = {};
                for (size_t r = 0; r < runs; ++r) {
                    std::uint64_t h = 1469598103934665603ull;
                    unsigned char q[12];
                    for (DWORD i = runFirst[r]; i < runFirst[r + 1]; ++i) { SafeCopy(q, model + size_t(i) * 32, 12); h = Fnv(h, q, 12); }
                    if (!runTris[r].empty()) h = Fnv(h, runTris[r].data(), runTris[r].size() * 2);
                    if (r == 0) runDigest0 = h;
                    bool known = false;
                    for (int k = 0; k < runDigestKinds && k < 8; ++k) known = known || seen[k] == h;
                    if (!known) { if (runDigestKinds < 8) seen[runDigestKinds] = h; ++runDigestKinds; }
                }
            }
        }
        split = forestSplit && runs >= 2 && !crossing;
        if (forestSplit && !split && runs >= 2) InterlockedIncrement(&forestRefused);
    }

    const LONG frame = Frames;
    if (LogThisFrame(frame) && LogFile) {
        DWORD object = 0, texture = 0; float objectMatrix[12] = {}, scale = 0; DWORD mesh = 0;
        SafeCopy(&object, reinterpret_cast<const void*>(0x00ea1ae8), 4);
        if (object) {
            SafeCopy(objectMatrix, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 0x14), sizeof(objectMatrix));
            SafeCopy(&scale, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 0x44), 4);
            SafeCopy(&mesh, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 0x7c), 4);
        }
        memcpy(&texture, p.header + 8, 4);
        DWORD subCount = 0, subArray = 0; int index = -1;
        SafeCopy(&subCount, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.submesh) + 4), 4);
        SafeCopy(&subArray, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.submesh) + 8), 4);
        for (DWORD k = 0; k < subCount && k < 256; ++k) {
            DWORD q = 0;
            if (SafeCopy(&q, reinterpret_cast<const void*>(static_cast<uintptr_t>(subArray) + 4 * k), 4) && q == p.address) { index = int(k); break; }
        }
        std::uint64_t h = 1469598103934665603ull;
        for (DWORD i = 0; i < p.vertexCount; ++i) h = Fnv(h, out.data() + size_t(i) * stride, 12);
        h = Fnv(h, tris.data(), tris.size() * 2);
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (DWORD i = 0; i < p.vertexCount; ++i) {
            const float* q = reinterpret_cast<const float*>(out.data() + size_t(i) * stride);
            float r[3];
            for (int j = 0; j < 3; ++j) r[j] = q[0] * w[j] + q[1] * w[4 + j] + q[2] * w[8 + j] + w[12 + j];
            for (int j = 0; j < 3; ++j) { lo[j] = (std::min)(lo[j], r[j]); hi[j] = (std::max)(hi[j], r[j]); }
        }
        float nrm = 0;
        if (p.vertexCount) { float n[3]; SafeCopy(n, model + 20, 12); nrm = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]); }
        float camera[12] = {};
        SafeCopy(camera, reinterpret_cast<const void*>(0x00ea9e40), sizeof(camera));
        float cameraDiff = 0;
        for (int k = 0; k < 9; ++k) cameraDiff = (std::max)(cameraDiff, std::abs(camera[k] - cpu.r[k]));
        for (int k = 0; k < 3; ++k) cameraDiff = (std::max)(cameraDiff, std::abs(camera[9 + k] - cpu.t[k]));
        AcquireSRWLockExclusive(&LogLock);
        // layout: ground offsets' stride (4 y only, 12 xyz, 0 none); route: 1 unfitted under a mod-named key (ground_fit 2),
        // 2 ground_rewritten, 0 as drawn (offsets baked when present). max_offset is read either way, so it does not say baked.
        fprintf(LogFile, "{\"event\":\"objects-whole-draw\",\"frame\":%ld,\"kind\":%d,\"layout\":%d,\"route\":%d,\"max_offset\":%.3f,\"object\":\"%08lx\",\"mesh\":\"%08lx\",\"submesh\":\"%08lx\",\"sub_flags\":\"%08lx\",\"prim\":\"%08lx\",\"prim_index\":%d,\"prims\":%lu,"
            "\"texture\":\"%08lx\",\"two_sided\":%d,\"verts\":%lu,\"tris\":%lu,\"tl_count\":%lu,\"game_indices\":%lu,\"digest\":\"%016llx\",\"normal0_len\":%.3f,\"camera_diff\":%.6f,"
            "\"world\":[%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.3f,%.3f,%.3f],\"object_matrix\":[%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.3f,%.3f,%.3f],\"scale\":%.4f,"
            "\"lo\":[%.2f,%.2f,%.2f],\"hi\":[%.2f,%.2f,%.2f],\"runs\":%d,\"run0_verts\":%lu,\"run0_tris\":%d,\"run0_digest\":\"%016llx\",\"run_digest_kinds\":%d}\n",
            frame, kind, layout, rewritten ? 2 : unfitted ? 1 : 0, maxOffset, object, mesh, p.submesh, p.submeshFlags, p.address, index, subCount, texture, p.twoSided ? 1 : 0, p.vertexCount, p.triangleCount, count, indexCount,
            static_cast<unsigned long long>(h), nrm, cameraDiff,
            w[0], w[1], w[2], w[4], w[5], w[6], w[8], w[9], w[10], w[12], w[13], w[14],
            objectMatrix[0], objectMatrix[1], objectMatrix[2], objectMatrix[3], objectMatrix[4], objectMatrix[5], objectMatrix[6], objectMatrix[7], objectMatrix[8],
            objectMatrix[9], objectMatrix[10], objectMatrix[11], scale, lo[0], lo[1], lo[2], hi[0], hi[1], hi[2],
            runFirst.empty() ? 0 : int(runFirst.size() - 1), runFirst.size() >= 2 ? runFirst[1] - runFirst[0] : 0UL,
            runFirst.size() >= 2 && !runTris.empty() ? int(runTris[0].size() / 3) : 0, static_cast<unsigned long long>(runDigest0), runDigestKinds);
        if (kind == 2 && !offsets.empty()) {
            // Ground-fitted detail: model vertex and offset of the first 24 vertices, first 12 triangles.
            fprintf(LogFile, "{\"event\":\"objects-ground-detail\",\"frame\":%ld,\"prim\":\"%08lx\",\"v\":[", frame, p.address);
            for (DWORD i = 0; i < p.vertexCount && i < 24; ++i) {
                float q[3] = {}; SafeCopy(q, model + size_t(i) * 32, 12);
                const float* o = &offsets[size_t(i) * 3];
                fprintf(LogFile, "%s[%.3f,%.3f,%.3f,%.3f,%.3f,%.3f]", i ? "," : "", q[0], q[1], q[2], o[0], o[1], o[2]);
            }
            fprintf(LogFile, "],\"tris\":[");
            for (size_t k = 0; k < tris.size() && k < 36; ++k) fprintf(LogFile, "%s%u", k ? "," : "", unsigned(tris[k]));
            fprintf(LogFile, "]}\n");
        }
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }

    if (isSkinned && LogThisFrame(frame) && LogFile) {
        DWORD blend = 0, src = 0, dst = 0, zw = 0, ze = 0, at = 0, op = 0, tf = 0, lit = 0, texture = 0;
        device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend); device->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src);
        device->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst); device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zw);
        device->GetRenderState(D3DRENDERSTATE_ZENABLE, &ze); device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &at);
        device->GetTextureStageState(0, D3DTSS_COLOROP, &op); device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &tf);
        device->GetRenderState(D3DRENDERSTATE_LIGHTING, &lit);
        memcpy(&texture, p.header + 8, 4);
        DWORD c0 = 0; memcpy(&c0, out.data() + colourAt, 4);
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"objects-skinned-state\",\"frame\":%ld,\"prim\":\"%08lx\",\"object\":\"%08lx\",\"posed\":%d,\"verts\":%lu,\"tris\":%lu,\"texture\":\"%08lx\",\"blend\":%lu,\"src\":%lu,\"dst\":%lu,\"zwrite\":%lu,\"zenable\":%lu,\"alpha_test\":%lu,\"colorop\":%lu,\"tfactor\":\"%08lx\",\"lighting\":%lu,\"colour0\":\"%08lx\",\"lift\":%.3f,\"normals\":%d,\"two_sided\":%d,\"groups\":%d,\"mirrored\":%d,\"flipped\":%d,\"kind\":%d}\n",
            frame, p.address, liftObject, posed ? 1 : 0, p.vertexCount, p.triangleCount, texture, blend, src, dst, zw, ze, at, op, tf, lit, c0, lift, withNormals ? 1 : 0, p.twoSided ? 1 : 0, groupsSeen, groupsMirrored, groupsFlipped, kind);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
    // [interior] figure_lights (InteriorLook.inc): the world box of each skinned (animated) model indoors, or one drawn
    // after the depth-reset quad, before any foreground move: the advisors (drawn by the Hand's renderer 0x84C3C0, so
    // kind 3 here; dump q4: [+0x30] 0x84C9ED, 686-820 vertices each).
    if (interior::Inside() && kind != 3) { if (foreground::active) InterlockedIncrement(&interior::fgDraws); if (isSkinned) InterlockedIncrement(&interior::fgSkinned); }
    if (interior::Inside() && (foreground::active || isSkinned) && interior::look->figureLights > 0 && interior::figuresNow.size() < 32 && p.vertexCount) {
        interior::Figure f = {{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
        const DWORD step = p.vertexCount > 512 ? p.vertexCount / 256 : 1;
        for (DWORD i = 0; i < p.vertexCount; i += step) {
            const float* q = reinterpret_cast<const float*>(out.data() + size_t(i) * stride);
            for (int j = 0; j < 3; ++j) {
                const float r = q[0] * w[j] + q[1] * w[4 + j] + q[2] * w[8 + j] + w[12 + j];
                f.lo[j] = (std::min)(f.lo[j], r); f.hi[j] = (std::max)(f.hi[j], r);
            }
        }
        bool compact = true;
        for (int j = 0; j < 3; ++j) compact = compact && f.hi[j] - f.lo[j] <= 2.f * interior::look->figureMax;
        if (compact) {
            // The game's own lighting of this model (mean TL colour, before any neutral colour) and its texture's mean.
            double s[3] = {}; DWORD n = 0;
            for (DWORD i = 0; i < p.vertexCount; i += step) {
                unsigned char c[4];
                if (!SafeCopy(c, tl + size_t(i) * 32 + 16, 4)) continue;
                s[0] += c[2]; s[1] += c[1]; s[2] += c[0]; ++n;
            }
            if (n) for (int j = 0; j < 3; ++j) f.game[j] = float(s[j] / (255.0 * n));
            IDirectDrawSurface7* texture = nullptr;
            if (SUCCEEDED(device->GetTexture(0, &texture)) && texture) { TextureMean(texture, f.tex); texture->Release(); }
            f.w = float(p.vertexCount);
            interior::figuresNow.push_back(f);
            static std::unordered_map<DWORD, LONG> figLogged;
            LONG& last = figLogged[p.address];
            if (LogFile && (last == 0 || Frames - last >= 300)) {
                last = Frames;
                DWORD blend = 0, src = 0, dst = 0, at = 0;
                device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend); device->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src);
                device->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst); device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &at);
                AcquireSRWLockExclusive(&LogLock);
                fprintf(LogFile, "{\"event\":\"interior-figure-draw\",\"frame\":%ld,\"camera\":%ld,\"prim\":\"%08lx\",\"kind\":%d,\"verts\":%lu,\"blend\":%lu,\"src\":%lu,\"dst\":%lu,\"alpha_test\":%lu,\"centre\":[%.0f,%.0f,%.0f],\"game\":[%.3f,%.3f,%.3f],\"tex\":[%.3f,%.3f,%.3f,%.3f]}\n",
                    Frames, bw_capture::CameraFrameNow(), p.address, kind, p.vertexCount, blend, src, dst, at, .5f * (f.lo[0] + f.hi[0]), .5f * (f.lo[1] + f.hi[1]), .5f * (f.lo[2] + f.hi[2]),
                    f.game[0], f.game[1], f.game[2], f.tex[0], f.tex[1], f.tex[2], f.tex[3]);
                fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
            }
        }
    }
    if (ground_cover::enabled && layout == 4 && !isSkinned && !split && !foreground::active)
        ground_cover::Footprint(world, out.data(), p.vertexCount, stride);
    // [objects] foreground_scale: drawn after the depth-reset quad (advisors): toward the camera.
    if (foreground::active && foreground::scale > 0.f && (!interior::Inside() || (skinned_replace::foregroundInsideSkinned && isSkinned)) && (kind != 3 || foreground::hand) && !split) {
        float eye[3];
        for (int j = 0; j < 3; ++j) eye[j] = -(cpu.t[0] * cpu.inv[0 * 3 + j] + cpu.t[1] * cpu.inv[1 * 3 + j] + cpu.t[2] * cpu.inv[2 * 3 + j]);
        if (foreground::floorMargin > 0.f)   // [objects] foreground_floor: the points as drawn before the move
            for (DWORD i = 0; i < p.vertexCount; i += 8) {
                float q[3]; memcpy(q, out.data() + size_t(i) * stride, 12);
                foreground::Note(q[0] * world._11 + q[1] * world._21 + q[2] * world._31 + world._41,
                                 q[0] * world._12 + q[1] * world._22 + q[2] * world._32 + world._42,
                                 q[0] * world._13 + q[1] * world._23 + q[2] * world._33 + world._43, eye);
            }
        const float s = foreground::floorMargin > 0.f ? foreground::Scale() : foreground::FitScale(eye, out.data(), p.vertexCount, stride, &world._11);
        float* o = &world._11;
        for (int r = 0; r < 3; ++r) for (int j = 0; j < 3; ++j) o[r * 4 + j] *= s;
        for (int j = 0; j < 3; ++j) o[12 + j] = o[12 + j] * s + (1.f - s) * eye[j];
        InterlockedIncrement(&foreground::draws);
    }
    if ((isSkinned || foreground::active) && !split && HeightLogNow() && LogFile) {   // [objects] height_log (diagnostic)
        float lowY = 1e30f, lowX = 0.f, lowZ = 0.f, hiY = -1e30f;
        for (DWORD i = 0; i < p.vertexCount; i += 2) {
            float q[3]; memcpy(q, out.data() + size_t(i) * stride, 12);
            const float wy = q[0] * world._12 + q[1] * world._22 + q[2] * world._32 + world._42;
            if (wy < lowY) { lowY = wy; lowX = q[0] * world._11 + q[1] * world._21 + q[2] * world._31 + world._41; lowZ = q[0] * world._13 + q[1] * world._23 + q[2] * world._33 + world._43; }
            hiY = (std::max)(hiY, wy);
        }
        float eye[3];
        for (int j = 0; j < 3; ++j) eye[j] = -(cpu.t[0] * cpu.inv[0 * 3 + j] + cpu.t[1] * cpu.inv[1 * 3 + j] + cpu.t[2] * cpu.inv[2 * 3 + j]);
        const float drawnY = terrain_mesh::DrawnHeight(lowX, lowZ), diff = terrain_mesh::GroundLift(lowX, lowZ);
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"figure-height\",\"route\":\"whole\",\"camera\":%ld,\"frame\":%ld,\"kind\":%d,\"prim\":\"%08lx\",\"verts\":%lu,\"skinned\":%d,\"fg\":%d,\"low\":[%.2f,%.3f,%.2f],\"high\":%.3f,\"drawn\":%.3f,\"game\":%.3f,\"lift\":%.3f,\"eye\":[%.2f,%.2f,%.2f]}\n",
            bw_capture::CameraFrameNow(), Frames, kind, p.address, p.vertexCount, isSkinned ? 1 : 0, foreground::active ? 1 : 0, lowX, lowY, lowZ, hiY, drawnY, drawnY - diff, lift, eye[0], eye[1], eye[2]);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    // [objects] key_log / key_watch: the Remix key of what goes to Remix (geometry hash XOR stage-0 texture key).
    if ((keyLog && kind == 2) || KeyWatchFrame()) {
        DWORD object = 0;
        SafeCopy(&object, reinterpret_cast<const void*>(0x00ea1ae8), 4);
        const int slot = KeyWatchFrame() ? WatchSlot(object, kind != 3) : -1;
        if ((keyLog && kind == 2) || slot >= 0) {
            const std::uint64_t tex = TextureKey(device);
            const std::uint64_t sent = split ? 0 : GeometryHash(out.data(), stride, p.vertexCount, tris) ^ tex;
            if (slot >= 0) {
                const float centre[3] = {world._41, world._42, world._43};
                WatchLine(slot, split ? "whole-split" : "whole", kind, object, p.address, p.vertexCount, sent, centre, foreground::active ? "foreground" : "");
            }
            if (keyLog && kind == 2) {
                GroundKey g;
                g.object = object; g.prim = p.address; g.layout = layout; g.mode = fitMode; g.verts = p.vertexCount; g.tris = p.triangleCount;
                g.lo = liftLo; g.hi = liftHi; g.tex = tex; g.sent = sent;
                if (object) SafeCopy(&g.mesh, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 0x7c), 4);
                g.unfit = GeometryHash(model, 32, p.vertexCount, tris) ^ tex;
                DWORD subCount = 0, subArray = 0;
                SafeCopy(&subCount, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.submesh) + 4), 4);
                SafeCopy(&subArray, reinterpret_cast<const void*>(static_cast<uintptr_t>(p.submesh) + 8), 4);
                for (DWORD k = 0; k < subCount && k < 256; ++k) {
                    DWORD q = 0;
                    if (SafeCopy(&q, reinterpret_cast<const void*>(static_cast<uintptr_t>(subArray) + 4 * k), 4) && q == p.address) { g.index = int(k); break; }
                }
                // Record a missing ground fit once for offline wheat generation.
                // Field placement must use the submitted vertices, not a guessed slope.
                if (wheat && sent && !modMeshKeys.count(sent) && LogFile) {
                    static std::unordered_set<std::uint64_t> missing;
                    if (missing.size()<128 && missing.insert(sent).second) {
                        AcquireSRWLockExclusive(&LogLock);
                        fprintf(LogFile,"{\"event\":\"wheat-fit\",\"key\":\"%016llX\",\"centre\":[%.9g,%.9g,%.9g],\"points\":[",
                            static_cast<unsigned long long>(sent),world._41,world._42,world._43);
                        for (DWORD j=0;j<p.vertexCount;++j) {
                            float xyz[3]; memcpy(xyz,out.data()+size_t(j)*stride,12);
                            fprintf(LogFile,"%s[%.9g,%.9g,%.9g]",j?",":"",xyz[0],xyz[1],xyz[2]);
                        }
                        fputs("]}\n",LogFile); fflush(LogFile);
                        ReleaseSRWLockExclusive(&LogLock);
                    }
                }
                NoteGroundKey(g);
            }
        }
    }
    D3DMATRIX savedWorld, savedView, savedProjection; DWORD savedLighting = 0;
    if (FAILED(device->GetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld)) ||
        FAILED(device->GetTransform(D3DTRANSFORMSTATE_VIEW, &savedView)) ||
        FAILED(device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &savedProjection)) ||
        FAILED(device->GetRenderState(D3DRENDERSTATE_LIGHTING, &savedLighting))) return Refuse("objects-device-query");
    D3DMATRIX view = cam.view, projection = cam.projection;
    bool worldChanged = memcmp(&savedWorld, &world, sizeof(world)) != 0;
    const bool viewChanged = memcmp(&savedView, &view, sizeof(view)) != 0;
    const bool projChanged = memcmp(&savedProjection, &projection, sizeof(projection)) != 0;
    const bool lightChanged = savedLighting != FALSE;
    if ((worldChanged && FAILED(device->SetTransform(D3DTRANSFORMSTATE_WORLD, &world))) ||
        (viewChanged && FAILED(device->SetTransform(D3DTRANSFORMSTATE_VIEW, &view))) ||
        (projChanged && FAILED(reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &projection))) ||
        (lightChanged && FAILED(device->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE)))) {
        if (worldChanged) device->SetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld);
        if (viewChanged) device->SetTransform(D3DTRANSFORMSTATE_VIEW, &savedView);
        if (projChanged) reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &savedProjection);
        if (lightChanged) device->SetRenderState(D3DRENDERSTATE_LIGHTING, savedLighting);
        return Refuse("objects-device-set");
    }
    if (rewritten || split) worldChanged = true;
    if (rewritten) {
        // [objects] ground_rewritten: the model unfitted, WORLD = shear (the plane of the game's lifts) x world.
        static thread_local std::vector<DWORD> all;
        all.resize(p.vertexCount);
        for (DWORD i = 0; i < p.vertexCount; ++i) all[i] = i;
        static thread_local std::vector<unsigned char> modelCopy;
        modelCopy.resize(size_t(p.vertexCount) * 32);
        float a = 0.f, b = 0.f, c = 0.f, residual = 0.f;
        if (SafeCopy(modelCopy.data(), model, modelCopy.size())) {
            PieceShear(modelCopy.data(), offsets, all, a, b, c);
            for (DWORD i = 0; i < p.vertexCount; ++i) {
                float q[3]; memcpy(q, modelCopy.data() + size_t(i) * 32, 12);
                residual = (std::max)(residual, std::abs(offsets[size_t(i) * 3 + 1] - (a + b * q[0] + c * q[2])));
            }
        }
        D3DMATRIX sw = world;
        sw._11 += b * world._21; sw._12 += b * world._22; sw._13 += b * world._23;
        sw._31 += c * world._21; sw._32 += c * world._22; sw._33 += c * world._23;
        sw._41 += a * world._21; sw._42 += a * world._22; sw._43 += a * world._23;
        device->SetTransform(D3DTRANSFORMSTATE_WORLD, &sw);
        const bool named = ModNamesUnfitted(device, p.address, model, p.vertexCount, p.triangleAddress, p.triangleCount);
        if (named) InterlockedIncrement(&rewrittenNamed);
        const void* drawV = out.data(); DWORD drawN = p.vertexCount, drawStride = stride, drawFvf = outFvf;
        const WORD* drawT = tris.data(); DWORD drawTN = DWORD(tris.size());
        static thread_local std::vector<unsigned char> sv[2], posTemp;
        static thread_local std::vector<WORD> st[2];
        Topology* topo = (groundRewrittenSmooth > 0 && !named && !BWTourGameColour) ? TopologyFor(p.address, model, tris, p.vertexCount) : nullptr;
        if (topo) {
            // Smooth normals of the model (once per topology), then PN steps (no creases).
            if (topo->rigidNormals.size() != size_t(p.vertexCount) * 3) {
                topo->rigidNormals.resize(size_t(p.vertexCount) * 3);
                SmoothNormals(*topo, tris, modelCopy.data(), 32, topo->rigidNormals.data());
            }
            std::vector<unsigned char>& v0 = sv[0];
            v0.resize(size_t(p.vertexCount) * 40);
            for (DWORD i = 0; i < p.vertexCount; ++i) {
                unsigned char* d = v0.data() + size_t(i) * 40;
                const unsigned char* s = out.data() + size_t(i) * stride;
                float q[3]; memcpy(q, s, 12);
                q[1] += offsets[size_t(i) * 3 + 1];   // the game's own lift per vertex (fitted exactly; the key is per placement)
                memcpy(d, q, 12);
                memcpy(d + 12, topo->rigidNormals.data() + size_t(i) * 3, 12);
                memcpy(d + 24, s + colourAt, 16);
            }
            st[0] = tris;
            const float creaseWas = skinnedSmoothCreaseCos;
            skinnedSmoothCreaseCos = 2.f;
            int cur = 0; DWORD n = p.vertexCount; Topology* t = topo;
            for (int level = 0; level < groundRewrittenSmooth && t; ++level) {
                const int nx = cur ^ 1;
                PnSubdivide(*t, st[cur], sv[cur], n, sv[nx], st[nx]);
                cur = nx; n = DWORD(sv[cur].size() / 40);
                if (level + 1 < groundRewrittenSmooth) {
                    posTemp.assign(size_t(n) * 32, 0);
                    for (DWORD i = 0; i < n; ++i) memcpy(posTemp.data() + size_t(i) * 32, sv[cur].data() + size_t(i) * 40, 12);
                    t = TopologyFor(p.address + DWORD(level) + 1, posTemp.data(), st[cur], n);
                }
            }
            skinnedSmoothCreaseCos = creaseWas;
            drawV = sv[cur].data(); drawN = n; drawStride = 40; drawFvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1;
            drawT = st[cur].data(); drawTN = DWORD(st[cur].size());
            device->SetTransform(D3DTRANSFORMSTATE_WORLD, &world);   // lifts baked: the object's own transform
        }
        (void)drawStride;
        result = reinterpret_cast<IndexedFn>(OriginalTable[26])(device, type, drawFvf, const_cast<void*>(drawV), drawN, const_cast<WORD*>(drawT), drawTN, flags);
        InterlockedIncrement(&rewrittenDrawn);
        if (groundRewrittenLog && LogFile) {
            DWORD object = 0;
            SafeCopy(&object, reinterpret_cast<const void*>(0x00ea1ae8), 4);
            static std::unordered_map<DWORD, LONG> lastKey;
            const LONG camera = bw_capture::CameraFrameNow();
            auto it = lastKey.find(object);
            if ((DumpNow || it == lastKey.end() || camera - it->second >= 600) && lastKey.size() < 256) {
                lastKey[object] = camera;
                const std::uint64_t tex = TextureKey(device);
                static thread_local std::vector<WORD> drawnTris;
                drawnTris.assign(drawT, drawT + drawTN);
                const std::uint64_t unfit = GeometryHash(modelCopy.data(), 32, p.vertexCount, tris) ^ tex;
                const std::uint64_t sent = GeometryHash(static_cast<const unsigned char*>(drawV), drawStride, drawN, drawnTris) ^ tex;
                float lo = 1e30f, hi = -1e30f;
                for (DWORD i = 0; i < p.vertexCount; ++i) { lo = (std::min)(lo, offsets[size_t(i) * 3 + 1]); hi = (std::max)(hi, offsets[size_t(i) * 3 + 1]); }
                AcquireSRWLockExclusive(&LogLock);
                fprintf(LogFile, "{\"event\":\"ground-rewritten\",\"frame\":%ld,\"camera\":%ld,\"object\":\"%08lx\",\"prim\":\"%08lx\",\"type\":\"%08lx\",\"mismatch\":%d,\"verts\":%lu,\"tris\":%lu,\"sent_verts\":%lu,\"sent_tris\":%lu,"
                    "\"lift\":[%.4f,%.4f],\"shear\":[%.4f,%.5f,%.5f],\"residual\":%.4f,\"named\":%d,\"texture\":\"%016llX\",\"key_unfitted\":\"%016llX\",\"key_sent\":\"%016llX\","
                    "\"world\":[%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.3f,%.3f,%.3f]}\n",
                    Frames, camera, object, p.address, materialType, rewrittenMismatch ? 1 : 0, p.vertexCount, p.triangleCount, drawN, drawTN / 3,
                    lo, hi, a, b, c, residual, named ? 1 : 0, static_cast<unsigned long long>(tex), static_cast<unsigned long long>(unfit), static_cast<unsigned long long>(sent),
                    sw._11, sw._12, sw._13, sw._21, sw._22, sw._23, sw._31, sw._32, sw._33, sw._41, sw._42, sw._43);
                fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
            }
        }
    } else if (split) {
        // One draw per tree: the run's model vertices (offset removed), WORLD = translate(offset) x world.
        result = S_OK;
        for (size_t r = 0; r + 1 < runFirst.size(); ++r) {
            const DWORD first = runFirst[r], n = runFirst[r + 1] - first;
            if (runTris[r].empty()) continue;
            for (DWORD i = first; i < first + n; ++i) SafeCopy(out.data() + size_t(i) * stride, model + size_t(i) * 32, 12);
            const float* o = &offsets[size_t(first) * 3];
            D3DMATRIX tree = world;
            tree._41 = o[0] * world._11 + o[1] * world._21 + o[2] * world._31 + world._41;
            tree._42 = o[0] * world._12 + o[1] * world._22 + o[2] * world._32 + world._42;
            tree._43 = o[0] * world._13 + o[1] * world._23 + o[2] * world._33 + world._43;
            device->SetTransform(D3DTRANSFORMSTATE_WORLD, &tree);
            const HRESULT one = reinterpret_cast<IndexedFn>(OriginalTable[26])(device, type, outFvf, out.data() + size_t(first) * stride, n, runTris[r].data(), DWORD(runTris[r].size()), flags);
            if (FAILED(one)) result = one;
            InterlockedIncrement(&forestTrees);
        }
        InterlockedIncrement(&forestDraws);
    } else {
        // [objects] skinned_opaque: blended with one constant alpha -> opaque.
        DWORD blendWas = 0;
        bool opaqueHere = false;
        // [objects] hand_wrist_fade: the Hand in one blended pass, opacity from its texture's alpha (vertex alpha 255).
        const bool wrist = kind == 3 && WristFadeNow() && skinned_replace::IsHand(p.address);
        WristStates wristStates;
        if (wrist) {
            // Alpha per vertex: the 2001 art's alpha at the vertex's UV (the Remix material for this texture may be an
            // opaque replacement, so the opacity is carried by the vertex alone), faded parts seen from behind dropped.
            float eye[3];
            for (int j = 0; j < 3; ++j) eye[j] = -(cpu.t[0] * cpu.inv[0 * 3 + j] + cpu.t[1] * cpu.inv[1 * 3 + j] + cpu.t[2] * cpu.inv[2 * 3 + j]);
            // The facing rule's zone: faded vertices and those sharing a triangle with one (the inside just above the fade).
            static thread_local std::vector<unsigned char> zone;
            zone.assign(p.vertexCount, 0);
            for (DWORD i = 0; i < p.vertexCount; ++i) {
                float uv[2]; memcpy(uv, out.data() + size_t(i) * stride + colourAt + 8, 8);
                if (skinned_replace::ArtAlphaAt(skinned_replace::handArtAlpha, uv[0], uv[1]) < 1.f) zone[i] = 2;
            }
            for (size_t t = 0; t + 2 < tris.size(); t += 3)
                if (zone[tris[t]] == 2 || zone[tris[t + 1]] == 2 || zone[tris[t + 2]] == 2)
                    for (int k = 0; k < 3; ++k) if (!zone[tris[t + k]]) zone[tris[t + k]] = 1;
            for (DWORD i = 0; i < p.vertexCount; ++i) {
                unsigned char* d = out.data() + size_t(i) * stride;
                if (skinnedOpaqueNeutral && neutral && !BWTourGameColour) { DWORD c = 0xff000000u | neutralColour; memcpy(d + colourAt, &c, 4); }
                float uv[2]; memcpy(uv, d + colourAt + 8, 8);
                unsigned char a = static_cast<unsigned char>(std::lround(skinned_replace::ArtAlphaAt(skinned_replace::handArtAlpha, uv[0], uv[1]) * 255.f));
                if (zone[i] && withNormals) {
                    const float* q = reinterpret_cast<const float*>(d);
                    float pw[3], nw[3];
                    for (int j = 0; j < 3; ++j) {
                        pw[j] = q[0] * w[j] + q[1] * w[4 + j] + q[2] * w[8 + j] + w[12 + j];
                        nw[j] = q[3] * w[j] + q[4] * w[4 + j] + q[5] * w[8 + j];
                    }
                    a = skinned_replace::FacingAlpha(a, pw, nw, eye);
                }
                d[colourAt + 3] = a;
            }
            wristStates.Set(device);
        }
        if (!wrist && isSkinned && skinnedOpaque && SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blendWas)) && blendWas) {
            DWORD zw = 0, at = 0;
            device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zw); device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &at);
            bool constant = zw && !at;
            const unsigned char a0 = out[colourAt + 3];
            for (DWORD i = 1; i < p.vertexCount && constant; ++i) constant = out[size_t(i) * stride + colourAt + 3] == a0;
            if (constant) {
                for (DWORD i = 0; i < p.vertexCount; ++i) out[size_t(i) * stride + colourAt + 3] = 0xff;
                // [objects] skinned_opaque_neutral: no baked game lighting on a part made opaque.
                if (skinnedOpaqueNeutral && neutral && !BWTourGameColour)
                    for (DWORD i = 0; i < p.vertexCount; ++i) { DWORD c = 0xff000000u | neutralColour; memcpy(out.data() + size_t(i) * stride + colourAt, &c, 4); }
                device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
                opaqueHere = true;
                InterlockedIncrement(&madeOpaque);
            }
        }
        DWORD handTestWas = 0;
        const bool handForced = !wrist && kind == 3 && handOpaque && !opaqueHere;
        if (handForced) {
            for (DWORD i = 0; i < p.vertexCount; ++i) out[size_t(i) * stride + colourAt + 3] = 0xff;
            if (skinnedOpaqueNeutral && neutral && !BWTourGameColour)
                for (DWORD i = 0; i < p.vertexCount; ++i) { DWORD c = 0xff000000u | neutralColour; memcpy(out.data() + size_t(i) * stride + colourAt, &c, 4); }
            device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blendWas);
            device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &handTestWas);
            device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
            device->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
        }
        static thread_local std::vector<unsigned char> pnV;
        static thread_local std::vector<WORD> pnT;
        Topology* pnTopo = nullptr;
        if (smoothSkin && skinnedSmooth && withNormals && stride == 40 && size_t(p.vertexCount) + tris.size() < 60000)
            pnTopo = smoothTopo ? smoothTopo : TopologyFor(p.address, model, tris, p.vertexCount);
        const bool fade = opaqueHere && kind == 3 && handFade && skinned_replace::IsHand(p.address);
        DWORD testWas = 0, refWas = 0, funcWas = 0, zwWas = 0, cullWas = 0;
        if (fade) {
            // One-sided, so the opening at the wrist shows what is behind, not the inside of the hand.
            device->GetRenderState(D3DRENDERSTATE_CULLMODE, &cullWas); device->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_CCW);
            device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &testWas); device->GetRenderState(D3DRENDERSTATE_ALPHAREF, &refWas);
            device->GetRenderState(D3DRENDERSTATE_ALPHAFUNC, &funcWas); device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zwWas);
            device->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, TRUE); device->SetRenderState(D3DRENDERSTATE_ALPHAREF, 0x80);
            device->SetRenderState(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATEREQUAL);
        }
        const void* drawV = out.data(); DWORD drawN = p.vertexCount; const WORD* drawT = tris.data(); DWORD drawTN = DWORD(tris.size());
        if (pnTopo) {
            PnSubdivide(*pnTopo, tris, out, p.vertexCount, pnV, pnT);
            drawV = pnV.data(); drawN = DWORD(pnV.size() / 40); drawT = pnT.data(); drawTN = DWORD(pnT.size());
        }
        if (pieces && !pnTopo) { drawT = pieces->rest.data(); drawTN = DWORD(pieces->rest.size()); }   // [objects] ground_pieces: the rest, fitted
        // [objects] phial_potion_key: a listed phial potion's own key (salted index list); its log.
        if (!pnTopo && !pieces && !isSkinned && !posed && kind == 1 && p.vertexCount == 24 && p.triangleCount == 30 && (!phial_key::rules.empty() || phial_key::LogNow())) {
            const std::uint64_t card = phial_key::CardOf(p);
            const DWORD salt = phial_key::SaltFor(card);
            if (const std::vector<WORD>* s = phial_key::Salted(p.address, salt, tris)) {
                drawT = s->data(); drawTN = DWORD(s->size()); InterlockedIncrement(&phial_key::salted);
            }
            if (card && phial_key::LogNow()) phial_key::Log(device, p, card, salt, out.data(), stride, drawT, drawTN, world);
        }
        if (drawT == tris.data() && !pnTopo && !pieces && !isSkinned && !posed && (!keySplitFrom || bw_capture::CameraFrameNow() >= keySplitFrom)) {   // [objects] key_texcoords: a split key's own index list
            if (const std::vector<WORD>* splitList = SplitIndices(device, p.address, model, p.vertexCount, tris)) {
                drawT = splitList->data(); drawTN = DWORD(splitList->size()); InterlockedIncrement(&keySplitDraws);
            }
        }
        result = drawTN ? reinterpret_cast<IndexedFn>(OriginalTable[26])(device, type, outFvf, const_cast<void*>(drawV), drawN, const_cast<WORD*>(drawT), drawTN, flags) : S_OK;
        if (pieces && !pnTopo) {
            // [objects] ground_pieces: each named piece unfitted under its own key, sheared onto the plane of its lifts.
            static thread_local std::vector<unsigned char> pv;
            for (size_t pc = 0; pc < pieces->vertsOf.size(); ++pc) {
                if (!pieces->named[pc]) continue;
                const std::vector<DWORD>& vs = pieces->vertsOf[pc];
                pv.resize(vs.size() * stride);
                bool ok = true;
                for (size_t j = 0; j < vs.size() && ok; ++j) {
                    memcpy(pv.data() + j * stride, out.data() + size_t(vs[j]) * stride, stride);
                    ok = SafeCopy(pv.data() + j * stride, model + size_t(vs[j]) * 32, 12);
                }
                if (!ok) continue;
                float a = 0.f, b = 0.f, c = 0.f;
                PieceShear(model, offsets, vs, a, b, c);
                D3DMATRIX pw = world;
                pw._11 += b * world._21; pw._12 += b * world._22; pw._13 += b * world._23; pw._14 += b * world._24;
                pw._31 += c * world._21; pw._32 += c * world._22; pw._33 += c * world._23; pw._34 += c * world._24;
                pw._41 += a * world._21; pw._42 += a * world._22; pw._43 += a * world._23; pw._44 += a * world._24;
                device->SetTransform(D3DTRANSFORMSTATE_WORLD, &pw);
                const HRESULT one = reinterpret_cast<IndexedFn>(OriginalTable[26])(device, type, outFvf, pv.data(), DWORD(vs.size()), const_cast<WORD*>(pieces->trisOf[pc].data()), DWORD(pieces->trisOf[pc].size()), flags);
                if (FAILED(one)) result = one;
                InterlockedIncrement(&groundPieceDraws);
            }
            device->SetTransform(D3DTRANSFORMSTATE_WORLD, &world);
        }
        if (fade) {
            // The wrist: the texture alpha below half, blended over the scene, no depth writes.
            device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
            device->SetRenderState(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_LESS);
            device->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, FALSE);
            reinterpret_cast<IndexedFn>(OriginalTable[26])(device, type, outFvf, const_cast<void*>(drawV), drawN, const_cast<WORD*>(drawT), drawTN, flags);
            device->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, testWas); device->SetRenderState(D3DRENDERSTATE_ALPHAREF, refWas);
            device->SetRenderState(D3DRENDERSTATE_ALPHAFUNC, funcWas); device->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, zwWas);
            device->SetRenderState(D3DRENDERSTATE_CULLMODE, cullWas);
        }
        if (opaqueHere) device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, blendWas);
        if (handForced) { device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, blendWas); device->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, handTestWas); }
        if (wrist) wristStates.Restore(device);
    }
    if (worldChanged) device->SetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld);
    if (viewChanged) device->SetTransform(D3DTRANSFORMSTATE_VIEW, &savedView);
    if (projChanged) reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &savedProjection);
    if (lightChanged) device->SetRenderState(D3DRENDERSTATE_LIGHTING, savedLighting);
    InterlockedIncrement(&drawn);
    if (isSkinned) InterlockedIncrement(&skinnedDrawn);
    if (kind == 3) { InterlockedIncrement(&handDrawn); hand_probe::Seen(p.vertexCount); }
    InterlockedExchangeAdd(&oldTriangles, LONG(indexCount / 3));
    InterlockedExchangeAdd(&wholeTriangles, LONG(p.triangleCount));
    InterlockedIncrement(&AdaptedCalls);
    return true;
}
static void LogCounters(LONG frame) {
    skinned_replace::LogCounters(frame);
    temple_exterior::LogCounters(frame);
    if (!enabled || !LogFile) return;
    AcquireSRWLockExclusive(&LogLock);
    if (groundRewritten)
        fprintf(LogFile, "{\"event\":\"ground-rewritten-counters\",\"frame\":%ld,\"drawn\":%ld,\"refused\":%ld,\"named\":%ld,\"prims\":%zu}\n",
            frame, rewrittenDrawn, rewrittenRefused, rewrittenNamed, rewrittenPrims.size());
    if (uvRewritten)
        fprintf(LogFile, "{\"event\":\"uv-rewritten-counters\",\"frame\":%ld,\"drawn\":%ld,\"mismatch\":%ld}\n", frame, uvRewrittenDrawn, uvRewrittenMismatch);
    if (objectTint)
        fprintf(LogFile, "{\"event\":\"object-tint-counters\",\"frame\":%ld,\"mode\":%d,\"tinted\":%ld}\n", frame, objectTint, objectTinted);
    if (siteGhost)
        fprintf(LogFile, "{\"event\":\"site-ghost-counters\",\"frame\":%ld,\"mode\":%d,\"ghosted\":%ld,\"left\":%ld}\n", frame, siteGhost, siteGhosted, siteGhostLeft);
    if (softwareWhole)
        fprintf(LogFile, "{\"event\":\"software-whole-counters\",\"frame\":%ld,\"kept\":%ld,\"shine_drawn\":%ld,\"shine_refused\":%ld}\n", frame, softwareKept, shineDrawn, shineRefused);
    if (!phial_key::rules.empty())
        fprintf(LogFile, "{\"event\":\"phial-potion-counters\",\"frame\":%ld,\"rules\":%zu,\"salted\":%ld}\n", frame, phial_key::rules.size(), phial_key::salted);
    if (keyTexcoords)
        fprintf(LogFile, "{\"event\":\"key-split-counters\",\"frame\":%ld,\"mode\":%d,\"listed\":%zu,\"draws\":%ld}\n", frame, keyTexcoords, keySplit.size(), keySplitDraws);
    fprintf(LogFile, "{\"event\":\"objects-whole\",\"frame\":%ld,\"lifted\":%ld,\"made_opaque\":%ld,\"tl_uv\":%ld,\"topologies\":%zu,\"drawn\":%ld,\"skinned_whole\":%ld,\"skinned_rigid\":%ld,\"skinned_old_path\":%ld,\"refused\":%ld,\"last_refusal\":\"%s\",\"game_triangles\":%ld,\"whole_triangles\":%ld,\"forest_draws\":%ld,\"forest_trees\":%ld,\"forest_refused\":%ld,\"hand_drawn\":%ld,\"billboards_held\":%ld,\"mirrored_draws\":%ld,\"hand_lifted\":%ld,\"foreground\":%ld,\"eyes_drawn\":%ld,\"eyes_refused\":%ld,\"wrist_drawn\":%ld,\"reflect_drawn\":%ld,\"reflect_panes\":%ld,\"room_drawn\":%ld,\"room_refused\":%ld,\"room_mirrored\":%ld,\"room_mirror_left\":%ld,\"room_not_named\":%ld,\"fg_fit_lowered\":%ld,\"fg_lift_skipped\":%ld,\"fg_lowest\":%.3f}\n",
        frame, lifted, madeOpaque, tlUvDraws, topologies.size(), drawn, skinnedDrawn, skinnedRigidDrawn, skinned, refused, lastRefusal, oldTriangles, wholeTriangles, forestDraws, forestTrees, forestRefused, handDrawn, billboardsHeld, mirroredGroups, handLifted, foreground::draws, eyesDrawn, eyesRefused, wristDrawn, reflectDrawn, reflectPanes, roomDrawn, roomRefused, roomMirrored, roomMirrorLeft, roomNotNamed, foreground::fitLowered, foreground::liftSkipped, foreground::fitLowest);
    foreground::fitLowest = 1.f;
    if (groundFit || groundAltCount || keyLog)
        fprintf(LogFile, "{\"event\":\"ground-fit\",\"frame\":%ld,\"mode\":%d,\"mode_now\":%d,\"unfitted\":%ld,\"mod_keys\":%zu,\"layout_disagree\":%ld,\"pieces_on\":%d,\"piece_prims\":%ld,\"piece_draws\":%ld}\n", frame, groundFit, GroundFitNow(), groundUnfitted, modMeshKeys.size(), groundLayoutDisagree, GroundPiecesNow() ? 1 : 0, groundPiecePrims, groundPieceDraws);
    for (const GroundKey& k : groundKeyTable)   // [objects] key_log: every ground-fitted primitive and placement seen
        fprintf(LogFile, "{\"event\":\"ground-keys\",\"frame\":%ld,\"object\":\"%08lx\",\"mesh\":\"%08lx\",\"prim_index\":%d,\"prim\":\"%08lx\",\"verts\":%lu,\"tris\":%lu,\"mode\":%d,\"layout\":%d,\"lift\":[%.3f,%.3f],\"texture\":\"%016llX\",\"key_sent\":\"%016llX\",\"key_unfitted\":\"%016llX\",\"draws\":%ld,\"changes\":%ld,\"camera_first\":%ld,\"camera_last\":%ld}\n",
            frame, k.object, k.mesh, k.index, k.prim, k.verts, k.tris, k.mode, k.layout, k.lo, k.hi, static_cast<unsigned long long>(k.tex), static_cast<unsigned long long>(k.sent), static_cast<unsigned long long>(k.unfit), k.draws, k.changes, k.first, k.last);
    for (const ReflectKey& k : reflectKeyTable)   // [objects] reflect_keys: every primitive/pass seen, its key and how often it changed
        fprintf(LogFile, "{\"event\":\"reflect-keys\",\"frame\":%ld,\"prim\":\"%08lx\",\"pass\":%d,\"verts\":%lu,\"tris\":%lu,\"prim_texture\":\"%08lx\",\"geometry\":\"%016llX\",\"texture\":\"%016llX\",\"key\":\"%016llX\",\"draws\":%ld,\"changes\":%ld,\"camera_first\":%ld,\"camera_last\":%ld}\n",
            frame, k.prim, k.pass, k.verts, k.tris, k.texture, static_cast<unsigned long long>(k.geo), static_cast<unsigned long long>(k.tex), static_cast<unsigned long long>(k.key), k.draws, k.changes, k.first, k.last);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
} // namespace objects_whole
