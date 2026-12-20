// Temple interior: light shafts, lightmap shading and glass (28 Nov 2026, engine agent "alcoves";
// lightmap merge 29 Nov 2026, engine agent "lightmap").
// Included by RenderBridge.cpp after fire_lights; every key defaults to the old look.
//
// What the draw dump ([dump] detail=1, launches a1 and a3) showed:
// - The alcoves' pink and cyan light shafts are additive meshes of the game's light-beam object (caller
//   0x82F919, SRCALPHA/ONE, z write off, return chain [+0x30] 0x81C5B6, [+0x50] 0x83DE20, [+0xE0]
//   0x79E12C; 74 vertices, a tile of the flare texture), their colour AND brightness in the vertex
//   colour (pink 382025, cyan 0F201A at a level view; near black seen from above). The glow at each
//   alcove's top is a flare sprite of the candle-flame system ([+0x30] 0x840C5C, a quad at a fixed far
//   depth, coloured core 9E3968 / 2D5A4A then a paler halo). Remix divides a vertex colour by its largest
//   component (rtx.vertexColorIsBakedLighting), so all of these reached it at full brightness: the flat
//   pastel panels. The flame-light collector also took the coloured flares for candles and lit them warm.
// - The rooms (caller 0x82A8D9, [+0x64] = 0x858765) are drawn twice: the first pass ([+0x34] =
//   0x82F9B3) with the albedo on uv set 0, then at once the same vertices and indices ([+0x34] =
//   0x82FA61) with the lightmap on uv set 1, blended DESTCOLOR/SRCCOLOR (2x modulate). The lightmaps
//   are dark (mean 0.08-0.13, i.e. x0.16-0.26), bright only in the pools; coloured where a shaft falls.
//   The game clips room triangles itself, so a draw's vertices are not stable from frame to frame.
// - Glass (the options room's dome, the scales' bowls) comes from another renderer ([+0x64] =
//   0x853A31): an alpha-blended first pass and an additive second pass (uv set 1, a reflection map).
//
// [interior] keys (also in [interior_alt]):
//   additive_alpha=1    every additive draw indoors (SRCALPHA/ONE from 0x82F919; not the warm candle flares)
//                       has each vertex's colour brightness moved into its alpha, which Remix keeps (beams,
//                       window rays and glows no longer flare to full brightness). 0 = as before.
//   shaft_mark=1        coloured additive draws (chroma (max-min)/max above shaft_chroma and not warm, i.e. not
//                       r >= g >= b: the beams and the coloured flares, plus the halo drawn right after a
//                       coloured flare) are light: brightness into alpha as above, times shaft_alpha, fading to
//                       shaft_fade at their lowest point, marked for the renderer's emission (texture factor
//                       0xFFFEFDF7, rtx.bwCloudEmissive); they no longer make flame lights. 0 = as before.
//   shaft_alpha=F, shaft_fade=F, shaft_chroma=F
//   shaft_saturation=V  their vertex colour set so that Remix's mix toward white (rtx.vertexColorStrength V, 0.6 by
//                       default) shows the game's own colour, not a pastel. 0 = off.
//   shaft_lights=N      a point light in each coloured light beam's own colour, low in it (a fifth of its
//                       height), merged within glow_merge, N at most; range shaft_range. 0 = none (old).
//   shaft_range=R
//   lightmap_merge=1    (29 Nov, replaces the bridge-side lightmap_shade splitting) the rooms' lightmap pass,
//                       still not drawn itself, is merged into the first pass: the first pass is held until its
//                       lightmap pass, then drawn once with the albedo on stage 0 / uv set 0 and the lightmap on
//                       stage 1 / uv set 1 (MODULATE2X), uv set 1 packed into the vertex colour (u = R:G, v = B:A,
//                       16 bits over -1..3) and texture factor 0xFFFEFDF5; the renderer (rtx.bwInteriorLightmap and
//                       its Shade/Gain/Floor/Chroma/Emissive options) applies the lightmap per pixel. No extra draws,
//                       no splitting. 0 = off (old: the lightmap pass dropped, rooms unshaded).
//   glass=1             the glass renderer's alpha-blended first pass drawn opaque (green glass as in the
//                       original instead of a clear pane showing the outdoor sky). glass_glow=1 also marks it
//                       emissive (too bright: white). 0 = as before.
//
// Real light (1 Dec 2026, engine agent "real light"): the rooms lit only by sources, placed from the game's data.
//   sky_fill=F          light that indirect rays find outside the rooms (the renderer's rtx.bwInteriorSkyLight, sent on the
//                       sky-state light; 0 = none). Empty = the renderer's own setting (old).
//   exposure_ev=E       fixed exposure indoors (the EV100 the renderer's auto exposure meters at): a dim room stays dim.
//                       Empty = auto (old).
//   tonemap_shadows=S   the local tone mapper's shadow lift indoors (rtx.localtonemap.shadows, 2 by default). Empty = as
//                       outdoors (old).
//   flame_radius=R      sphere radius of the flame lights indoors (sharper shadows when small). 0 = the renderer's fixed
//                       radius (old).
//   glass_lights=N      the glass renderer's large panes (the options room's dome; horizontal size at least glass_min) each a
//                       downward spot light (daylight through the glass) at the pane's centre, cone glass_cone degrees, range
//                       glass_range, sphere radius glass_radius, colour the glass texture's mixed toward white (glass_tint).
//                       0 = none (old).
//   lightmap_lights=N   up to N lights per room placed from the room lightmaps: each lightmap's bright texel clusters (above
//                       lightmap_threshold and lightmap_relative x the lightmap's mean) give a colour and a strength; the
//                       cluster's brightest texel is found on a room triangle through its lightmap uvs (uv set 1), and the
//                       light sits lightmap_lift units off that surface toward the room, range lightmap_range x
//                       (strength / the room's strongest)^lightmap_spread (0.5), sphere radius lightmap_radius. Kept while its lightmaps are
//                       drawn. 0 = none (old).
//   light_gain_ref=M    the bridge's lights indoors (flames, beams, glass, lightmap lights) stronger in rooms whose lightmaps are
//                       brighter: power x (room lightmap mean / M)^light_gain_power (range x its square root, 1/4..8), the mean
//                       over the lightmaps drawn, by triangles, smoothed. The 2001 artists' own measure of how much light a room
//                       gets, applied to real sources. 0 = off (old).
//
// Real light 2 (2 Dec 2026, engine agent "real light 2"): what the lightmaps show round each source decides it.
//   flame_pool=F        each flame light's range follows the pool of light the room's lightmaps show round it: the bright texels
//                       of the room surfaces within flame_range, each texel given to its nearest flame, in 2-unit shells; the
//                       reach is the distance out to which the shells, summed, stay above flame_pool_base x the room mean (where
//                       the pool ends); range = F x reach (x the room gain), at least flame_min, at most flame_range; a flame with
//                       no surfaces of its own keeps flame_range. A candle that lights a small pool in
//                       the 2001 data is a small light. Learnt over probe_frames frames after a flame first shows. 0 = all flames
//                       flame_range (old).
//   flame_min=R, flame_min_frac=F (at least F x flame_range), flame_pool_base=B, probe_frames=N
//   lightmap_floor=Y    lightmap lights whose surface faces up more than Y (normal y, toward the room) are left out: a bright floor
//                       or pool bottom is lit from above (the flames there are already lights); such lights sat under the main
//                       room's pool. 0 = kept (old).
//   lightmap_occlusion=1 a lightmap light whose way back to its surface crosses another room triangle is pulled in to half the
//                       distance to it, or left out when that is under 2 units (no lights inside columns or walls). 0 = off (old).
//   lightmap_merge_dist=D lightmap lights within D units of a stronger one are left out (several lightmaps' clusters at one spot).
//                       0 = off (old).
//   figure_lights=N     each skinned model drawn after the depth-reset quad indoors (the advisors; the game lights them with lights
//                       of their own, which Remix cannot use) gets a point light between it and the camera (figure_offset x its
//                       half size toward the camera, figure_up x it above), sphere radius figure_radius x its half size, range
//                       figure_range x the room gain x sqrt(the lightmap brightness of the room surfaces within figure_probe of
//                       it / the room mean) (0.5..2), in those surfaces' colour: lit like the surfaces near it. 0 = none (old).
//   figure_range=R, figure_offset=F, figure_up=U, figure_radius=S, figure_probe=D
//   glass_disk=F        the glass light a disk light (renderer: spot with specular green = radius) of F x the pane's half width,
//                       facing down at the pane's lowest point + glass_disk_lift (the pane's box gathered over the frames, since
//                       the game clips it to the view): daylight from the whole dome, so the ring cornice under it casts its band
//                       on the walls and the statue a soft shadow. 0 = spot light at the pane's centre (old).
//   mirror_lights=1     rooms drawn a second time mirrored below a shiny floor (the main room's pool): the mirror plane found from
//                       flame pairs (same x and z, heights apart: the lowest height where two or more meet halfway and every flame below is the
//                       image of one above); flames below it are
//                       reflections and get no light, lightmap lights placed below it go to their mirror image. 0 = off (old).
//   figure_max=R        figures larger than this (half size) are not figures (room models drawn after the reset).
//   glass_emissive=E    the dome glass glows with its own texture x E (renderer rtx.bwScaledEmissive; mark 0xFFFEFCnn). 0 = off (old).
//
// Advisors and dome (3 Dec 2026, engine agent "advisors and dome", launches ad1-ad4):
//   light_budget=N      the bridge's lights indoors share N slots by priority (the sky-state light, the advisors' figure
//                       lights, the glass light, flames, shafts, lightmap lights; the advisors' and glass reservation is
//                       last frame's demand). The device keeps at most 8 lights enabled (D3D9 MaxActiveLights through the
//                       wrapper; an enable past it is dropped without an error and Remix takes only enabled lights), so the
//                       flames, enabled first, took every slot and the advisors' lights never reached Remix. 0 = off (old).
//   flame_max=N         (diagnostic) at most N flame lights indoors. -1 = flame_lights (old).
//   glass_sun=1         the glass light is the room's own 2001 "Sun Spot" from Data\Citadel\engine\<room>.glw (position,
//                       direction, hotspot/falloff cone, colour), the room picked by the centre of its .glw lights nearest
//                       the pane; glass_sun_range its range (0 = glass_range). It is outside the dome, so it needs the glass
//                       blended (glass=0; rtx.enableDirectAlphaBlendShadows False). Tried in ad2/ad3: no cornice band seen
//                       and the glass shows the sky. 0 = off (old).
//
// Every light, and the rooms' own light lists (4 Dec 2026, engine agent "all lights"): the device now takes every light the
// bridge enables (renderer d3d9.maxEnabledLights 256 with the game still told 8, d3d9.reportedMaxActiveLights), so
// light_budget can stay 0.
//   glw_lights=N        the room's 2001 light list (Data\Citadel\engine\<room>.glw, the lights the artists baked the lightmaps
//                       from) placed as real lights, the N most important: omnis as point lights, spots as spot lights (position,
//                       target, hotspot/falloff cone, colour). The room is the list whose flame markers (entries that reach less
//                       than glw_min_reach: candle and tripod placements, which the bridge's flame lights already light) match
//                       the flames drawn. Strength: the list's colour multiplier m is what the light gives a surface at the
//                       distance it was meant for (a spot: its target; an omni: the middle of its attenuation), so a physical
//                       light of range glw_gain x sqrt(m) x that distance (Remix sizes a converted light by its range: power
//                       ~ range^2). 0 = off (old).
//   glw_gain=G, glw_min_reach=R, glw_radius=S (sphere radius)
//   glw_room_gain=P     the list lights' range also x the room gain of light_gain_ref to the power P (1 = as the flames): the
//                       rooms' 2001 lightmaps are brighter than their lists alone give (ambient in the bake). 0 = off (old).
//   glw_flame_reach=F   a flame light on one of the list's flame markers takes range F x the marker's attenuation end (x the
//                       room gain), at least 2: the 2001 candles lit almost nothing (end 1), the tripods a small pool (4-9),
//                       so the rooms' pools and shadows come from the list's lights. 0 = flame_range / flame_pool (old).
//   glw_cover=D         lightmap lights within D of a placed list light (its position or a spot's target) are left out: the
//                       lightmap lights only fill what the lists do not cover. 0 = all kept (old).
//   glw_near_k=K        (27 Nov 2026) a list omni whose nearest drawn room surface (closest point of the lightmap pass's
//                       triangles, gathered per room visit) is nearer than its attenuation start is sized for K x that distance
//                       instead of the middle of its attenuation: 2001 gave every surface inside the start the same light, a
//                       physical light gives (d / s)^2 of it (the challenge room's doorway omni, a unit or two off the wall above
//                       the left arch, burnt it white). Omnis clear of every surface are unchanged. 0 = off (old).
//   glass_transmit=1    the glass renderer's opaque first pass (glass=1) carries the mark 0xFFFEFCnn (nn = glass_emissive x 32,
//                       0 if none); with renderer rtx.bwMarkedNoShadow it is seen but casts no direct shadow, so a light
//                       outside the dome (the options room's 2001 Sun Spot, from glw_lights) shines through it. 0 = off (old).
//   figure_size_ref=S   the advisors' figure light range x (its distance from the figure / S): every figure gets the same light
//                       whatever its size (the smaller evil advisor had its light much closer). 0 = off (old).
//   figure_room_gain=0  the advisors' light without the room gain (light_gain_ref): the 2001 advisors are lit alike in every room
//                       (faces ~134-156 good, ~46-48 evil); with the gain the bright side rooms burnt them. 1 = with it (old).
//   figure_tex_power=P  (6 Dec 2026) a figure's light range x (its texture's mean luma / the brightest figure texture's seen in the room)^P.
//                       The game lights both advisors alike (mean TL colour 0.61-0.66 grey for each, launch hf1) and draws
//                       texture x that light, so the 2001 evil advisor is as much darker than the good one as his dark red
//                       texture (mean luma 0.19 vs 0.44). Remix lit by the same camera-side light compresses that contrast
//                       (the light's specular and the tone curve add about the same to both), so the evil came out ~1.7x
//                       too bright. The light follows the figure's own texture instead of a name. 0 = off (old).
//   figure_matte=1      (8 Dec 2026) the advisors (skinned models drawn by the Hand's renderer indoors, not the Hand) carry
//                       texture factor 0xFFFEFDF8; the renderer's rtx.bwMarkedSpecular scales their specular reflection (base
//                       reflectivity). The 2001 advisors were lit diffuse only (vertex lighting x texture); path traced, the
//                       legacy material's specular (roughness 0.7, F0 ~0.04) under a light beside the camera adds about the
//                       same to both faces, which is more than the evil advisor's own diffuse (dark red texture, linear albedo
//                       ~0.03 vs ~0.16): his face came out ~1.7x too bright, the good one's only a little.
//                       With rtx.bwMarkedPrimaryOnly the mark also keeps them out of reflections and room shadows: the game draws
//                       them after its depth-reset quad as an overlay (one draw each, no mirrored copy, dump adv-d1), but in Remix
//                       they are real models ~10 units in front of the camera, which the pool and polished floor mirrored upside
//                       down. 0 = no mark (old).
//
// Metal and island lights (15 Dec 2026, engine agent "temple metal"; user: true path-traced metal with a few small real lights,
// and "room light sounds good" for the map table):
//   metal_lights=N      the polished metal props (every primitive the game draws with its chrome renderer, which [objects]
//                       reflect_whole sends whole: the options room's statue and scales, the orrery's sun, planets, spike and
//                       rings), boxes merged within metal_merge, the metal_props largest of at least metal_min half size, each
//                       ringed by N small point lights: at metal_gap x its horizontal radius outside that radius, alternately at
//                       metal_height and metal_height x (1 - metal_spread) of its height, a quarter step round from the world x
//                       axis; range metal_range x the light's distance from the prop's centre (the same light on a prop of any
//                       size), sphere radius metal_radius (a crisp highlight), colour metal_colour; with metal_cover C > 0 a spot
//                       aimed at the prop's centre whose cone just covers C x the prop's larger half size (radius or half
//                       height), so the walls round it get little of it (0 = point lights). Placed from the props alone:
//                       no room or prop is named. 0 = none (old).
//   metal_props=P, metal_gap=G, metal_height=H, metal_spread=S, metal_range=R, metal_radius=S, metal_min=M, metal_merge=D,
//   metal_cover=C, metal_colour=r,g,b
//   metal_fill=T:G,...  (21 Nov round 2) a short table keyed by prop: the props with a piece whose base texture's Remix key is T (hex,
//                       the key the layers use; the orrery's sun/planets 20409C7AD0126DD6) also get metal_fill_lights broad soft point lights,
//                       metal_fill_out x their horizontal radius from the axis at metal_fill_height of their height, sphere radius
//                       metal_fill_radius, range metal_fill_range x G x that radius. For a prop whose metal spans its room (the
//                       orrery's bands, not sent by the chrome route) the tight spots light only the core; no general measure of
//                       that was found, hence the table. Empty / metal_fill_lights=0 = none (old).
//   metal_fill_lights=N, metal_fill_range=R, metal_fill_radius=S, metal_fill_height=H, metal_fill_out=O
//   metal_fill_low=L    (round 3) every second fill light at L x the prop's height instead (low: the bands' undersides and a
//                       highlight on the globes seen from the low room camera). -1 = all at metal_fill_height (old).
//   table_light=1       a warm-white spot straight down over the map table's island (the land part of the mesh [interior]
//                       table_island draws, its main matrix): table_light_height x the island's horizontal radius above its top,
//                       cone wide enough for table_light_cover x that radius at the island's middle height, range
//                       table_light_range x that distance, sphere radius table_light_radius, colour table_light_colour.
//                       Needs table_island=1. 0 = off (old).
//   table_light_height=H, table_light_range=R, table_light_radius=S, table_light_cover=C, table_light_colour=r,g,b
//
// Back-baked surfaces (21 Nov 2026, engine agent "library"; user: "Header text in the library looks doubled up" / dark):
//   backlit_lights=N    room primitives whose stored vertex normals point the other way from their drawn winding (offline over
//                       every Data\Citadel\engine\*_l3d.zzz: 44 primitives of the library, credits_l3d - its seven hanging scrolls,
//                       sheet, body and rollers - and 6 of the save room, its one scroll; none in any other room). The 2001 lightmaps
//                       were baked with those normals, so these surfaces carry the light of the sources BEHIND them (the library's
//                       two Sun Spots outside its windows) on the side the room sees: the bright tan scrolls. Path traced, that side
//                       gets only the room-side lights and the scrolls went dark (headers dark olive on dark parchment). Each such
//                       primitive, while its lightmap pass is drawn and its lightmap (mean under its visible triangles) is at least
//                       backlit_min x the room mean, gets a point light on its visible side: backlit_lift x its half size off its
//                       centre along its visible-side normal, in its lightmap's colour, range backlit_range x sqrt(2 x that
//                       lightmap mean) x the room gain, sphere radius backlit_radius; lights within backlit_merge of a larger one
//                       are left out (a scroll's sheet, body and rollers give one light). No room or position is named; rooms
//                       without such primitives are untouched. 0 = none (old).
//   backlit_range=R, backlit_lift=F, backlit_radius=S, backlit_min=M, backlit_merge=D
//   backlit_cover=C     each such light a spot aimed back at the surface, its cone just over C x the surface's half size (the
//                       light stays on the scroll, not the walls round it). 0 = point lights.
//   backlit_soft=F      (21 Nov round 2) the spot's full-strength cone as a fraction of its cone (0.75 old): the parchment's edges
//                       as bright as its centre with lift 2 and cover 1.25 (the corners inside the cone).
//   backlit_text=1      title surfaces too: room primitives that carry one of the game's shadowed titles (black_factor's coloured
//                       copy, unprojected, within 1 unit of one of the primitive's visible triangles) and whose lightmap is at
//                       least backlit_text_min x the room mean. The library's "Village Help" banner: its 2001 lightmap 0.31 (3.6 x
//                       the room), lit in 2001 by the room's centre omni at full strength (its 3ds attenuation starts at 24, the
//                       banner is 23 away), which the path-traced room's list light (range ~45 at 23) lights ~1/200 as much as
//                       the scrolls; dark olive letters on a dark board. 0 = off (old).
//   backlit_text_min=M  (1.5) the main room's two title boards (lightmap 2.2-2.7 x the room) stay as they are at 3: the user
//                       approved that room's light.
//   backlit_deficit=1   the light added is only what the surface lacks: the target (range/lift)^2 less what the bridge's flames,
//                       lightmap lights and list lights already give it (range/distance)^2 x cos, unoccluded; none below 10% of
//                       the target. 0 = the whole target (old).
namespace interior_look {
static inline float Luma(const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

// ---- additive draws: light shafts, flares, window rays ------------------------------------------------
// kind 1: coloured (a shaft or a coloured flare), 2: the halo sprite drawn right after a coloured flare,
// 3: any other additive draw (candle flares, window rays), only for additive_alpha.
struct SpriteKind { int kind = 0; float colour[3] = {}; float brightness = 0.f; bool flare = false, beam = false; };
static LONG lastCoreFrame = -1; static float lastCore[2] = {};
static SpriteKind ClassifyAdditive(IDirect3DDevice7* d, void* caller, const void* returnSlot, DWORD fvf, const void* vertices, DWORD count) {
    SpriteKind out;
    const interior::Look& l = *interior::look;
    if (!interior::Inside() || (!l.shaftMark && !l.additiveAlpha)) return out;
    if (caller != reinterpret_cast<void*>(0x0082f919) || !returnSlot || !vertices || count < 3) return out;
    const DWORD stride = TlStride(fvf);
    if (!stride) return out;
    DWORD blend = 0, src = 0, dst = 0;
    if (FAILED(d->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blend)) || !blend) return out;
    d->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src);
    if (FAILED(d->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst)) || dst != D3DBLEND_ONE || src != D3DBLEND_SRCALPHA) return out;
    DWORD parent = 0;
    SafeCopy(&parent, static_cast<const DWORD*>(returnSlot) + 0x30 / 4, 4);
    out.flare = parent == 0x00840c5c && count <= 16;
    DWORD beamParent = 0;   // the game's light-beam meshes: [+0x30] 0x81C5B6, [+0x50] 0x83DE20
    out.beam = parent == 0x0081c5b6 && SafeCopy(&beamParent, static_cast<const DWORD*>(returnSlot) + 0x50 / 4, 4) && beamParent == 0x0083de20;
    double c[3] = {}, sx = 0, sy = 0;
    for (DWORD k = 0; k < count; ++k) {
        TLVertex v; if (!SafeCopy(&v, static_cast<const unsigned char*>(vertices) + k * stride, sizeof(v))) return out;
        c[0] += (v.diffuse >> 16) & 0xff; c[1] += (v.diffuse >> 8) & 0xff; c[2] += v.diffuse & 0xff; sx += v.x; sy += v.y;
    }
    for (int k = 0; k < 3; ++k) out.colour[k] = float(c[k] / count / 255.);
    sx /= count; sy /= count;
    const float mx = (std::max)(out.colour[0], (std::max)(out.colour[1], out.colour[2]));
    const float mn = (std::min)(out.colour[0], (std::min)(out.colour[1], out.colour[2]));
    out.brightness = mx;
    const bool warm = out.colour[0] >= out.colour[1] && out.colour[1] >= out.colour[2];
    const bool coloured = l.shaftMark && mx > 0.f && (mx - mn) / mx > l.shaftChroma && !warm;
    const bool halo = l.shaftMark && out.flare && lastCoreFrame == Frames && std::fabs(float(sx) - lastCore[0]) < 3.f && std::fabs(float(sy) - lastCore[1]) < 3.f;
    lastCoreFrame = -1;
    if (coloured) { out.kind = 1; if (out.flare) { lastCoreFrame = Frames; lastCore[0] = float(sx); lastCore[1] = float(sy); } }
    else if (halo) out.kind = 2;
    else if (l.additiveAlpha && !(out.flare && warm)) out.kind = 3;   // candle flares keep their look
    return out;
}
// The vertex alpha: x brightness (Remix drops a vertex colour's brightness); shafts also x shaft_alpha,
// fading smoothly to 0 at the bottom 20% and dissolving silhouette edges via view-angle Fresnel on beam cones.
static void ShaftAlpha(void* vertices, DWORD count, DWORD stride, float brightness, bool shaft, bool beam, const WORD* indices, DWORD indexCount, std::vector<DWORD>& saved) {
    const interior::Look& l = *interior::look;
    const CpuCamera camera = CpuCamera::Read();
    static thread_local std::vector<float> h; h.assign(count, 0.f);
    static thread_local std::vector<std::array<float, 3>> pos, norm, welded;
    pos.assign(count, {0.f, 0.f, 0.f});
    float lo = 1e30f, hi = -1e30f; bool heights = shaft && camera.valid;
    unsigned char* base = static_cast<unsigned char*>(vertices);
    saved.resize(count);
    for (DWORD k = 0; k < count; ++k) {
        TLVertex v; memcpy(&v, base + size_t(k) * stride, sizeof(v));
        saved[k] = v.diffuse;
        float w[3];
        if (heights && v.rhw > 0.f && camera.Unproject(v.x, v.y, v.rhw, 0.f, w)) {
            pos[k] = {w[0], w[1], w[2]};
            h[k] = w[1]; lo = (std::min)(lo, w[1]); hi = (std::max)(hi, w[1]);
        } else {
            heights = false;
        }
    }
    bool doFresnel = false;
    float eye[3] = {};
    if (beam && heights && count >= 3) {
        const DWORD nIdx = indices ? indexCount : count;
        if (nIdx >= 3) {
            norm.assign(count, {0.f, 0.f, 0.f});
            for (DWORD tri = 0; tri + 2 < nIdx; tri += 3) {
                const DWORD i0 = indices ? indices[tri] : tri;
                const DWORD i1 = indices ? indices[tri + 1] : tri + 1;
                const DWORD i2 = indices ? indices[tri + 2] : tri + 2;
                if (i0 >= count || i1 >= count || i2 >= count) continue;
                const auto& p0 = pos[i0]; const auto& p1 = pos[i1]; const auto& p2 = pos[i2];
                const float e1[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]};
                const float e2[3] = {p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]};
                const float fn[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
                for (DWORD vi : {i0, i1, i2}) {
                    norm[vi][0] += fn[0]; norm[vi][1] += fn[1]; norm[vi][2] += fn[2];
                }
            }
            if (count <= 512) {
                welded = norm;
                for (DWORD va = 0; va < count; ++va) {
                    for (DWORD vb = va + 1; vb < count; ++vb) {
                        const float dx = pos[va][0] - pos[vb][0], dy = pos[va][1] - pos[vb][1], dz = pos[va][2] - pos[vb][2];
                        if (dx * dx + dy * dy + dz * dz < 0.04f) {
                            const float dp = norm[va][0] * norm[vb][0] + norm[va][1] * norm[vb][1] + norm[va][2] * norm[vb][2];
                            if (dp >= 0.f) {
                                for (int j = 0; j < 3; ++j) { welded[va][j] += norm[vb][j]; welded[vb][j] += norm[va][j]; }
                            }
                        }
                    }
                }
                norm.swap(welded);
            }
            const float camD[3] = {-camera.t[0], -camera.t[1], -camera.t[2]};
            for (int j = 0; j < 3; ++j) eye[j] = camD[0] * camera.inv[0 * 3 + j] + camD[1] * camera.inv[1 * 3 + j] + camD[2] * camera.inv[2 * 3 + j];
            doFresnel = true;
        }
    }
    for (DWORD k = 0; k < count; ++k) {
        // Per vertex: its own brightness (the shafts fade by vertex colour too).
        const DWORD c0 = saved[k];
        const float own = (std::max)(float((c0 >> 16) & 0xff), (std::max)(float((c0 >> 8) & 0xff), float(c0 & 0xff))) / 255.f;
        DWORD rgb = c0 & 0x00ffffffu;
        if (shaft && l.shaftSaturation > 0.f && own > 0.f) {
            // Remix shows a vertex colour as 1 + strength x (c / max - 1) (rtx.vertexColorStrength); set c so that
            // it shows the game's hue at its own saturation.
            rgb = 0;
            for (int s = 0; s < 3; ++s) {
                const float n = float((c0 >> (8 * s)) & 0xff) / 255.f / own;
                const float c = (std::min)(1.f, (std::max)(0.f, 1.f + (n - 1.f) / l.shaftSaturation));
                rgb |= DWORD(c * 255.f + .5f) << (8 * s);
            }
        }
        float f = (brightness > 0.f ? own : 0.f) * (shaft ? l.shaftAlpha : 1.f);
        if (heights && hi - lo > 1e-3f) {
            const float ht = (std::min)(1.f, (std::max)(0.f, (h[k] - lo) / (hi - lo)));
            float vf = l.shaftFade + (1.f - l.shaftFade) * ht;
            if (beam) {
                const float bt = (std::min)(1.f, ht / 0.35f);
                vf *= bt * bt * (3.f - 2.f * bt);
            }
            f *= vf;
        }
        if (doFresnel) {
            const float nx = norm[k][0], ny = norm[k][1], nz = norm[k][2];
            const float nLen2 = nx * nx + ny * ny + nz * nz;
            const float vx = eye[0] - pos[k][0], vy = eye[1] - pos[k][1], vz = eye[2] - pos[k][2];
            const float vLen2 = vx * vx + vy * vy + vz * vz;
            if (nLen2 > 1e-12f && vLen2 > 1e-12f) {
                const float ndotv = std::fabs(nx * vx + ny * vy + nz * vz) / std::sqrt(nLen2 * vLen2);
                const float sat = (std::min)(1.f, (std::max)(0.f, ndotv));
                f *= std::pow(sat, 2.2f);
            }
        }
        const DWORD a = DWORD((std::min)(255.f, float(c0 >> 24) * f + .5f));
        const DWORD c = rgb | (a << 24);
        memcpy(base + size_t(k) * stride + 16, &c, 4);
    }
}
// shaft_lights: a light in a coloured light beam's own colour, low in it (a fifth of its height). Only the
// beam meshes: flare quads sit at one fixed far depth, other coloured additive draws are small glows.
static void CollectShaftLight(const void* vertices, DWORD stride, DWORD count, const WORD* indices, DWORD indexCount, const SpriteKind& s) {
    const interior::Look& l = *interior::look;
    if (l.shaftLights <= 0 || !s.beam || s.brightness < l.shaftMin * 0.25f) return;
    const CpuCamera camera = CpuCamera::Read();
    if (!camera.valid) return;
    static thread_local std::vector<std::array<float, 3>> p; p.clear();
    float lo = 1e30f, hi = -1e30f, rlo = 1e30f, rhi = 0.f;
    const DWORD n = indices ? indexCount : count;
    for (DWORD k = 0; k < n; ++k) {
        const DWORD i = indices ? indices[k] : k; if (i >= count) return;
        TLVertex v; memcpy(&v, static_cast<const unsigned char*>(vertices) + size_t(i) * stride, sizeof(v));
        float w[3];
        if (!(v.rhw > 0.f) || !camera.Unproject(v.x, v.y, v.rhw, 0.f, w)) continue;
        p.push_back({w[0], w[1], w[2]}); lo = (std::min)(lo, w[1]); hi = (std::max)(hi, w[1]);
        rlo = (std::min)(rlo, v.rhw); rhi = (std::max)(rhi, v.rhw);
    }
    if (p.empty() || rhi - rlo < 1e-6f) return;
    float at[3] = {}; int m = 0;
    for (const auto& q : p) if (q[1] <= lo + (hi - lo) / 3.f) { for (int k = 0; k < 3; ++k) at[k] += q[k]; ++m; }
    if (!m) return;
    for (int k = 0; k < 3; ++k) at[k] /= float(m);
    at[1] = lo + 0.2f * (hi - lo);
    fire_lights::Glow g = {{at[0], at[1], at[2]}, {s.colour[0], s.colour[1], s.colour[2]}, 1, l.shaftRange};
    const float merge2 = l.glowMerge * l.glowMerge;
    for (fire_lights::Glow& q : fire_lights::glowNow) {
        const float dx = q.p[0] - g.p[0], dy = q.p[1] - g.p[1], dz = q.p[2] - g.p[2];
        if (dx * dx + dy * dy + dz * dz <= merge2) {
            for (int k = 0; k < 3; ++k) { q.p[k] = (q.p[k] * q.n + g.p[k]) / float(q.n + 1); q.c[k] = (q.c[k] * q.n + g.c[k]) / float(q.n + 1); }
            ++q.n; return;
        }
    }
    if (fire_lights::glowNow.size() < 64) fire_lights::glowNow.push_back(g);
}

// ---- lightmap merge -------------------------------------------------------------------------------
// The room's first pass is held until its lightmap pass (the next draw, same vertices and indices) shows
// which lightmap it gets; then it is drawn once with both textures (albedo stage 0 / uv set 0, lightmap
// stage 1 / uv set 1, MODULATE), the lightmap uvs packed into the vertex colour (the renderer reads only
// one uv set per vertex) and texture factor 0xFFFEFDF5, and the renderer (rtx.bwInteriorLightmap) applies
// the lightmap per pixel. The lightmap pass itself stays out. Anything else arriving first draws the held
// pass as it was.
static volatile LONG mergedDraws = 0, unmatched = 0, outOfRange = 0;
// Only the states the two passes differ in are read and set (a full state capture per room draw, ~200 Get
// calls through the wrappers, made the main room's frame 100 ms).
static const D3DRENDERSTATETYPE kRs[] = {D3DRENDERSTATE_ALPHABLENDENABLE, D3DRENDERSTATE_SRCBLEND, D3DRENDERSTATE_DESTBLEND,
    D3DRENDERSTATE_ZWRITEENABLE, D3DRENDERSTATE_ZFUNC, D3DRENDERSTATE_ALPHATESTENABLE, D3DRENDERSTATE_TEXTUREFACTOR};
static const int kRsCount = int(sizeof(kRs) / sizeof(kRs[0]));
static const D3DTEXTURESTAGESTATETYPE kTs[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1,
    D3DTSS_ALPHAARG2, D3DTSS_TEXCOORDINDEX};
static const int kTsCount = int(sizeof(kTs) / sizeof(kTs[0]));
struct Mini {
    DWORD rs[kRsCount] = {}, ts[2][kTsCount] = {}, stage2 = D3DTOP_DISABLE;
    void Get(IDirect3DDevice7* d) {
        for (int k = 0; k < kRsCount; ++k) d->GetRenderState(kRs[k], &rs[k]);
        for (DWORD t = 0; t < 2; ++t) for (int k = 0; k < kTsCount; ++k) d->GetTextureStageState(t, kTs[k], &ts[t][k]);
        d->GetTextureStageState(2, D3DTSS_COLOROP, &stage2);
    }
    void Set(IDirect3DDevice7* d, const Mini& now) const {   // only what differs from `now`
        for (int k = 0; k < kRsCount; ++k) if (rs[k] != now.rs[k]) d->SetRenderState(kRs[k], rs[k]);
        for (DWORD t = 0; t < 2; ++t) for (int k = 0; k < kTsCount; ++k) if (ts[t][k] != now.ts[t][k]) d->SetTextureStageState(t, kTs[k], ts[t][k]);
        if (stage2 != now.stage2) d->SetTextureStageState(2, D3DTSS_COLOROP, stage2);
    }
};
struct Pending {
    bool active = false; D3DPRIMITIVETYPE type = D3DPT_TRIANGLELIST; DWORD fvf = 0, count = 0, indexCount = 0, flags = 0;
    void* caller = nullptr; const void* vb = nullptr; const WORD* ib = nullptr;
    std::vector<unsigned char> v; std::vector<WORD> idx; Mini state; IDirectDrawSurface7* tex0 = nullptr;
};
static Pending pending;
static bool Defer(IDirect3DDevice7* d, D3DPRIMITIVETYPE type, DWORD fvf, void* vertices, DWORD count, WORD* indices, DWORD indexCount, DWORD flags, void* caller) {
    if (!interior::look->lightmapMerge || pending.active || type != D3DPT_TRIANGLELIST || !vertices || !indices || !indexCount || indexCount % 3) return false;
    if (((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT) < 2 || !(fvf & D3DFVF_DIFFUSE)) return false;
    const DWORD stride = TlStride(fvf); if (!stride) return false;
    pending.state.Get(d);
    if ((pending.state.ts[0][6] & 0xffff) != 0) return false;   // albedo on uv set 0
    pending.type = type; pending.fvf = fvf; pending.count = count; pending.indexCount = indexCount; pending.flags = flags; pending.caller = caller;
    pending.vb = vertices; pending.ib = indices;
    pending.v.assign(static_cast<unsigned char*>(vertices), static_cast<unsigned char*>(vertices) + size_t(count) * stride);
    pending.idx.assign(indices, indices + indexCount);
    pending.tex0 = nullptr; d->GetTexture(0, &pending.tex0);
    pending.active = true;
    return true;
}
static bool Matches(const void* vertices, DWORD count, const WORD* indices, DWORD indexCount) {
    return pending.active && vertices == pending.vb && indices == pending.ib && count == pending.count && indexCount == pending.indexCount &&
        memcmp(indices, pending.idx.data(), indexCount * sizeof(WORD)) == 0;
}
// uv set 1 into the diffuse colour: u in R:G, v in B:A, 16 bits each over -1..3 (the renderer's decode).
static bool PackLightmapUv(DWORD fvf, unsigned char* vertices, DWORD count) {
    const DWORD stride = TlStride(fvf); if (!stride) return false;
    const DWORD diffuseOffset = 16, uv1Offset = 16 + 4 + ((fvf & D3DFVF_SPECULAR) ? 4 : 0) + 8;
    if (uv1Offset + 8 > stride) return false;
    for (DWORD k = 0; k < count; ++k) {
        unsigned char* p = vertices + size_t(k) * stride;
        float uv[2]; memcpy(uv, p + uv1Offset, 8);
        DWORD q[2];
        for (int c = 0; c < 2; ++c) {
            float x = (uv[c] + 1.f) * 0.25f;
            if (!(x >= 0.f && x <= 1.f)) { InterlockedIncrement(&outOfRange); x = x > 1.f ? 1.f : 0.f; }
            q[c] = DWORD(x * 65535.f + .5f);
        }
        const DWORD packed = ((q[0] >> 8) << 16) | ((q[0] & 0xff) << 8) | (q[1] >> 8) | ((q[1] & 0xff) << 24);
        memcpy(p + diffuseOffset, &packed, 4);
    }
    return true;
}
// Draws the held pass; with `lightmap` the device's current draw is its lightmap pass (lightmap on stage 0, uv set 1).
template <class DrawFn>
static void Flush(IDirect3DDevice7* d, bool lightmap, DrawFn draw) {
    if (!pending.active) return;
    pending.active = false;
    Mini now; now.Get(d);
    IDirectDrawSurface7* nowTex[2] = {};
    for (DWORD t = 0; t < 2; ++t) d->GetTexture(t, &nowTex[t]);
    const bool merge = lightmap && (now.ts[0][6] & 0xffff) == 1 && nowTex[0] && PackLightmapUv(pending.fvf, pending.v.data(), pending.count);
    if (!lightmap) InterlockedIncrement(&unmatched);
    Mini want = pending.state;
    if (merge) {
        const DWORD stage1[kTsCount] = {D3DTOP_MODULATE2X, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_SELECTARG1, D3DTA_CURRENT, D3DTA_CURRENT, 1};
        for (int k = 0; k < kTsCount; ++k) want.ts[1][k] = stage1[k];
        want.stage2 = D3DTOP_DISABLE;
        want.rs[kRsCount - 1] = 0xFFFEFDF5u;   // texture factor: the renderer's lightmapped-room mark
    }
    want.Set(d, now);
    d->SetTexture(0, pending.tex0);
    if (merge) d->SetTexture(1, nowTex[0]);
    draw(pending.type, pending.fvf, pending.v.data(), pending.count, pending.idx.data(), pending.indexCount, pending.flags, pending.caller);
    if (merge) InterlockedIncrement(&mergedDraws);
    now.Set(d, want);
    for (DWORD t = 0; t < 2; ++t) { d->SetTexture(t, nowTex[t]); if (nowTex[t]) nowTex[t]->Release(); }
    if (pending.tex0) pending.tex0->Release();
    pending.tex0 = nullptr;
}
// ---- real light: glass panes and lightmap clusters ------------------------------------------------------
static void CameraPosition(const CpuCamera& c, float out[3]) {
    const float d[3] = {-c.t[0], -c.t[1], -c.t[2]};
    for (int j = 0; j < 3; ++j) out[j] = d[0] * c.inv[0 * 3 + j] + d[1] * c.inv[1 * 3 + j] + d[2] * c.inv[2 * 3 + j];
}
struct Pane { float lo[3], hi[3], sum[3]; float c[3]; int n; };
static std::vector<Pane> panesNow, panesLast;
// ---- [interior] glass_sun: the rooms' own 2001 light lists (Data\Citadel\engine\<room>.glw) ------------------
// Each .glw is a list of 196-byte records: uint32 size, uint32 type (0 omni, 1 spot), then floats: colour rgb,
// position xyz, target xyz, a 3x3 frame, position again, then 50, 0, hotspot and falloff (degrees, full cone; -1
// for an omni) and the attenuation start/end; the light's name at byte 128 ("Sun Spot_SIZE_0_", "candle_SIZE_8_66").
// The positions are in the coordinates the bridge reconstructs indoors (the options room's tripods: .glw
// 57.17,1.91,98.77, flame sprites 57,0,99). The artists baked the 2001 lightmaps from these lights; the options
// room's dome is lit by a "Sun Spot" 102 units up, off to one side, through the glass, which is what makes the ring
// cornice cast the dark band on the walls (an offline ray cast of options_l3d with that light shows it; a light at
// the dome's centre or just under the glass does not).
struct GlwLight { int type; float colour[3], p[3], target[3], hotspot, falloff, attStart, attEnd; char name[48]; int room;
    float nearDist; };   // [interior] glw_near_k: the nearest room surface seen this visit (1e30 = none yet)
struct GlwRoom { float centre[3]; int lights; };
static std::vector<GlwLight> glwLights;
static std::vector<GlwRoom> glwRooms;
static bool glwLoaded = false;
static void LoadGlw() {
    if (glwLoaded) return;
    glwLoaded = true;
    wchar_t dir[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, dir, MAX_PATH)) return;
    if (wchar_t* slash = wcsrchr(dir, L'\\')) *slash = 0;
    wchar_t pattern[MAX_PATH] = {};
    swprintf_s(pattern, L"%s\\Data\\Citadel\\engine\\*.glw", dir);
    WIN32_FIND_DATAW fd = {};
    HANDLE find = FindFirstFileW(pattern, &fd);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        wchar_t path[MAX_PATH] = {};
        swprintf_s(path, L"%s\\Data\\Citadel\\engine\\%s", dir, fd.cFileName);
        FILE* f = nullptr;
        if (_wfopen_s(&f, path, L"rb") || !f) continue;
        std::vector<unsigned char> b;
        unsigned char chunk[4096]; size_t got;
        while ((got = fread(chunk, 1, sizeof(chunk), f)) > 0 && b.size() < (1u << 20)) b.insert(b.end(), chunk, chunk + got);
        fclose(f);
        const int room = int(glwRooms.size());
        GlwRoom r = {{0.f, 0.f, 0.f}, 0};
        for (size_t o = 0; o + 196 <= b.size();) {
            DWORD size = 0, type = 0; memcpy(&size, &b[o], 4); memcpy(&type, &b[o + 4], 4);
            if (size < 196 || o + size > b.size()) break;
            float v[30]; memcpy(v, &b[o + 8], sizeof(v));
            GlwLight g = {};
            g.type = int(type); g.room = room; g.nearDist = 1e30f;
            for (int j = 0; j < 3; ++j) { g.colour[j] = v[j]; g.p[j] = v[3 + j]; g.target[j] = v[6 + j]; }
            g.hotspot = v[26]; g.falloff = v[27]; g.attStart = v[28]; g.attEnd = v[29];
            memcpy(g.name, &b[o + 128], sizeof(g.name) - 1);
            bool finite = true; for (float x : v) finite = finite && std::isfinite(x);
            if (finite) { glwLights.push_back(g); for (int j = 0; j < 3; ++j) r.centre[j] += g.p[j]; ++r.lights; }
            o += size;
        }
        if (r.lights) for (int j = 0; j < 3; ++j) r.centre[j] /= float(r.lights);
        glwRooms.push_back(r);
        if (LogFile) {
            char name[MAX_PATH] = {}; WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, MAX_PATH, nullptr, nullptr);
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"interior-glw\",\"file\":\"%s\",\"lights\":%d,\"centre\":[%.1f,%.1f,%.1f]}\n", name, r.lights, r.centre[0], r.centre[1], r.centre[2]);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
    } while (FindNextFileW(find, &fd));
    FindClose(find);
}
// The room whose 2001 lights centre (horizontally) nearest p, within 60 units; its spot named "Sun Spot" (the brightest if several).
static const GlwLight* GlwSun(const float p[3]) {
    LoadGlw();
    int best = -1; float bestD = 60.f * 60.f;
    for (size_t k = 0; k < glwRooms.size(); ++k) {
        const float dx = glwRooms[k].centre[0] - p[0], dz = glwRooms[k].centre[2] - p[2];
        if (glwRooms[k].lights && dx * dx + dz * dz < bestD) { bestD = dx * dx + dz * dz; best = int(k); }
    }
    const GlwLight* sun = nullptr;
    for (const GlwLight& g : glwLights)
        if (g.room == best && g.type == 1 && !strncmp(g.name, "Sun Spot", 8) && (!sun || Luma(g.colour) > Luma(sun->colour))) sun = &g;
    return sun;
}
// [interior] glw_lights: the room whose flame markers match the flames drawn last frame (most matches; kept when none match).
static int glwRoomNow = -1;
static volatile LONG glwLit = 0, glwMatched = 0;
static int GlwPickRoom(float minReach) {
    LoadGlw();
    if (!interior::Inside()) { glwRoomNow = -1; return -1; }
    std::vector<int> hits(glwRooms.size(), 0);
    for (const fire_lights::Point& f : fire_lights::previous) {
        for (const GlwLight& g : glwLights) {
            if (g.attEnd >= minReach) continue;
            const float dx = g.p[0] - f.p[0], dy = g.p[1] - f.p[1], dz = g.p[2] - f.p[2];
            if (dx * dx + dy * dy + dz * dz < 16.f) { ++hits[size_t(g.room)]; break; }
        }
    }
    int best = -1, bestHits = 0;
    for (size_t k = 0; k < hits.size(); ++k) if (hits[k] > bestHits) { bestHits = hits[k]; best = int(k); }
    InterlockedExchange(&glwMatched, bestHits);
    if (best >= 0) glwRoomNow = best;
    return glwRoomNow;
}
// A list light and the range a bridge light of the same power has.
struct GlwPlaced { const GlwLight* g; float range; };
static float GlwRange(const GlwLight& g, float gain, float nearK = 0.f) {
    const float m = (std::max)(g.colour[0], (std::max)(g.colour[1], g.colour[2]));
    if (!(m > 0.f)) return 0.f;
    float d = .5f * (g.attStart + g.attEnd);
    if (g.type == 1) {
        const float tx = g.target[0] - g.p[0], ty = g.target[1] - g.p[1], tz = g.target[2] - g.p[2];
        d = std::sqrt(tx * tx + ty * ty + tz * tz);
    }
    // [interior] glw_near_k=K: an omni whose nearest room surface s is closer than its attenuation start (2001 lit everything
    // inside the start at full strength) is sized for K x s instead, so that surface gets about the 2001 light rather than
    // (d / s)^2 of it (the challenge room's doorway omni burnt the wall above the arch white).
    if (nearK > 0.f && g.type == 0 && g.nearDist < g.attStart) d = (std::min)(d, nearK * (std::max)(g.nearDist, .5f));
    return gain * std::sqrt(m) * (std::max)(1.f, d);
}
// Distance from p to triangle (a, b, c) (closest point, Ericson's regions).
static float PointTriangleDistance(const float p[3], const float a[3], const float b[3], const float c[3]) {
    auto sub = [](const float* x, const float* y, float* o) { for (int j = 0; j < 3; ++j) o[j] = x[j] - y[j]; };
    auto dot = [](const float* x, const float* y) { return x[0] * y[0] + x[1] * y[1] + x[2] * y[2]; };
    float ab[3], ac[3], ap[3], q[3];
    sub(b, a, ab); sub(c, a, ac); sub(p, a, ap);
    const float d1 = dot(ab, ap), d2 = dot(ac, ap);
    auto dist = [&](const float* x) { float e[3]; sub(p, x, e); return std::sqrt(dot(e, e)); };
    if (d1 <= 0.f && d2 <= 0.f) return dist(a);
    float bp[3]; sub(p, b, bp);
    const float d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0.f && d4 <= d3) return dist(b);
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.f && d1 >= 0.f && d3 <= 0.f) { const float v = d1 / (d1 - d3); for (int j = 0; j < 3; ++j) q[j] = a[j] + v * ab[j]; return dist(q); }
    float cp[3]; sub(p, c, cp);
    const float d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0.f && d5 <= d6) return dist(c);
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.f && d2 >= 0.f && d6 <= 0.f) { const float w = d2 / (d2 - d6); for (int j = 0; j < 3; ++j) q[j] = a[j] + w * ac[j]; return dist(q); }
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.f && (d4 - d3) >= 0.f && (d5 - d6) >= 0.f) {
        const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        for (int j = 0; j < 3; ++j) q[j] = b[j] + w * (c[j] - b[j]);
        return dist(q);
    }
    const float den = 1.f / (va + vb + vc), v = vb * den, w = vc * den;
    for (int j = 0; j < 3; ++j) q[j] = a[j] + ab[j] * v + ac[j] * w;
    return dist(q);
}
static void CollectGlass(IDirect3DDevice7* d, const void* vertices, DWORD stride, DWORD count, const WORD* indices, DWORD indexCount) {
    const interior::Look& l = *interior::look;
    if (l.glassLights <= 0 || !vertices || !indices || !count || stride < sizeof(TLVertex)) return;
    const CpuCamera camera = CpuCamera::Read();
    if (!camera.valid) return;
    Pane q = {{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}, {0.f, 0.f, 0.f}, {1.f, 1.f, 1.f}, 0};
    for (DWORD k = 0; k < indexCount; ++k) {
        const WORD i = indices[k]; if (i >= count) continue;
        TLVertex v; if (!SafeCopy(&v, static_cast<const unsigned char*>(vertices) + size_t(i) * stride, sizeof(v))) return;
        float w[3];
        if (!(v.rhw > 0.f) || !camera.Unproject(v.x, v.y, v.rhw, 0.f, w)) continue;
        for (int j = 0; j < 3; ++j) { q.lo[j] = (std::min)(q.lo[j], w[j]); q.hi[j] = (std::max)(q.hi[j], w[j]); q.sum[j] += w[j]; }
        ++q.n;
    }
    if (q.n < 3) return;
    fire_lights::TextureColour(d, q.c);
    for (Pane& o : panesNow) {   // panes of one dome (drawn in pieces) merge when their boxes overlap
        bool overlap = true;
        for (int j = 0; j < 3; ++j) overlap = overlap && q.lo[j] <= o.hi[j] + 1.f && q.hi[j] >= o.lo[j] - 1.f;
        if (!overlap) continue;
        for (int j = 0; j < 3; ++j) {
            o.lo[j] = (std::min)(o.lo[j], q.lo[j]); o.hi[j] = (std::max)(o.hi[j], q.hi[j]); o.sum[j] += q.sum[j];
            o.c[j] = (o.c[j] * float(o.n) + q.c[j] * float(q.n)) / float(o.n + q.n);
        }
        o.n += q.n; return;
    }
    if (panesNow.size() < 32) panesNow.push_back(q);
}
struct Cluster { float u, v, c[3], weight; };
struct LightmapInfo { std::vector<Cluster> clusters; float mean = 0.f; int W = 0, H = 0; std::vector<float> lum, rgb; };
static double frameMeanSum = 0., frameMeanWeight = 0.; static float roomMean = -1.f;
static std::unordered_map<IDirectDrawSurface7*, LightmapInfo> lightmapCache;
static LightmapInfo Analyse(IDirectDrawSurface7* texture) {
    const interior::Look& l = *interior::look;
    LightmapInfo out;
    DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
    if (FAILED(texture->Lock(nullptr, &desc, DDLOCK_READONLY | DDLOCK_WAIT | DDLOCK_NOSYSLOCK, nullptr))) return out;
    const DDPIXELFORMAT& f = desc.ddpfPixelFormat;
    const DWORD bits = f.dwRGBBitCount, masks[3] = {f.dwRBitMask, f.dwGBitMask, f.dwBBitMask};
    auto channel = [](DWORD v, DWORD m) { if (!m) return 0.f; DWORD sh = 0; while (!((m >> sh) & 1)) ++sh; return float((v & m) >> sh) / float(m >> sh); };
    const int W = int((std::min)(DWORD(128), desc.dwWidth)), H = int((std::min)(DWORD(128), desc.dwHeight));
    std::vector<float> lum, rgb;
    if ((bits == 16 || bits == 32) && masks[0] && W > 0 && H > 0) {
        lum.resize(size_t(W) * H); rgb.resize(size_t(W) * H * 3);
        for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
            const size_t sy = (size_t(y) * desc.dwHeight + desc.dwHeight / (2 * DWORD(H))) / DWORD(H);
            const size_t sx = (size_t(x) * desc.dwWidth + desc.dwWidth / (2 * DWORD(W))) / DWORD(W);
            const unsigned char* row = static_cast<const unsigned char*>(desc.lpSurface) + sy * size_t(desc.lPitch);
            DWORD v = 0;
            if (bits == 32) memcpy(&v, row + sx * 4, 4); else memcpy(&v, row + sx * 2, 2);
            float c[3]; for (int k = 0; k < 3; ++k) c[k] = channel(v, masks[k]);
            const size_t i = size_t(y) * W + x;
            for (int k = 0; k < 3; ++k) rgb[i * 3 + k] = c[k];
            lum[i] = Luma(c);
        }
    }
    texture->Unlock(nullptr);
    if (lum.empty()) return out;
    double mean = 0; for (float x : lum) mean += x; mean /= double(lum.size());
    out.mean = float(mean);
    const float threshold = (std::max)(l.lightmapThreshold, float(mean) * l.lightmapRelative);
    std::vector<char> seen(lum.size(), 0);
    std::vector<int> stack;
    for (size_t start = 0; start < lum.size(); ++start) {
        if (seen[start] || lum[start] < threshold) continue;
        Cluster c = {0.f, 0.f, {0.f, 0.f, 0.f}, 0.f};
        float peak = -1.f;
        stack.assign(1, int(start)); seen[start] = 1;
        while (!stack.empty()) {
            const int i = stack.back(); stack.pop_back();
            const int x = i % W, y = i / W;
            c.weight += lum[size_t(i)];
            for (int k = 0; k < 3; ++k) c.c[k] += rgb[size_t(i) * 3 + k];
            if (lum[size_t(i)] > peak) { peak = lum[size_t(i)]; c.u = (float(x) + .5f) / float(W); c.v = (float(y) + .5f) / float(H); }
            const int nb[4] = {x > 0 ? i - 1 : -1, x + 1 < W ? i + 1 : -1, y > 0 ? i - W : -1, y + 1 < H ? i + W : -1};
            for (int j : nb) if (j >= 0 && !seen[size_t(j)] && lum[size_t(j)] >= threshold) { seen[size_t(j)] = 1; stack.push_back(j); }
        }
        const float m = (std::max)(c.c[0], (std::max)(c.c[1], c.c[2]));
        if (m > 0.f) for (int k = 0; k < 3; ++k) c.c[k] /= m;
        c.weight /= float(W * H) / 4096.f;   // per 64 x 64 texels
        out.clusters.push_back(c);
    }
    std::sort(out.clusters.begin(), out.clusters.end(), [](const Cluster& a, const Cluster& b) { return a.weight > b.weight; });
    if (out.clusters.size() > 4) out.clusters.resize(4);
    out.W = W; out.H = H; out.lum.swap(lum); out.rgb.swap(rgb);
    return out;
}
// ---- probes: what the lightmaps show round a flame (kind 0) or a figure (kind 1) -----------------------------
struct Probe { float p[3]; int kind; LONG born, seen; float hist[64], shell[64]; double lum, weight, rgb[3]; bool done; float reach, local, colour[3]; };
static std::vector<Probe> probes;
static volatile LONG probeSamples = 0;
static Probe* FindProbe(const float p[3], int kind, float match) {
    Probe* best = nullptr; float bestD = match * match;
    for (Probe& q : probes) {
        if (q.kind != kind) continue;
        const float dx = q.p[0] - p[0], dy = q.p[1] - p[1], dz = q.p[2] - p[2], d = dx * dx + dy * dy + dz * dz;
        if (d <= bestD) { bestD = d; best = &q; }
    }
    if (!best && probes.size() < 256) {
        Probe q = {}; for (int j = 0; j < 3; ++j) q.p[j] = p[j];
        q.kind = kind; q.born = Frames; q.local = -1.f;
        probes.push_back(q); best = &probes.back();
    }
    if (best) best->seen = Frames;
    return best;
}
// [interior] mirror_lights: rooms with a mirror floor (the main room's pool, the shiny floors) are drawn a second time
// mirrored below it; the flame sprites come twice, once below. The plane is where two or more flame pairs (same x, z;
// heights apart) meet halfway.
static bool mirrorValid = false; static float mirrorY = 0.f; static int lastMirrorRoom = -1;
static void FindMirror() {
    if (!interior::look->mirrorLights) { mirrorValid = false; return; }
    if (mirrorValid) return;   // sticky per temple room until leaving temple or room changes
    static std::vector<float> mids; mids.clear();
    for (size_t a = 0; a < probes.size(); ++a) for (size_t b = a + 1; b < probes.size(); ++b) {
        const Probe& p = probes[a]; const Probe& q = probes[b];
        if (p.kind || q.kind || std::fabs(p.p[0] - q.p[0]) > 1.5f || std::fabs(p.p[2] - q.p[2]) > 1.5f || std::fabs(p.p[1] - q.p[1]) < 2.f) continue;
        mids.push_back(.5f * (p.p[1] + q.p[1]));
    }
    const CpuCamera cam = CpuCamera::Read();
    auto inFrustum = [&](const float pt[3]) -> bool {
        if (!cam.valid) return false;
        float cv[3];
        for (int ck = 0; ck < 3; ++ck)
            cv[ck] = pt[0] * cam.r[ck] + pt[1] * cam.r[3 + ck] + pt[2] * cam.r[6 + ck] + cam.t[ck];
        if (cv[2] <= cam.nearPlane) return false;
        return std::fabs(cv[0]) * cam.cotX < cv[2] * 0.95f && std::fabs(cv[1]) * cam.cotY < cv[2] * 0.95f;
    };
    // The lowest height where two or more mirrored pairs meet: a mirror floor is below every real flame (rings of candles stacked
    // over each other also pair up, higher). Unpaired lower flames whose upper twin is outside the frustum do not fail latching.
    std::sort(mids.begin(), mids.end());
    for (size_t a = 0; a < mids.size(); ++a) {
        int agree = 0; float sum = 0.f;
        for (size_t b = a; b < mids.size() && mids[b] - mids[a] < 1.f; ++b) { ++agree; sum += mids[b]; }
        if (agree < 2) continue;
        const float m = sum / float(agree);
        int pairedBelow = 0;
        bool holds = true;
        for (size_t i = 0; i < probes.size() && holds; ++i) {
            const Probe& p = probes[i];
            if (p.kind || p.p[1] >= m - .5f) continue;
            bool imaged = false;
            for (size_t j = 0; j < probes.size() && !imaged; ++j) {
                const Probe& q = probes[j];
                imaged = !q.kind && std::fabs(q.p[0] - p.p[0]) <= 1.5f && std::fabs(q.p[2] - p.p[2]) <= 1.5f && std::fabs(q.p[1] + p.p[1] - 2.f * m) <= 1.5f;
            }
            if (imaged) {
                ++pairedBelow;
            } else {
                const float twin[3] = {p.p[0], 2.f * m - p.p[1], p.p[2]};
                if (inFrustum(twin)) holds = false;
            }
        }
        if (holds && pairedBelow >= 2) { mirrorValid = true; mirrorY = m; return; }
    }
}
static float FlameRange(const float p[3], float base) {
    const interior::Look& l = *interior::look;
    if (mirrorValid && p[1] < mirrorY - .5f) return -1.f;   // a reflection: no light
    const Probe* q = FindProbe(p, 0, 4.f);
    if (l.flamePool <= 0.f) return base;
    if (!q || !q->done || q->reach < 0.f) return base;
    return (std::min)(base, (std::max)((std::max)(l.flameMin * interior::rangeScale, l.flameMinFrac * base), l.flamePool * q->reach * interior::rangeScale));
}
static void FinishProbes() {
    for (size_t k = 0; k < probes.size();) {
        Probe& q = probes[k];
        if (Frames - q.seen > 300) { probes.erase(probes.begin() + std::ptrdiff_t(k)); continue; }
        if (!q.done && Frames - q.born >= interior::look->probeFrames) {
            q.done = true;
            // Shells of 2 units round the flame (its own surfaces: those nearer to it than to any other flame): the reach is
            // where the light the lightmap shows above flame_pool_base x the room mean stops adding up (shells beyond are dimmer).
            const float baseLum = (roomMean > 0.f ? roomMean : .1f) * interior::look->flamePoolBase;
            double excess = 0, best = 0; float total = 0.f;
            q.reach = 0.f;
            for (int b = 0; b < 64; ++b) {
                total += q.hist[b];
                excess += double(q.shell[b]) - double(q.hist[b]) * baseLum;
                if (excess > best) { best = excess; q.reach = 2.f * float(b + 1); }
            }
            if (total <= 0.f) q.reach = -1.f;   // no surfaces of its own seen: left at full range
            q.local = q.weight > 0 ? float(q.lum / q.weight) : -1.f;
            const double m = (std::max)(q.rgb[0], (std::max)(q.rgb[1], q.rgb[2]));
            for (int j = 0; j < 3; ++j) q.colour[j] = m > 0 ? float(q.rgb[j] / m) : 1.f;
        }
        ++k;
    }
}
struct RoomLight { IDirectDrawSurface7* texture; int index; bool placed; float p[3], c[3], weight; LONG seen;
    float s[3], n[3]; LONG checkFrom; float minT; bool rejected; };
// Segment a -> b against triangle (v0, v1, v2): the fraction along the segment of the hit, or 2 (no hit).
static float SegmentHit(const float a[3], const float b[3], const float v0[3], const float v1[3], const float v2[3]) {
    float d[3], e1[3], e2[3], s[3], h[3], q[3];
    for (int j = 0; j < 3; ++j) { d[j] = b[j] - a[j]; e1[j] = v1[j] - v0[j]; e2[j] = v2[j] - v0[j]; s[j] = a[j] - v0[j]; }
    h[0] = d[1] * e2[2] - d[2] * e2[1]; h[1] = d[2] * e2[0] - d[0] * e2[2]; h[2] = d[0] * e2[1] - d[1] * e2[0];
    const float det = e1[0] * h[0] + e1[1] * h[1] + e1[2] * h[2];
    if (std::fabs(det) < 1e-9f) return 2.f;
    const float inv = 1.f / det, u = (s[0] * h[0] + s[1] * h[1] + s[2] * h[2]) * inv;
    if (u < 0.f || u > 1.f) return 2.f;
    q[0] = s[1] * e1[2] - s[2] * e1[1]; q[1] = s[2] * e1[0] - s[0] * e1[2]; q[2] = s[0] * e1[1] - s[1] * e1[0];
    const float v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) * inv;
    if (v < 0.f || u + v > 1.f) return 2.f;
    const float t = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;
    return t > 0.f && t < 1.f ? t : 2.f;
}
static std::vector<RoomLight> roomLights;
static volatile LONG lightmapDraws = 0, lightmapPlaced = 0;
// [interior] backlit_lights: the room primitive being drawn ([0xF0517C], the room renderer 0x857B20 stores it for both passes) and
// whether its stored normals disagree with its winding (cached by address, checked against its vertex address and triangle count).
struct BackLight { DWORD prim; float p[3], n[3], c[3]; float lum, half, area; LONG seen; bool text; };
static std::vector<BackLight> backLights;
// [interior] backlit_text: where the game's shadowed titles (black_factor's coloured copy) were drawn last frame.
struct TextSpot { float c[3]; };
static std::vector<TextSpot> textNow, textLast;
static std::unordered_map<DWORD, LONG> textMiss;   // room primitives checked without a title on them (frame)
static void NoteText(DWORD fvf, const void* vertices, DWORD count, const WORD* indices, DWORD indexCount) {
    if (!interior::look->backlitText || textNow.size() >= 64 || !vertices || !count) return;
    const DWORD stride = TlStride(fvf); if (!stride) return;
    const CpuCamera cam = CpuCamera::Read(); if (!cam.valid) return;
    double s[3] = {}; int n = 0;
    const DWORD m = indices && indexCount ? indexCount : count;
    for (DWORD k = 0; k < m; ++k) {
        const DWORD i = indices && indexCount ? indices[k] : k; if (i >= count) continue;
        TLVertex v; if (!SafeCopy(&v, static_cast<const unsigned char*>(vertices) + size_t(i) * stride, sizeof(v))) return;
        float w[3]; if (!(v.rhw > 0.f) || !cam.Unproject(v.x, v.y, v.rhw, 0.f, w)) continue;
        for (int j = 0; j < 3; ++j) s[j] += w[j];
        ++n;
    }
    if (n) { TextSpot t; for (int j = 0; j < 3; ++j) t.c[j] = float(s[j] / n); textNow.push_back(t); }
}
struct BackBakedEntry { DWORD vertexAddress, triangleCount; bool back; };
static std::unordered_map<DWORD, BackBakedEntry> backBakedCache;
static volatile LONG backBakedSeen = 0;
static bool BackBaked(DWORD prim) {
    unsigned char h[0x20] = {};
    if (!prim || !SafeCopy(h, reinterpret_cast<const void*>(static_cast<uintptr_t>(prim)), sizeof(h))) return false;
    DWORD vc = 0, va = 0, tc = 0, ta = 0;
    memcpy(&vc, h + 0x10, 4); memcpy(&va, h + 0x14, 4); memcpy(&tc, h + 0x18, 4); memcpy(&ta, h + 0x1c, 4);
    vc &= 0xffffu;
    if (!vc || !va || !tc || tc > 21845 || !ta) return false;
    const auto it = backBakedCache.find(prim);
    if (it != backBakedCache.end() && it->second.vertexAddress == va && it->second.triangleCount == tc) return it->second.back;
    static thread_local std::vector<unsigned char> v; static thread_local std::vector<WORD> t;
    v.resize(size_t(vc) * 32); t.resize(size_t(tc) * 3);
    bool back = false;
    if (SafeCopy(v.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(va)), v.size()) &&
        SafeCopy(t.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(ta)), t.size() * 2)) {
        int agree = 0, disagree = 0;
        for (size_t k = 0; k + 2 < t.size(); k += 3) {
            if (t[k] >= vc || t[k + 1] >= vc || t[k + 2] >= vc) continue;
            const float* P[3]; const float* N[3];
            for (int j = 0; j < 3; ++j) { P[j] = reinterpret_cast<const float*>(v.data() + size_t(t[k + size_t(j)]) * 32); N[j] = P[j] + 5; }
            const float e1[3] = {P[1][0] - P[0][0], P[1][1] - P[0][1], P[1][2] - P[0][2]}, e2[3] = {P[2][0] - P[0][0], P[2][1] - P[0][1], P[2][2] - P[0][2]};
            const float fn[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
            float d = 0.f; for (int j = 0; j < 3; ++j) d += fn[j] * (N[0][j] + N[1][j] + N[2][j]);
            if (d > 0.f) ++agree; else if (d < 0.f) ++disagree;
        }
        back = disagree >= 2 && disagree > 2 * agree;
    }
    if (backBakedCache.size() < 8192) backBakedCache[prim] = {va, tc, back};
    if (back) InterlockedIncrement(&backBakedSeen);
    return back;
}
static void CollectLightmap(IDirect3DDevice7* d, DWORD fvf, const void* vertices, DWORD count, const WORD* indices, DWORD indexCount) {
    const interior::Look& l = *interior::look;
    if ((l.lightmapLights <= 0 && l.gainRef <= 0.f) || !vertices || !indices || indexCount < 3 || ((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT) < 2) return;
    const DWORD stride = TlStride(fvf); if (!stride) return;
    const DWORD uv1Offset = 16 + 4 + ((fvf & D3DFVF_SPECULAR) ? 4 : 0) + 8;
    if (uv1Offset + 8 > stride) return;
    DWORD index = 0;
    if (FAILED(d->GetTextureStageState(0, D3DTSS_TEXCOORDINDEX, &index)) || (index & 0xffff) != 1) return;
    IDirectDrawSurface7* texture = nullptr;
    if (FAILED(d->GetTexture(0, &texture)) || !texture) return;
    InterlockedIncrement(&lightmapDraws);
    auto it = lightmapCache.find(texture);
    if (it == lightmapCache.end() && lightmapCache.size() < 1024) it = lightmapCache.emplace(texture, Analyse(texture)).first;
    texture->Release();
    if (it == lightmapCache.end()) return;
    frameMeanSum += double(it->second.mean) * indexCount / 3.; frameMeanWeight += indexCount / 3.;
    const LightmapInfo& info = it->second;
    if (l.backlitLights > 0 && !info.lum.empty()) {   // [interior] backlit_lights: a back-baked primitive's visible part
        DWORD prim = 0;
        const bool readPrim = SafeCopy(&prim, reinterpret_cast<const void*>(0x00f0517c), 4) && prim;
        const bool back = readPrim && BackBaked(prim);
        // [interior] backlit_text: a primitive not checked in the last 60 frames, with titles drawn last frame.
        bool textCheck = false;
        if (readPrim && !back && l.backlitText && !textLast.empty()) {
            const auto miss = textMiss.find(prim);
            textCheck = miss == textMiss.end() || Frames - miss->second > 60;
        }
        BackLight* found = nullptr;
        if (back || readPrim) for (BackLight& b : backLights) if (b.prim == prim) { found = &b; break; }
        if (found) found->seen = Frames;
        else if ((back || textCheck) && backLights.size() < 64) {
            {
                const CpuCamera cam = CpuCamera::Read();
                float eye[3] = {};
                if (cam.valid) CameraPosition(cam, eye);
                double area = 0., cs[3] = {}, ns[3] = {}, lum = 0., rgb[3] = {};
                float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
                bool textOn = false;
                const unsigned char* vb = static_cast<const unsigned char*>(vertices);
                for (DWORD k = 0; cam.valid && k + 2 < indexCount; k += 3) {
                    float w[3][3], uv[3][2]; bool ok = true;
                    for (int j = 0; j < 3 && ok; ++j) {
                        const WORD i = indices[k + DWORD(j)]; if (i >= count) { ok = false; break; }
                        TLVertex tv; memcpy(&tv, vb + size_t(i) * stride, sizeof(tv));
                        memcpy(uv[j], vb + size_t(i) * stride + uv1Offset, 8);
                        ok = tv.rhw > 0.f && cam.Unproject(tv.x, tv.y, tv.rhw, 0.f, w[j]);
                    }
                    if (!ok) continue;
                    const float e1[3] = {w[1][0] - w[0][0], w[1][1] - w[0][1], w[1][2] - w[0][2]}, e2[3] = {w[2][0] - w[0][0], w[2][1] - w[0][1], w[2][2] - w[0][2]};
                    float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
                    const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                    if (!(len > 1e-6f)) continue;
                    float c[3]; for (int j = 0; j < 3; ++j) c[j] = (w[0][j] + w[1][j] + w[2][j]) / 3.f;
                    const float toEye = (eye[0] - c[0]) * n[0] + (eye[1] - c[1]) * n[1] + (eye[2] - c[2]) * n[2];
                    const float sign = toEye < 0.f ? -1.f : 1.f, a = .5f * len;
                    if (textCheck && !textOn) for (const TextSpot& ts : textLast) {   // a title within 1 unit of this triangle, over it
                        const float dv[3] = {ts.c[0] - w[0][0], ts.c[1] - w[0][1], ts.c[2] - w[0][2]};
                        const float h = (dv[0] * n[0] + dv[1] * n[1] + dv[2] * n[2]) / len;
                        if (std::fabs(h) > 1.f) continue;
                        const float q[3] = {dv[0] - h * n[0] / len, dv[1] - h * n[1] / len, dv[2] - h * n[2] / len};
                        const float d00 = e1[0] * e1[0] + e1[1] * e1[1] + e1[2] * e1[2], d01 = e1[0] * e2[0] + e1[1] * e2[1] + e1[2] * e2[2];
                        const float d11 = e2[0] * e2[0] + e2[1] * e2[1] + e2[2] * e2[2];
                        const float q0 = q[0] * e1[0] + q[1] * e1[1] + q[2] * e1[2], q1 = q[0] * e2[0] + q[1] * e2[1] + q[2] * e2[2];
                        const float den = d00 * d11 - d01 * d01; if (!(std::fabs(den) > 1e-12f)) continue;
                        const float bu = (d11 * q0 - d01 * q1) / den, bv = (d00 * q1 - d01 * q0) / den;
                        if (bu >= -.05f && bv >= -.05f && bu + bv <= 1.05f) { textOn = true; break; }
                    }
                    float u = (uv[0][0] + uv[1][0] + uv[2][0]) / 3.f, vv = (uv[0][1] + uv[1][1] + uv[2][1]) / 3.f;
                    u -= std::floor(u); vv -= std::floor(vv);
                    const int tx = (std::min)(info.W - 1, int(u * float(info.W))), ty = (std::min)(info.H - 1, int(vv * float(info.H)));
                    const size_t ti = size_t(ty) * size_t(info.W) + size_t(tx);
                    area += a; lum += a * info.lum[ti];
                    for (int j = 0; j < 3; ++j) {
                        cs[j] += a * c[j]; ns[j] += sign * n[j] * .5f; rgb[j] += a * info.rgb[ti * 3 + size_t(j)];
                        for (int q = 0; q < 3; ++q) { lo[j] = (std::min)(lo[j], w[q][j]); hi[j] = (std::max)(hi[j], w[q][j]); }
                    }
                }
                const double nl = std::sqrt(ns[0] * ns[0] + ns[1] * ns[1] + ns[2] * ns[2]);
                if (!back && !textOn && cam.valid) textMiss[prim] = Frames;
                if (area > 1e-3 && nl > 1e-9 && (back || textOn)) {
                    BackLight b = {};
                    b.prim = prim; b.seen = Frames; b.area = float(area); b.lum = float(lum / area); b.text = !back;
                    const double m = (std::max)(rgb[0], (std::max)(rgb[1], rgb[2]));
                    for (int j = 0; j < 3; ++j) { b.p[j] = float(cs[j] / area); b.n[j] = float(ns[j] / nl); b.c[j] = m > 0. ? float(rgb[j] / m) : 1.f; }
                    b.half = .5f * (std::max)(hi[0] - lo[0], (std::max)(hi[1] - lo[1], hi[2] - lo[2]));
                    backLights.push_back(b);
                }
            }
        }
    }
    bool learning = false, checking = false;
    for (const Probe& q : probes) learning = learning || !q.done;
    for (const RoomLight& r : roomLights) checking = checking || (r.checkFrom >= 0 && Frames >= r.checkFrom);
    if (l.lightmapLights <= 0 && !learning) return;
    const CpuCamera camera = CpuCamera::Read();
    if (!camera.valid) return;
    float eye[3]; CameraPosition(camera, eye);
    const unsigned char* base = static_cast<const unsigned char*>(vertices);
    // [interior] glw_near_k: the current room's list omnis, for their nearest drawn surface.
    static thread_local std::vector<GlwLight*> nearCheck; nearCheck.clear();
    // Gathered whenever any look uses it, so a same-run comparison (interior_alt) sees the same surfaces.
    const bool nearAny = interior::base.glwNearK > 0.f || interior::alt.glwNearK > 0.f || interior::alt2.glwNearK > 0.f || interior::alt3.glwNearK > 0.f;
    if (nearAny && l.glwLights > 0 && glwRoomNow >= 0)
        for (GlwLight& g : glwLights) if (g.room == glwRoomNow && g.type == 0 && g.attEnd >= l.glwMinReach) nearCheck.push_back(&g);
    if ((learning && !info.lum.empty()) || checking || !nearCheck.empty()) {
        // The draw's vertices in world space (once), then each triangle: probe samples and occlusion checks.
        static thread_local std::vector<float> world; static thread_local std::vector<char> ok;
        world.assign(size_t(count) * 3, 0.f); ok.assign(count, 0);
        for (DWORD i = 0; i < count; ++i) {
            TLVertex v; memcpy(&v, base + size_t(i) * stride, sizeof(TLVertex));
            ok[i] = v.rhw > 0.f && camera.Unproject(v.x, v.y, v.rhw, 0.f, &world[size_t(i) * 3]);
        }
        const float flameReach = l.flameRange > 0.f ? l.flameRange : 90.f;
        static thread_local std::vector<int> nearList; static thread_local std::vector<int> flames;
        flames.clear();
        for (int k = 0; k < int(probes.size()); ++k) if (probes[size_t(k)].kind == 0) flames.push_back(k);
        for (DWORD k = 0; k + 2 < indexCount; k += 3) {
            const WORD i0 = indices[k], i1 = indices[k + 1], i2 = indices[k + 2];
            if (i0 >= count || i1 >= count || i2 >= count || !ok[i0] || !ok[i1] || !ok[i2]) continue;
            const float* P[3] = {&world[size_t(i0) * 3], &world[size_t(i1) * 3], &world[size_t(i2) * 3]};
            if (checking) for (RoomLight& r : roomLights) {
                if (r.checkFrom < 0 || Frames < r.checkFrom) continue;
                float a[3]; for (int j = 0; j < 3; ++j) a[j] = r.s[j] + r.n[j] * .25f;
                const float t = SegmentHit(a, r.p, P[0], P[1], P[2]);
                if (t < r.minT) r.minT = t;
            }
            for (GlwLight* g : nearCheck) {
                float r2 = 0.f, cc[3];
                for (int j = 0; j < 3; ++j) cc[j] = (P[0][j] + P[1][j] + P[2][j]) / 3.f;
                for (int a = 0; a < 3; ++a) { const float dx = P[a][0] - cc[0], dy = P[a][1] - cc[1], dz = P[a][2] - cc[2]; r2 = (std::max)(r2, dx * dx + dy * dy + dz * dz); }
                const float dx = g->p[0] - cc[0], dy = g->p[1] - cc[1], dz = g->p[2] - cc[2];
                const float lim = (std::min)(g->nearDist, g->attStart) + std::sqrt(r2);
                if (dx * dx + dy * dy + dz * dz > lim * lim) continue;
                const float s = PointTriangleDistance(g->p, P[0], P[1], P[2]);
                if (s < g->nearDist) g->nearDist = s;
            }
            if (!learning || info.lum.empty()) continue;
            float c[3], rad = 0.f, edge = 0.f;
            for (int j = 0; j < 3; ++j) c[j] = (P[0][j] + P[1][j] + P[2][j]) / 3.f;
            for (int a = 0; a < 3; ++a) {
                const float* Q = P[a]; const float* R = P[(a + 1) % 3];
                rad = (std::max)(rad, std::sqrt((Q[0] - c[0]) * (Q[0] - c[0]) + (Q[1] - c[1]) * (Q[1] - c[1]) + (Q[2] - c[2]) * (Q[2] - c[2])));
                edge = (std::max)(edge, std::sqrt((Q[0] - R[0]) * (Q[0] - R[0]) + (Q[1] - R[1]) * (Q[1] - R[1]) + (Q[2] - R[2]) * (Q[2] - R[2])));
            }
            nearList.clear();
            for (int q = 0; q < int(probes.size()); ++q) {
                const Probe& pr = probes[size_t(q)];
                if (pr.done) continue;
                const float reach = (pr.kind == 0 ? flameReach : l.figureProbe) + rad;
                const float dx = pr.p[0] - c[0], dy = pr.p[1] - c[1], dz = pr.p[2] - c[2];
                if (dx * dx + dy * dy + dz * dz <= reach * reach) nearList.push_back(q);
            }
            if (nearList.empty()) continue;
            float uv[3][2];
            for (int j = 0; j < 3; ++j) memcpy(uv[j], base + size_t(indices[k + DWORD(j)]) * stride + uv1Offset, 8);
            const int n = (std::max)(1, (std::min)(8, int(std::ceil(edge / 6.f))));
            for (int a = 0; a <= n; ++a) for (int b = 0; a + b <= n; ++b) {
                const float b0 = float(a) / float(n), b1 = float(b) / float(n), b2 = 1.f - b0 - b1;
                float p[3]; for (int j = 0; j < 3; ++j) p[j] = b0 * P[0][j] + b1 * P[1][j] + b2 * P[2][j];
                float u = b0 * uv[0][0] + b1 * uv[1][0] + b2 * uv[2][0], v = b0 * uv[0][1] + b1 * uv[1][1] + b2 * uv[2][1];
                u -= std::floor(u); v -= std::floor(v);
                const int tx = (std::min)(info.W - 1, int(u * float(info.W))), ty = (std::min)(info.H - 1, int(v * float(info.H)));
                const size_t ti = size_t(ty) * size_t(info.W) + size_t(tx);
                const float lum = info.lum[ti];
                InterlockedIncrement(&probeSamples);
                for (int q : nearList) {
                    Probe& pr = probes[size_t(q)];
                    if (pr.kind != 1) continue;
                    const float dx = pr.p[0] - p[0], dy = pr.p[1] - p[1], dz = pr.p[2] - p[2];
                    if (dx * dx + dy * dy + dz * dz > l.figureProbe * l.figureProbe) continue;
                    pr.lum += lum; pr.weight += 1.;
                    for (int j = 0; j < 3; ++j) pr.rgb[j] += info.rgb[ti * 3 + size_t(j)];
                }
                if (flames.empty()) continue;
                // A bright texel belongs to its nearest flame.
                int best = -1; float bestD = 1e30f;
                for (int f : flames) {
                    const Probe& pr = probes[size_t(f)];
                    const float dx = pr.p[0] - p[0], dy = pr.p[1] - p[1], dz = pr.p[2] - p[2], dd = dx * dx + dy * dy + dz * dz;
                    if (dd < bestD) { bestD = dd; best = f; }
                }
                if (best < 0 || probes[size_t(best)].done) continue;
                const float dist = std::sqrt(bestD);
                if (dist <= flameReach) { const int bin = (std::min)(63, int(dist / 2.f)); probes[size_t(best)].hist[bin] += 1.f; probes[size_t(best)].shell[bin] += lum; }
            }
        }
    }
    if (l.lightmapLights <= 0) return;
    for (int ci = 0; ci < int(it->second.clusters.size()); ++ci) {
        const Cluster& c = it->second.clusters[size_t(ci)];
        RoomLight* r = nullptr;
        for (RoomLight& o : roomLights) if (o.texture == texture && o.index == ci) { r = &o; break; }
        if (r && r->placed) { r->seen = Frames; continue; }
        // The cluster's brightest texel on one of this draw's triangles (uv set 1).
        for (DWORD k = 0; k + 2 < indexCount; k += 3) {
            TLVertex v[3]; float uv[3][2]; bool ok = true;
            for (int j = 0; j < 3 && ok; ++j) {
                const WORD i = indices[k + DWORD(j)]; if (i >= count) { ok = false; break; }
                memcpy(&v[j], base + size_t(i) * stride, sizeof(TLVertex));
                memcpy(uv[j], base + size_t(i) * stride + uv1Offset, 8);
            }
            if (!ok) continue;
            const float fu = std::floor((std::min)(uv[0][0], (std::min)(uv[1][0], uv[2][0]))), fv = std::floor((std::min)(uv[0][1], (std::min)(uv[1][1], uv[2][1])));
            const float x0 = uv[0][0] - fu, y0 = uv[0][1] - fv, x1 = uv[1][0] - fu, y1 = uv[1][1] - fv, x2 = uv[2][0] - fu, y2 = uv[2][1] - fv;
            const float den = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2);
            if (std::fabs(den) < 1e-12f) continue;
            const float b0 = ((y1 - y2) * (c.u - x2) + (x2 - x1) * (c.v - y2)) / den;
            const float b1 = ((y2 - y0) * (c.u - x2) + (x0 - x2) * (c.v - y2)) / den;
            const float b2 = 1.f - b0 - b1;
            if (b0 < -1e-4f || b1 < -1e-4f || b2 < -1e-4f) continue;
            float w[3][3];
            for (int j = 0; j < 3 && ok; ++j) ok = v[j].rhw > 0.f && camera.Unproject(v[j].x, v[j].y, v[j].rhw, 0.f, w[j]);
            if (!ok) continue;
            float p[3], e1[3], e2[3];
            for (int j = 0; j < 3; ++j) { p[j] = b0 * w[0][j] + b1 * w[1][j] + b2 * w[2][j]; e1[j] = w[1][j] - w[0][j]; e2[j] = w[2][j] - w[0][j]; }
            const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
            const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (!(len > 1e-6f)) continue;
            const float toEye = (eye[0] - p[0]) * n[0] + (eye[1] - p[1]) * n[1] + (eye[2] - p[2]) * n[2];
            const float sign = toEye < 0.f ? -1.f : 1.f;
            RoomLight placed = {texture, ci, true, {}, {c.c[0], c.c[1], c.c[2]}, c.weight, Frames, {}, {}, -1, 1.f, false};
            for (int j = 0; j < 3; ++j) { placed.p[j] = p[j] + sign * n[j] / len * l.lightmapLift; placed.s[j] = p[j]; placed.n[j] = sign * n[j] / len; }
            // [interior] lightmap_floor: a bright floor is lit from above, not a source; lightmap_occlusion: checked next frame.
            if (l.lightmapFloor > 0.f && placed.n[1] > l.lightmapFloor) placed.rejected = true;
            else if (l.lightmapOcclusion) placed.checkFrom = Frames + 1;
            if (r) *r = placed; else if (roomLights.size() < 256) roomLights.push_back(placed);
            InterlockedIncrement(&lightmapPlaced);
            break;
        }
    }
}
static int glassActive = 0, lightmapActive = 0, figureActive = 0, glwActive = 0;
static const GlwLight* glassSunUsed = nullptr;
static volatile LONG occluded = 0, mirrored = 0;
// [interior] glass_disk: the largest pane's box gathered over the frames (the game clips it to the view).
static bool domeValid = false; static float domeLo[3], domeHi[3]; static LONG domeSeen = 0;
static void Lights(IDirect3DDevice7* device) {
    const interior::Look& l = *interior::look;
    const bool in = interior::Inside();
    panesLast.swap(panesNow); panesNow.clear();
    textLast.swap(textNow); textNow.clear();
    if (!in) textMiss.clear();
    if (!in) { roomLights.clear(); backLights.clear(); lightmapCache.clear(); roomMean = -1.f; probes.clear(); domeValid = false; mirrorValid = false; lastMirrorRoom = -1; glwRoomNow = -1;
        for (GlwLight& g : glwLights) g.nearDist = 1e30f; }
    const int curRoom = in ? GlwPickRoom(l.glwMinReach) : -1;
    if (in && curRoom >= 0) {
        if (lastMirrorRoom >= 0 && curRoom != lastMirrorRoom) mirrorValid = false;
        lastMirrorRoom = curRoom;
    }
    interior::figuresLast.swap(interior::figuresNow); interior::figuresNow.clear();
    FinishProbes();
    FindMirror();
    if (mirrorValid) for (RoomLight& r : roomLights) {   // [interior] mirror_lights: a light placed in the mirrored room goes to its real place
        if (!r.placed || r.p[1] >= mirrorY) continue;
        r.p[1] = 2.f * mirrorY - r.p[1]; r.s[1] = 2.f * mirrorY - r.s[1]; r.n[1] = -r.n[1];
        r.rejected = l.lightmapFloor > 0.f && r.n[1] > l.lightmapFloor;
        InterlockedIncrement(&mirrored);
    }
    for (RoomLight& r : roomLights) {   // [interior] lightmap_occlusion: a light whose way back to its surface is blocked
        if (r.checkFrom < 0 || Frames <= r.checkFrom + 1) continue;
        r.checkFrom = -1;
        if (r.minT < 1.f) {
            const float lift = l.lightmapLift * r.minT * .5f;
            if (lift < 2.f) r.rejected = true;
            else for (int j = 0; j < 3; ++j) r.p[j] = r.s[j] + r.n[j] * lift;
            InterlockedIncrement(&occluded);
        }
    }
    if (frameMeanWeight > 0.) { const float m = float(frameMeanSum / frameMeanWeight); roomMean = roomMean < 0.f ? m : roomMean + .05f * (m - roomMean); }
    frameMeanSum = frameMeanWeight = 0.;
    interior::rangeScale = in && l.gainRef > 0.f && roomMean > 0.f ? std::sqrt((std::min)(8.f, (std::max)(.25f, std::pow(roomMean / l.gainRef, l.gainPower)))) : 1.f;
    if (in && l.roomWholeGain != 1.f && objects_whole::RoomWholeNow() && objects_whole::roomWhole == 1)
        interior::rangeScale *= l.roomWholeGain;
    for (size_t k = 0; k < roomLights.size();) {   // a room's lights go when its lightmaps are no longer drawn
        if (Frames - roomLights[k].seen > 120) roomLights.erase(roomLights.begin() + std::ptrdiff_t(k)); else ++k;
    }
    auto set = [&](DWORD slot, D3DLIGHT7& light) {
        reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device, slot, &light);
        reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, slot, TRUE);
    };
    auto off = [&](DWORD slot) { reinterpret_cast<LightEnable7Fn>(OriginalTable[LightEnable7Slot])(device, slot, FALSE); };
    // Glass: the largest panes first.
    std::sort(panesLast.begin(), panesLast.end(), [](const Pane& a, const Pane& b) {
        return (a.hi[0] - a.lo[0]) * (a.hi[2] - a.lo[2]) > (b.hi[0] - b.lo[0]) * (b.hi[2] - b.lo[2]); });
    if (!panesLast.empty() && (std::max)(panesLast[0].hi[0] - panesLast[0].lo[0], panesLast[0].hi[2] - panesLast[0].lo[2]) >= l.glassMin) {
        const Pane& q = panesLast[0];
        bool overlap = domeValid && Frames - domeSeen < 120;
        for (int j = 0; j < 3 && overlap; ++j) overlap = q.lo[j] <= domeHi[j] + 1.f && q.hi[j] >= domeLo[j] - 1.f;
        for (int j = 0; j < 3; ++j) {
            domeLo[j] = overlap ? (std::min)(domeLo[j], q.lo[j]) : q.lo[j];
            domeHi[j] = overlap ? (std::max)(domeHi[j], q.hi[j]) : q.hi[j];
        }
        domeValid = true; domeSeen = Frames;
    }
    int used = 0;
    const int glassWanted = in ? l.glassLights : 0;
    for (int k = 0; k < (std::max)(glassWanted, glassActive); ++k) {
        const DWORD slot = DWORD(sky_time::fireSlot + 60 + k);
        const Pane* q = k < int(panesLast.size()) ? &panesLast[size_t(k)] : nullptr;
        if (k < glassWanted && q && (std::max)(q->hi[0] - q->lo[0], q->hi[2] - q->lo[2]) >= l.glassMin) {
            D3DLIGHT7 light = {};
            light.dltType = D3DLIGHT_SPOT;
            const float m = (std::max)(q->c[0], (std::max)(q->c[1], q->c[2]));
            float c[3]; for (int j = 0; j < 3; ++j) c[j] = 1.f - l.glassTint + l.glassTint * (m > 0.f ? q->c[j] / m : 1.f);
            light.dcvDiffuse = {c[0], c[1], c[2], 1.f};
            light.dcvSpecular = {l.glassRadius, 0.f, 0.f, .4375f};
            light.dvPosition = {std::round(q->sum[0] / float(q->n)), std::round(q->sum[1] / float(q->n)), std::round(q->sum[2] / float(q->n))};
            light.dvDirection = {0.f, -1.f, 0.f};
            light.dvRange = l.glassRange * interior::rangeScale;
            light.dvAttenuation0 = 1.f;
            light.dvFalloff = 1.f;
            light.dvPhi = l.glassCone * 3.14159265f / 180.f;
            light.dvTheta = light.dvPhi * .6f;
            if (k == 0 && l.glassDisk > 0.f && domeValid) {   // [interior] glass_disk: the whole dome as a disk facing down
                light.dcvSpecular.g = std::round(l.glassDisk * .5f * (std::max)(domeHi[0] - domeLo[0], domeHi[2] - domeLo[2]) * 2.f) / 2.f;
                light.dvPosition = {std::round(domeLo[0] + domeHi[0]), std::round((domeLo[1] + l.glassDiskLift) * 2.f) / 2.f, std::round(domeLo[2] + domeHi[2])};
                light.dvPosition.x *= .5f; light.dvPosition.z *= .5f;
            }
            const float paneCentre[3] = {q->sum[0] / float(q->n), q->sum[1] / float(q->n), q->sum[2] / float(q->n)};
            const GlwLight* sun = k == 0 && l.glassSun ? GlwSun(paneCentre) : nullptr;
            if (sun) {   // [interior] glass_sun: the room's own 2001 sun spot, where and as the artists placed it
                float d[3] = {sun->target[0] - sun->p[0], sun->target[1] - sun->p[1], sun->target[2] - sun->p[2]};
                const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                const float sm = (std::max)(sun->colour[0], (std::max)(sun->colour[1], sun->colour[2]));
                if (dl > 1e-3f && sm > 0.f) {
                    light.dcvDiffuse = {sun->colour[0] / sm, sun->colour[1] / sm, sun->colour[2] / sm, 1.f};
                    light.dcvSpecular.g = 0.f;   // a sphere (not the disk)
                    light.dvPosition = {sun->p[0], sun->p[1], sun->p[2]};
                    light.dvDirection = {d[0] / dl, d[1] / dl, d[2] / dl};
                    const float falloff = sun->falloff > 1.f && sun->falloff < 179.f ? sun->falloff : l.glassCone;
                    light.dvPhi = falloff * 3.14159265f / 180.f;
                    light.dvTheta = (std::min)(light.dvPhi * .95f, (std::max)(0.f, sun->hotspot) * 3.14159265f / 180.f);
                    if (l.glassSunRange > 0.f) light.dvRange = l.glassSunRange * interior::rangeScale;
                    glassSunUsed = sun;
                }
            }
            set(slot, light); used = k + 1;
        } else if (k < glassActive) off(slot);
    }
    glassActive = used;
    // [interior] glw_lights: the room's own 2001 light list, the most important first.
    static std::vector<GlwPlaced> glwOn; glwOn.clear();
    const int glwWanted = in ? l.glwLights : 0;
    if (glwWanted > 0) {
        const int room = curRoom;
        static int nearRoom = -1;   // [interior] glw_near_k: surfaces are gathered per room visit
        if (room != nearRoom) { for (GlwLight& g : glwLights) g.nearDist = 1e30f; nearRoom = room; }
        const float gain = l.glwGain * (l.glwRoomGain > 0.f ? std::pow(interior::rangeScale, l.glwRoomGain) : 1.f);
        for (const GlwLight& g : glwLights)
            if (g.room == room && g.attEnd >= l.glwMinReach) { const float r = GlwRange(g, gain, l.glwNearK); if (r > 0.f) glwOn.push_back({&g, r}); }
        std::sort(glwOn.begin(), glwOn.end(), [](const GlwPlaced& a, const GlwPlaced& b) { return a.range > b.range; });
        if (int(glwOn.size()) > glwWanted) glwOn.resize(size_t(glwWanted));
    }
    used = 0;
    for (int k = 0; k < (std::max)(int(glwOn.size()), glwActive); ++k) {
        const DWORD slot = DWORD(sky_time::fireSlot + 100 + k);
        if (k < int(glwOn.size())) {
            const GlwLight& g = *glwOn[size_t(k)].g;
            const float m = (std::max)(g.colour[0], (std::max)(g.colour[1], g.colour[2]));
            D3DLIGHT7 light = {};
            light.dltType = g.type == 1 ? D3DLIGHT_SPOT : D3DLIGHT_POINT;
            light.dcvDiffuse = {g.colour[0] / m, g.colour[1] / m, g.colour[2] / m, 1.f};
            light.dcvSpecular = {l.glwRadius, 0.f, 0.f, .4375f};
            light.dvPosition = {g.p[0], g.p[1], g.p[2]};
            light.dvRange = glwOn[size_t(k)].range;
            light.dvAttenuation0 = 1.f;
            if (g.type == 1) {
                const float d[3] = {g.target[0] - g.p[0], g.target[1] - g.p[1], g.target[2] - g.p[2]};
                const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                if (dl > 1e-3f) light.dvDirection = {d[0] / dl, d[1] / dl, d[2] / dl}; else light.dvDirection = {0.f, -1.f, 0.f};
                const float fall = (std::min)(179.f, (std::max)(2.f, g.falloff));
                light.dvPhi = fall * 3.14159265f / 180.f;
                light.dvTheta = (std::min)(light.dvPhi * .95f, (std::max)(0.f, g.hotspot) * 3.14159265f / 180.f);
                light.dvFalloff = 1.f;
            }
            set(slot, light); used = k + 1;
        } else if (k < glwActive) off(slot);
    }
    glwActive = used;
    InterlockedExchange(&glwLit, used);
    // [interior] glw_flame_reach: the flame lights set this frame (fire_lights::Light) that sit on a list flame marker get the
    // marker's reach.
    if (glwWanted > 0 && l.glwFlameReach > 0.f && glwRoomNow >= 0) {
        for (int k = 0; k < fire_lights::active; ++k) {
            const DWORD slot = DWORD(sky_time::fireSlot + k);
            BOOL on = FALSE;
            if (FAILED(device->GetLightEnable(slot, &on)) || !on) continue;
            D3DLIGHT7 light = {};
            if (FAILED(device->GetLight(slot, &light))) continue;
            const float fy = light.dvPosition.y - sky_time::fireLift;
            const GlwLight* best = nullptr; float bestD = 16.f;
            for (const GlwLight& g : glwLights) {
                if (g.room != glwRoomNow || g.attEnd >= l.glwMinReach) continue;
                const float dx = g.p[0] - light.dvPosition.x, dy = g.p[1] - fy, dz = g.p[2] - light.dvPosition.z;
                const float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 < bestD) { bestD = d2; best = &g; }
            }
            if (!best) continue;
            light.dvRange = (std::max)(2.f, l.glwFlameReach * best->attEnd) * interior::rangeScale;
            reinterpret_cast<SetLight7Fn>(OriginalTable[SetLight7Slot])(device, slot, &light);
        }
    }
    // Lightmap clusters: the strongest placed ones.
    static std::vector<const RoomLight*> order; order.clear();
    for (const RoomLight& r : roomLights) if (r.placed && !r.rejected && r.checkFrom < 0) order.push_back(&r);
    std::sort(order.begin(), order.end(), [](const RoomLight* a, const RoomLight* b) { return a->weight > b->weight; });
    if (l.lightmapMergeDist > 0.f) {   // [interior] lightmap_merge_dist: one light per spot, the strongest
        const float m2 = l.lightmapMergeDist * l.lightmapMergeDist;
        size_t kept = 0;
        for (size_t k = 0; k < order.size(); ++k) {
            bool close = false;
            for (size_t j = 0; j < kept && !close; ++j) {
                const float dx = order[j]->p[0] - order[k]->p[0], dy = order[j]->p[1] - order[k]->p[1], dz = order[j]->p[2] - order[k]->p[2];
                close = dx * dx + dy * dy + dz * dz < m2;
            }
            if (!close) order[kept++] = order[k];
        }
        order.resize(kept);
    }
    if (l.glwCover > 0.f && !glwOn.empty()) {   // [interior] glw_cover: only where the room's list does not reach
        const float c2 = l.glwCover * l.glwCover;
        size_t kept = 0;
        for (size_t k = 0; k < order.size(); ++k) {
            bool covered = false;
            for (const GlwPlaced& q : glwOn) {
                for (int t = 0; t < (q.g->type == 1 ? 2 : 1) && !covered; ++t) {
                    const float* at = t ? q.g->target : q.g->p;
                    const float dx = at[0] - order[k]->p[0], dy = at[1] - order[k]->p[1], dz = at[2] - order[k]->p[2];
                    covered = dx * dx + dy * dy + dz * dz < c2;
                }
                if (covered) break;
            }
            if (!covered) order[kept++] = order[k];
        }
        order.resize(kept);
    }
    // [interior] light_budget: the lightmap lights get what the advisors, glass, flames and shafts leave.
    const int lmWanted = in ? (l.lightBudget > 0 ? (std::max)(0, (std::min)(l.lightmapLights, interior::budgetLeft)) : l.lightmapLights) : 0;
    const float strongest = order.empty() ? 1.f : (std::max)(1e-6f, order[0]->weight);
    used = 0;
    for (int k = 0; k < (std::max)(lmWanted, lightmapActive); ++k) {
        const DWORD slot = DWORD(sky_time::fireSlot + 64 + k);
        if (k < lmWanted && k < int(order.size())) {
            const RoomLight& r = *order[size_t(k)];
            D3DLIGHT7 light = {};
            light.dltType = D3DLIGHT_POINT;
            light.dcvDiffuse = {r.c[0], r.c[1], r.c[2], 1.f};
            light.dcvSpecular = {l.lightmapRadius, 0.f, 0.f, .4375f};
            light.dvPosition = {std::round(r.p[0] * 2.f) / 2.f, std::round(r.p[1] * 2.f) / 2.f, std::round(r.p[2] * 2.f) / 2.f};
            light.dvRange = l.lightmapRange * std::pow(r.weight / strongest, l.lightmapSpread) * interior::rangeScale;
            light.dvAttenuation0 = 1.f;
            set(slot, light); used = k + 1;
        } else if (k < lightmapActive) off(slot);
    }
    lightmapActive = used;
    // [interior] backlit_lights: a light on the visible side of each back-baked primitive the 2001 lightmap shows lit.
    static int backActive = 0;
    static float backLog[8][7] = {};
    for (size_t k = 0; k < backLights.size();) {
        if (Frames - backLights[k].seen > 30) backLights.erase(backLights.begin() + std::ptrdiff_t(k)); else ++k;
    }
    static std::vector<const BackLight*> backOrder; backOrder.clear();
    if (in && l.backlitLights > 0) {
        for (const BackLight& b : backLights) if (roomMean > 0.f && b.lum >= (b.text ? l.backlitTextMin : l.backlitMin) * roomMean && (!b.text || l.backlitText)) backOrder.push_back(&b);
        std::sort(backOrder.begin(), backOrder.end(), [](const BackLight* a, const BackLight* b) { return a->area > b->area; });
        const float m2 = l.backlitMerge * l.backlitMerge;
        size_t kept = 0;
        for (size_t k = 0; k < backOrder.size(); ++k) {
            bool close = false;
            for (size_t j = 0; j < kept && !close; ++j) {
                const float dx = backOrder[j]->p[0] - backOrder[k]->p[0], dy = backOrder[j]->p[1] - backOrder[k]->p[1], dz = backOrder[j]->p[2] - backOrder[k]->p[2];
                close = dx * dx + dy * dy + dz * dz < m2;
            }
            if (!close) backOrder[kept++] = backOrder[k];
        }
        backOrder.resize((std::min)(kept, size_t(l.backlitLights)));
    }
    // [interior] backlit_deficit: what the bridge's other lights (flames, lightmap lights, the room's list) already give each
    // surface, as Remix sizes a light by its range (irradiance ~ (range / distance)^2 x cos), unoccluded; only the rest is added.
    static float backRecv[8] = {};
    auto received = [&](const BackLight& b) {
        double e = 0.;
        auto add = [&](DWORD slot) {
            BOOL on = FALSE; D3DLIGHT7 L = {};
            if (FAILED(device->GetLightEnable(slot, &on)) || !on || FAILED(device->GetLight(slot, &L))) return;
            const float d[3] = {L.dvPosition.x - b.p[0], L.dvPosition.y - b.p[1], L.dvPosition.z - b.p[2]};
            const float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (!(dist > 1e-3f)) return;
            const float cosn = (d[0] * b.n[0] + d[1] * b.n[1] + d[2] * b.n[2]) / dist;
            if (cosn <= 0.f) return;
            if (L.dltType == D3DLIGHT_SPOT) {
                const float dl = std::sqrt(L.dvDirection.x * L.dvDirection.x + L.dvDirection.y * L.dvDirection.y + L.dvDirection.z * L.dvDirection.z);
                if (!(dl > 1e-6f)) return;
                const float cs = -(d[0] * L.dvDirection.x + d[1] * L.dvDirection.y + d[2] * L.dvDirection.z) / (dist * dl);
                if (cs < std::cos(.5f * L.dvPhi)) return;
            }
            e += double(L.dvRange / dist) * double(L.dvRange / dist) * cosn;
        };
        for (int k = 0; k < fire_lights::active; ++k) add(DWORD(sky_time::fireSlot + k));
        for (int k = 0; k < lightmapActive; ++k) add(DWORD(sky_time::fireSlot + 64 + k));
        for (int k = 0; k < glwActive; ++k) add(DWORD(sky_time::fireSlot + 100 + k));
        return e;
    };
    struct BackPlaced { const BackLight* b; float lift, range, recv; };
    static std::vector<BackPlaced> backPlaced; backPlaced.clear();
    for (const BackLight* bp : backOrder) {
        const BackLight& b = *bp;
        const float lift = (std::max)(1.f, l.backlitLift * b.half);
        float range = l.backlitRange * std::sqrt(2.f * b.lum) * interior::rangeScale, recv = 0.f;
        if (l.backlitDeficit) {
            const double target = double(range / lift) * double(range / lift);
            recv = float(received(b));
            const double fill = target - double(recv);
            if (fill <= .1 * target) continue;
            range = lift * float(std::sqrt(fill));
        }
        backPlaced.push_back({bp, lift, range, recv});
    }
    used = 0;
    for (int k = 0; k < (std::max)(int(backPlaced.size()), backActive); ++k) {
        const DWORD slot = DWORD(sky_time::fireSlot + 320 + k);
        if (k < int(backPlaced.size())) {
            const BackLight& b = *backPlaced[size_t(k)].b;
            const float lift = backPlaced[size_t(k)].lift;
            if (k < 8) backRecv[k] = backPlaced[size_t(k)].recv;
            D3DLIGHT7 light = {};
            light.dltType = D3DLIGHT_POINT;
            light.dcvDiffuse = {b.c[0], b.c[1], b.c[2], 1.f};
            light.dcvSpecular = {l.backlitRadius, 0.f, 0.f, .4375f};
            light.dvPosition = {std::round((b.p[0] + b.n[0] * lift) * 2.f) / 2.f, std::round((b.p[1] + b.n[1] * lift) * 2.f) / 2.f, std::round((b.p[2] + b.n[2] * lift) * 2.f) / 2.f};
            light.dvRange = backPlaced[size_t(k)].range;
            light.dvAttenuation0 = 1.f;
            if (l.backlitCover > 0.f) {   // [interior] backlit_cover: a spot aimed back at the surface, cone just over it
                light.dltType = D3DLIGHT_SPOT;
                light.dvDirection = {-b.n[0], -b.n[1], -b.n[2]};
                light.dvPhi = (std::min)(3.f, 2.f * std::atan(l.backlitCover * b.half / lift));
                light.dvTheta = light.dvPhi * l.backlitSoft;
                light.dvFalloff = 1.f;
            }
            set(slot, light); used = k + 1;
            if (k < 8) { float* g = backLog[k]; g[0] = light.dvPosition.x; g[1] = light.dvPosition.y; g[2] = light.dvPosition.z; g[3] = b.lum; g[4] = b.half; g[5] = light.dvRange; g[6] = b.text ? 1.f : 0.f; }
        } else if (k < backActive) off(slot);
    }
    backActive = used;
    // [interior] table_light: a warm-white spot straight down over the map table's island (placed before figure_lights so figure_adapt sees it).
    static bool tableActive = false;
    static float tableLog[6] = {};
    {
        const DWORD slot = DWORD(sky_time::fireSlot + 266);
        if (in && l.tableLight && Frames - interior::tableSeen < 60) {
            const float* lo = interior::tableLo; const float* hi = interior::tableHi;
            const float r = .5f * (std::max)(hi[0] - lo[0], hi[2] - lo[2]);
            const float h = l.tableLightHeight * r;
            const float reach = h + .5f * (hi[1] - lo[1]);   // to the island's middle height
            D3DLIGHT7 light = {};
            light.dltType = D3DLIGHT_SPOT;
            light.dcvDiffuse = {l.tableLightColour[0], l.tableLightColour[1], l.tableLightColour[2], 1.f};
            light.dcvSpecular = {l.tableLightRadius, 0.f, 0.f, .4375f};
            light.dvPosition = {.5f * (lo[0] + hi[0]), hi[1] + h, .5f * (lo[2] + hi[2])};
            light.dvDirection = {0.f, -1.f, 0.f};
            light.dvPhi = 2.f * std::atan(l.tableLightCover * r / (std::max)(reach, 1e-3f));
            light.dvTheta = light.dvPhi * .7f;
            light.dvFalloff = 1.f;
            light.dvRange = l.tableLightRange * reach;
            light.dvAttenuation0 = 1.f;
            set(slot, light); tableActive = true;
            tableLog[0] = light.dvPosition.x; tableLog[1] = light.dvPosition.y; tableLog[2] = light.dvPosition.z; tableLog[3] = r; tableLog[4] = light.dvPhi * 57.29578f; tableLog[5] = light.dvRange;
        } else if (tableActive) { off(slot); tableActive = false; }
    }
    // [interior] figure_lights: the advisors' boxes (one model drawn in several pieces merges), the largest first.
    static std::vector<interior::Figure> figs; figs.clear();
    for (const interior::Figure& f : interior::figuresLast) {
        bool merged = false;
        for (interior::Figure& g : figs) {
            bool overlap = true;
            for (int j = 0; j < 3; ++j) overlap = overlap && f.lo[j] <= g.hi[j] + 2.f && f.hi[j] >= g.lo[j] - 2.f;
            if (overlap) {
                for (int j = 0; j < 3; ++j) { g.lo[j] = (std::min)(g.lo[j], f.lo[j]); g.hi[j] = (std::max)(g.hi[j], f.hi[j]); }
                const float w = g.w + f.w;
                if (w > 0.f) {
                    for (int j = 0; j < 3; ++j) g.game[j] = (g.game[j] * g.w + f.game[j] * f.w) / w;
                    for (int j = 0; j < 4; ++j) g.tex[j] = (g.tex[j] * g.w + f.tex[j] * f.w) / w;
                }
                g.w = w; merged = true; break;
            }
        }
        if (!merged) figs.push_back(f);
    }
    // [interior] figure_tex_power: the brightest figure texture seen since entering the room (held while inside, so a
    // figure alone in view keeps the light it had beside the other).
    static float texMost = 0.f;
    if (!in) texMost = 0.f;
    for (const interior::Figure& g : figs) texMost = (std::max)(texMost, Luma(g.tex));
    auto volume = [](const interior::Figure& f) { return (f.hi[0] - f.lo[0]) * (f.hi[1] - f.lo[1]) * (f.hi[2] - f.lo[2]); };
    std::sort(figs.begin(), figs.end(), [&](const interior::Figure& a, const interior::Figure& b) { return volume(a) > volume(b); });
    const int figWanted = in ? l.figureLights : 0;
    const CpuCamera camera = CpuCamera::Read();
    float eye[3] = {}; if (camera.valid) CameraPosition(camera, eye);
    static float figLog[4][8] = {};
    used = 0;
    for (int k = 0; k < (std::max)(figWanted, figureActive); ++k) {
        const DWORD slot = DWORD(sky_time::fireSlot + 80 + k);
        if (k < figWanted && k < int(figs.size()) && camera.valid) {
            const interior::Figure& f = figs[size_t(k)];
            float c[3], r = 0.f;
            for (int j = 0; j < 3; ++j) { c[j] = .5f * (f.lo[j] + f.hi[j]); r = (std::max)(r, .5f * (f.hi[j] - f.lo[j])); }
            float d[3] = {eye[0] - c[0], eye[1] - c[1], eye[2] - c[2]};
            const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (!(dl > 1e-3f) || !(r > 0.f) || r > 200.f) { if (k < figureActive) off(slot); continue; }
            const Probe* q = FindProbe(c, 1, (std::max)(r, 8.f));
            const float local = q && q->done && q->local > 0.f && roomMean > 0.f ? (std::min)(2.f, (std::max)(.5f, std::sqrt(q->local / roomMean))) : 1.f;
            const float off_ = (std::min)(l.figureOffset * r, .8f * dl);
            D3DLIGHT7 light = {};
            light.dltType = D3DLIGHT_POINT;
            float col[3] = {1.f, .9f, .8f};
            if (q && q->done && q->local > 0.f) for (int j = 0; j < 3; ++j) col[j] = .5f + .5f * q->colour[j];
            light.dcvDiffuse = {col[0], col[1], col[2], 1.f};
            light.dcvSpecular = {(std::max)(.25f, l.figureRadius * r), 0.f, 0.f, .4375f};
            light.dvPosition = {std::round((c[0] + d[0] / dl * off_) * 2.f) / 2.f, std::round((c[1] + d[1] / dl * off_ + l.figureUp * r) * 2.f) / 2.f, std::round((c[2] + d[2] / dl * off_) * 2.f) / 2.f};
            light.dvRange = l.figureRange * (l.figureRoomGain ? interior::rangeScale : 1.f) * local * (l.figureSizeRef > 0.f ? off_ / l.figureSizeRef : 1.f);
            if (l.figureTexPower > 0.f && texMost > 1e-3f && Luma(f.tex) > 1e-3f) light.dvRange *= std::pow((std::min)(1.f, Luma(f.tex) / texMost), l.figureTexPower);
            if (l.figureAdapt > 0.f && light.dvRange > 0.f) {
                // [interior] figure_adapt (9 Dec 2026): scale advisor light inversely by existing local room/table/shaft irradiance
                // at the advisor's position so advisors over the bright map table or inside alcove shafts don't burn white.
                double existing = 0.;
                auto addIrr = [&](DWORD s) {
                    BOOL en = FALSE; D3DLIGHT7 L = {};
                    if (FAILED(device->GetLightEnable(s, &en)) || !en || FAILED(device->GetLight(s, &L))) return;
                    const float vx = c[0] - L.dvPosition.x, vy = c[1] - L.dvPosition.y, vz = c[2] - L.dvPosition.z;
                    const float dist = (std::max)(2.f, std::sqrt(vx * vx + vy * vy + vz * vz));
                    float w = 1.f;
                    if (L.dltType == D3DLIGHT_SPOT) {
                        const float ldl = std::sqrt(L.dvDirection.x * L.dvDirection.x + L.dvDirection.y * L.dvDirection.y + L.dvDirection.z * L.dvDirection.z);
                        if (!(ldl > 1e-6f)) return;
                        const float cs = (vx * L.dvDirection.x + vy * L.dvDirection.y + vz * L.dvDirection.z) / (dist * ldl);
                        const float cPhi = std::cos(.5f * L.dvPhi), cTheta = std::cos(.5f * L.dvTheta);
                        if (cs < cPhi) return;
                        w = cTheta > cPhi + 1e-4f ? (std::min)(1.f, (cs - cPhi) / (cTheta - cPhi)) : 1.f;
                    }
                    const float rOverD = L.dvRange / dist;
                    existing += double(rOverD) * double(rOverD) * double(w);
                };
                for (int j = 0; j < fire_lights::active; ++j) addIrr(DWORD(sky_time::fireSlot + j));
                for (int j = 0; j < fire_lights::glowActive; ++j) addIrr(DWORD(sky_time::fireSlot + 40 + j));
                for (int j = 0; j < glassActive; ++j) addIrr(DWORD(sky_time::fireSlot + 60 + j));
                for (int j = 0; j < lightmapActive; ++j) addIrr(DWORD(sky_time::fireSlot + 64 + j));
                for (int j = 0; j < glwActive; ++j) addIrr(DWORD(sky_time::fireSlot + 100 + j));
                if (tableActive) addIrr(DWORD(sky_time::fireSlot + 266));
                const float refDist = (std::max)(.5f, off_);
                const double target = double(light.dvRange / refDist) * double(light.dvRange / refDist);
                const float adaptScale = (std::max)(.25f, 1.f / std::sqrt(1.f + l.figureAdapt * float(existing / (std::max)(target, 1e-3))));
                light.dvRange *= adaptScale;
            }
            light.dvAttenuation0 = 1.f;
            set(slot, light); used = k + 1;
            if (k < 4) { figLog[k][0] = c[0]; figLog[k][1] = c[1]; figLog[k][2] = c[2]; figLog[k][3] = r; figLog[k][4] = dl; figLog[k][5] = local; figLog[k][6] = light.dvRange; figLog[k][7] = q ? q->local : -2.f; }
        } else if (k < figureActive) off(slot);
    }
    figureActive = used;
    // [interior] metal_lights: the chrome props' boxes (pieces seen in the last 120 frames, merged within metal_merge), the largest
    // metal_props of at least metal_min half size, each ringed by metal_lights small lights.
    struct MetalProp { float lo[3], hi[3]; float fill; };   // fill: [interior] metal_fill gain of its pieces (largest)
    static std::vector<MetalProp> props; props.clear();
    if (!in) interior::metalBoxes.clear();
    else {
        for (size_t k = 0; k < interior::metalBoxes.size();) {
            if (Frames - interior::metalBoxes[k].seen > 120) interior::metalBoxes.erase(interior::metalBoxes.begin() + std::ptrdiff_t(k)); else ++k;
        }
        for (const interior::MetalBox& b : interior::metalBoxes) {
            MetalProp p; memcpy(p.lo, b.lo, sizeof(p.lo)); memcpy(p.hi, b.hi, sizeof(p.hi)); p.fill = 0.f;
            for (int q = 0; q < l.metalFillCount; ++q) if (l.metalFillTex[q] == b.texKey) p.fill = l.metalFillGain[q];
            props.push_back(p);
        }
        for (bool merged = true; merged;) {
            merged = false;
            for (size_t a = 0; a < props.size() && !merged; ++a) for (size_t b = a + 1; b < props.size() && !merged; ++b) {
                bool touch = true;
                for (int j = 0; j < 3; ++j) touch = touch && props[a].lo[j] <= props[b].hi[j] + l.metalMerge && props[b].lo[j] <= props[a].hi[j] + l.metalMerge;
                if (!touch) continue;
                for (int j = 0; j < 3; ++j) { props[a].lo[j] = (std::min)(props[a].lo[j], props[b].lo[j]); props[a].hi[j] = (std::max)(props[a].hi[j], props[b].hi[j]); }
                props[a].fill = (std::max)(props[a].fill, props[b].fill);
                props.erase(props.begin() + std::ptrdiff_t(b)); merged = true;
            }
        }
        auto half = [](const MetalProp& p) { return .5f * (std::max)(p.hi[0] - p.lo[0], (std::max)(p.hi[1] - p.lo[1], p.hi[2] - p.lo[2])); };
        props.erase(std::remove_if(props.begin(), props.end(), [&](const MetalProp& p) { return half(p) < l.metalMin; }), props.end());
        std::sort(props.begin(), props.end(), [&](const MetalProp& a, const MetalProp& b) { return half(a) > half(b); });
        if (int(props.size()) > l.metalProps) props.resize(size_t(l.metalProps));
    }
    static int metalActive = 0;
    static float metalLog[4][7] = {};
    const int metalWanted = in && l.metalLights > 0 ? int(props.size()) * l.metalLights : 0;
    used = 0;
    for (int k = 0; k < (std::max)(metalWanted, metalActive); ++k) {
        const DWORD slot = DWORD(sky_time::fireSlot + 240 + k);
        if (k < metalWanted) {
            const MetalProp& p = props[size_t(k / l.metalLights)];
            const int i = k % l.metalLights;
            float c[3]; for (int j = 0; j < 3; ++j) c[j] = .5f * (p.lo[j] + p.hi[j]);
            const float r = .5f * (std::max)(p.hi[0] - p.lo[0], p.hi[2] - p.lo[2]), h = p.hi[1] - p.lo[1];
            const float d = r * (1.f + l.metalGap);
            const float az = 6.2831853f * (float(i) + .25f) / float(l.metalLights);
            const float y = p.lo[1] + h * l.metalHeight * ((i & 1) ? 1.f - l.metalSpread : 1.f);
            D3DLIGHT7 light = {};
            light.dltType = D3DLIGHT_POINT;
            light.dcvDiffuse = {l.metalColour[0], l.metalColour[1], l.metalColour[2], 1.f};
            light.dcvSpecular = {l.metalRadius, 0.f, 0.f, .4375f};
            light.dvPosition = {c[0] + d * std::cos(az), y, c[2] + d * std::sin(az)};
            const float dist = std::sqrt(d * d + (y - c[1]) * (y - c[1]));
            light.dvRange = l.metalRange * dist;
            if (l.metalCover > 0.f && dist > 1e-3f) {   // [interior] metal_cover: a spot aimed at the prop's centre, cone just over it
                light.dltType = D3DLIGHT_SPOT;
                light.dvDirection = {(c[0] - light.dvPosition.x) / dist, (c[1] - y) / dist, (c[2] - light.dvPosition.z) / dist};
                light.dvPhi = 2.f * std::atan(l.metalCover * (std::max)(r, .5f * h) / dist);
                light.dvTheta = light.dvPhi * .75f;
                light.dvFalloff = 1.f;
            }
            light.dvAttenuation0 = 1.f;
            set(slot, light); used = k + 1;
            if (i == 0 && k / l.metalLights < 4) { float* g = metalLog[k / l.metalLights]; g[0] = c[0]; g[1] = c[1]; g[2] = c[2]; g[3] = r; g[4] = h; g[5] = dist; g[6] = light.dvRange; }
        } else if (k < metalActive) off(slot);
    }
    metalActive = used;
    // [interior] metal_fill: broad soft point lights round the props the metal_fill table names (by a piece's own L3D texture id),
    // metal_fill_out x the prop's horizontal radius from its axis at metal_fill_height of its height, range metal_fill_range x gain x
    // that radius: light for a prop whose metal spans its room (the orrery's bands), where the tight spots light only its core.
    static int fillActive = 0;
    const int fillPer = in ? l.metalFillLights : 0;
    used = 0;
    for (int k = 0; k < (std::max)(fillPer * int(props.size()), fillActive); ++k) {
        const DWORD slot = DWORD(sky_time::fireSlot + 280 + k);
        const MetalProp* p = fillPer > 0 && k < fillPer * int(props.size()) ? &props[size_t(k / fillPer)] : nullptr;
        if (p && p->fill > 0.f) {
            const int i = k % fillPer;
            const float r = .5f * (std::max)(p->hi[0] - p->lo[0], p->hi[2] - p->lo[2]), h = p->hi[1] - p->lo[1];
            const float az = 6.2831853f * (float(i) + .75f) / float(fillPer), d = r * l.metalFillOut;
            D3DLIGHT7 light = {};
            light.dltType = D3DLIGHT_POINT;
            light.dcvDiffuse = {l.metalColour[0], l.metalColour[1], l.metalColour[2], 1.f};
            light.dcvSpecular = {l.metalFillRadius, 0.f, 0.f, .4375f};
            const float fh = (i & 1) && l.metalFillLow >= 0.f ? l.metalFillLow : l.metalFillHeight;   // [interior] metal_fill_low: every second one low (undersides)
            light.dvPosition = {.5f * (p->lo[0] + p->hi[0]) + d * std::cos(az), p->lo[1] + h * fh, .5f * (p->lo[2] + p->hi[2]) + d * std::sin(az)};
            light.dvRange = l.metalFillRange * p->fill * r;
            light.dvAttenuation0 = 1.f;
            set(slot, light); used = k + 1;
        } else if (k < fillActive) off(slot);
    }
    fillActive = used;
    // [interior] light_budget: next frame's reservation for the advisors' and the glass lights.
    interior::budgetFigures = in ? (std::min)(figWanted, int(figs.size())) : 0;
    interior::budgetGlass = in ? glassActive : 0;
    static LONG frames = 0;
    if (in && (l.glassLights > 0 || l.lightmapLights > 0 || l.gainRef > 0.f || l.figureLights > 0 || l.glwLights > 0 || l.metalLights > 0 || l.tableLight) && ++frames % 200 == 0 && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"interior-real-light\",\"frame\":%ld,\"panes\":%zu,\"glass_lit\":%d,\"lightmaps\":%zu,\"lightmap_draws\":%ld,\"placed\":%ld,\"room_lights\":%zu,\"lit\":%d,\"room_mean\":%.4f,\"range_scale\":%.3f",
            Frames, panesLast.size(), glassActive, lightmapCache.size(), lightmapDraws, lightmapPlaced, roomLights.size(), lightmapActive, roomMean, interior::rangeScale);
        for (size_t k = 0; k < panesLast.size() && k < 4; ++k)
            fprintf(LogFile, ",\"pane%zu\":[%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.2f,%.2f,%.2f]", k, panesLast[k].lo[0], panesLast[k].lo[1], panesLast[k].lo[2],
                panesLast[k].hi[0], panesLast[k].hi[1], panesLast[k].hi[2], panesLast[k].c[0], panesLast[k].c[1], panesLast[k].c[2]);
        for (size_t k = 0; k < order.size() && k < 12; ++k)
            fprintf(LogFile, ",\"lm%zu\":[%.0f,%.0f,%.0f,%.2f,%.2f,%.2f,%.2f]", k, order[k]->p[0], order[k]->p[1], order[k]->p[2], order[k]->c[0], order[k]->c[1], order[k]->c[2], order[k]->weight);
        int rejected = 0; for (const RoomLight& r : roomLights) rejected += r.rejected ? 1 : 0;
        fprintf(LogFile, ",\"rejected\":%d,\"occluded\":%ld,\"mirror\":%.2f,\"mirrored\":%ld,\"fg_draws\":%ld,\"fg_skinned\":%ld,\"probe_samples\":%ld,\"figures\":%zu,\"figure_lit\":%d,\"dome\":[%.0f,%.0f,%.0f,%.0f,%.0f,%.0f]",
            rejected, occluded, mirrorValid ? mirrorY : -999.f, mirrored, interior::fgDraws, interior::fgSkinned, probeSamples, figs.size(), figureActive, domeLo[0], domeLo[1], domeLo[2], domeHi[0], domeHi[1], domeHi[2]);
        for (int k = 0; k < figureActive && k < 4; ++k)
            fprintf(LogFile, ",\"fig%d\":[%.0f,%.0f,%.0f,%.1f,%.0f,%.2f,%.0f,%.3f]", k, figLog[k][0], figLog[k][1], figLog[k][2], figLog[k][3], figLog[k][4], figLog[k][5], figLog[k][6], figLog[k][7]);
        // Light slots (3 Dec 2026): the device's limit on lights enabled at once (D3D9 MaxActiveLights through the
        // wrapper; Remix takes only the enabled ones at each draw, and an enable past the limit is dropped without an
        // error), the lights the bridge wants enabled indoors, and what the device says about some of its slots.
        {
            D3DDEVICEDESC7 caps = {}; const HRESULT capsHr = device->GetCaps(&caps);
            const int wanted = (sky_time::ownLight > 0 ? 1 : 0) + int(fire_lights::lit) + int(fire_lights::glowsLit) + glassActive + lightmapActive + figureActive + glwActive;
            auto enabled = [&](int slot) { BOOL b = FALSE; return SUCCEEDED(device->GetLightEnable(DWORD(slot), &b)) ? (b ? 1 : 0) : -1; };
            fprintf(LogFile, ",\"glw\":{\"room\":%d,\"matched\":%ld,\"lit\":%d}", glwRoomNow, long(glwMatched), glwActive);
            // [interior] glw_near_k: the room's list omnis: position, attenuation start, nearest surface seen, range sent
            fprintf(LogFile, ",\"glw_omni\":[");
            int no = 0;
            for (const GlwPlaced& q : glwOn) if (q.g->type == 0 && no < 24)
                fprintf(LogFile, "%s[%.1f,%.1f,%.1f,%.0f,%.1f,%.0f]", no++ ? "," : "", q.g->p[0], q.g->p[1], q.g->p[2], q.g->attStart, q.g->nearDist < 1e29f ? q.g->nearDist : -1.f, q.range);
            fprintf(LogFile, "]");
            fprintf(LogFile, ",\"light_slots\":{\"max_active\":%ld,\"wanted\":%d,\"flames\":%ld,\"glows\":%ld,\"flame0\":%d,\"glass0\":%d,\"lm0\":%d,\"fig0\":%d,\"fig1\":%d}",
                SUCCEEDED(capsHr) ? long(caps.dwMaxActiveLights) : -1L, wanted, long(fire_lights::lit), long(fire_lights::glowsLit),
                enabled(sky_time::fireSlot), enabled(sky_time::fireSlot + 60), enabled(sky_time::fireSlot + 64), enabled(sky_time::fireSlot + 80), enabled(sky_time::fireSlot + 81));
            if (glassSunUsed) fprintf(LogFile, ",\"glass_sun\":[%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f]", glassSunUsed->p[0], glassSunUsed->p[1], glassSunUsed->p[2],
                glassSunUsed->target[0], glassSunUsed->target[1], glassSunUsed->target[2], glassSunUsed->falloff);
        }
        // [interior] metal_lights / table_light: per prop centre, horizontal radius, height, light distance, range; the table spot
        fprintf(LogFile, ",\"metal_boxes\":%zu,\"metal_props\":%zu,\"metal_lit\":%d,\"metal_fill_lit\":%d", interior::metalBoxes.size(), props.size(), metalActive, fillActive);
        for (size_t k = 0; k < props.size() && k < 4; ++k)
            fprintf(LogFile, ",\"metal%zu\":[%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f]", k, metalLog[k][0], metalLog[k][1], metalLog[k][2], metalLog[k][3], metalLog[k][4], metalLog[k][5], metalLog[k][6]);
        if (tableActive) fprintf(LogFile, ",\"table_light\":[%.1f,%.1f,%.1f,%.1f,%.1f,%.1f]", tableLog[0], tableLog[1], tableLog[2], tableLog[3], tableLog[4], tableLog[5]);
        // [interior] backlit_lights: back-baked primitives seen, candidates, lights (position, lightmap mean, half size, range)
        fprintf(LogFile, ",\"backlit\":{\"baked_seen\":%ld,\"prims\":%zu,\"lit\":%d,\"titles\":%zu,\"lights\":[", long(backBakedSeen), backLights.size(), backActive, textLast.size());
        for (int k = 0; k < backActive && k < 8; ++k) fprintf(LogFile, "%s[%.1f,%.1f,%.1f,%.3f,%.1f,%.1f,%.0f,%.1f]", k ? "," : "", backLog[k][0], backLog[k][1], backLog[k][2], backLog[k][3], backLog[k][4], backLog[k][5], backLog[k][6], backRecv[k]);
        fprintf(LogFile, "],\"cand\":[");
        for (size_t k = 0; k < backLights.size() && k < 12; ++k) fprintf(LogFile, "%s[%.0f,%.0f,%.0f,%.3f,%.1f]", k ? "," : "", backLights[k].p[0], backLights[k].p[1], backLights[k].p[2], backLights[k].lum, backLights[k].area);
        fprintf(LogFile, "]}");
        fprintf(LogFile, ",\"eye\":[%.0f,%.0f,%.0f],\"flames\":[", eye[0], eye[1], eye[2]);
        int nf = 0;
        for (const Probe& q : probes) if (q.kind == 0 && nf < 40) fprintf(LogFile, "%s[%.0f,%.0f,%.0f,%.0f,%d]", nf++ ? "," : "", q.p[0], q.p[1], q.p[2], q.reach, q.done ? 1 : 0);
        fprintf(LogFile, "]");
        fprintf(LogFile, "}\n"); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
static void BeginFrame() {
    if (pending.active) {   // never carried into the next frame
        pending.active = false;
        if (pending.tex0) pending.tex0->Release();
        pending.tex0 = nullptr;
    }
    static LONG frames = 0;
    if (interior::Inside() && interior::look->lightmapMerge && ++frames % 600 == 0 && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"interior-lightmap\",\"frame\":%ld,\"merged_draws\":%ld,\"unmatched\":%ld,\"uv_out_of_range\":%ld}\n", Frames, mergedDraws, unmatched, outOfRange);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
} // namespace interior_look
