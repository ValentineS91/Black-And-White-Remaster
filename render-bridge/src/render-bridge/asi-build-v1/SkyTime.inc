// Sky, sun and time of day (render-bridge.ini [sky]; every option defaults to
// the old behaviour). Game facts from static analysis of runblack.exe 1.42
// (docs/GAME_TERRAIN_CULLING_SEA_SKY_20261116.md, section 3 and "Sky and time
// of day"):
//  - the clock is [0xBF3380], game hours 0..24 (default 12), eased toward the
//    target [0xBF3384]; a scripted fade sets the speed with [0xD1A268];
//  - [0xFA26BC] is the sky's day/dusk/night blend (0 day, 1 dusk, 2 night),
//    [0xFA2758] the good/neutral/evil sky cross-fade (alignment);
//  - the sky draws all go through the object dispatcher 0x82F810 (DIP return
//    0x82F919) from SkyRender 0x86B010: the dome (0x86B6B0, returns 0x86B5CB /
//    0x86B5EA in SkyRender, 0x86B77A / 0x86B7C1 in the dome function), the sun
//    object (0x86B61D, 0x86C20D), the moon mesh and halo (0x86AC1F, 0x86AC4C,
//    0x86AB97, 0x86B662, 0x86B6A1), and after the scene the sun glare (the sun
//    redrawn at 1.8x with Z always, 0x86BCC9 from EndFrame 0x82F4CE);
//  - EndFrame also draws a black full-screen quad at z = 1, rhw = 0 (DIP return
//    0x82F617), a depth reset;
//  - the game has no directional light: light 0 is a far point light at
//    (-500000, 500000, -500000) that the bridge turns into the sun
//    (SelectiveSunlight.inc); the game's own sun sprite sits at bearing (-x, -z).
#include <algorithm>
namespace sky_time {
static float forceHour = -1.f;     // [sky] hour=H: hold the game clock at H (0..24); < 0 off
static bool driveSun = false;      // [sky] sun=1: the converted sun follows the game clock
static bool markSky = false;       // [sky] mark=1: dome, sun and moon draws are sky (at infinity, viewport pinned)
static bool dropGlare = false;     // [sky] glare=0: leave out the game's sun glare (Remix draws its own sun)
static bool dropDepthQuad = false; // [sky] depth_quad=0: leave out the end-of-frame black depth-reset quad
static bool domeOpaque = false;    // [sky] dome_opaque=1: dome alpha from the vertex colour (not the sky texture)
static int cloudBlend = 0;        // [sky] cloud_blend=1: mist/cloud draws additive (SRCALPHA, ONE), which Remix shades as emissive translucency, not lit
static float duskSky = 1.f;       // [sky] dusk_sky: dome colour factor at dusk (1 = as the game); night uses night_sky
static float nightSky = 1.f;      // [sky] night_sky: dome colour factor at night
static thread_local float domeScale = 1.f;   // set by TraceIndexed for a dome draw, applied to its vertex colours
// [sky] dusk_fill=R,G,B (18 Nov 2026): further per-channel factor on the dome's
// vertex colours, full at dusk and night (blend >= 1), none by day. The dome is
// the sky light in Remix, so a cooler factor gives bluish shadow fill under the
// warm low sun. 1,1,1 = as before.
static float duskFill[3] = {1.f, 1.f, 1.f};
static thread_local float domeFill[3] = {1.f, 1.f, 1.f};   // set with domeScale: R,G,B factors for this draw
static bool cloudMark = false;     // [sky] cloud_mark=1: mark mist/cloud draws (texture factor 0xFFFEFDF7) for rtx.bwCloudEmissive
static float sunPeak = 55.f;       // [sky] sun_peak: sun elevation at noon, degrees
static float dayColour[3] = {1.f, .96f, .9f};
static float duskColour[3] = {1.f, .62f, .36f};
static float nightColour[3] = {.32f, .42f, .7f};
static float dayLevel = 1.f, duskLevel = .55f, nightLevel = .05f;   // [sky] day/dusk/night_level: sun brightness factor
// [sky] min_elevation=D (18 Nov 2026): the converted sun never goes lower
// than D degrees (default 3, as before). At 3 degrees the dusk sun grazed the
// land: flat ground got almost no diffuse light while its rough specular
// lobe (forward scattering toward a camera looking into the sun) stayed
// strong, so from high up the land read pale grey-white and every valley and
// lagoon lay in the shadow of the ridges.
static float minElevation = 3.f;
// [sky] game_light=1 (19 Dec 2026): by day and at dusk/dawn the sun's colour and brightness follow the
// game's own time-of-day light: day colour x day level x (the game's sky colour now / its sky colour at
// noon), per channel. The sky colour [0xFA26A4] is what the game lights its world with (the light
// table that colours terrain and objects runs from a fixed shade colour up through it, the fog is
// it / 3); its noon value is read from the land's palette (rows 0..2, step 30, cross-faded by the
// alignment as the game does), so noon is unchanged on every land and the dusk/dawn hue and dimming
// are the game's. game_light_strength=K raises the ratio to K (1 = the game's ratio). Beyond dusk the
// light still turns into the moon (night_colour, night_level) as before. 0 = the fixed day/dusk
// colours (old).
static bool gameLight = false;
static float gameLightStrength = 1.f;
static float gameRatio[3] = {1.f, 1.f, 1.f};   // last ratio used (logged)
static float nightColourPower = 1.f;            // [sky] night_colour_power (see Sun())
// [sky] game_light_sky=1 (with game_light): the dome (Remix's sky light) takes the hue of the same
// ratio (divided by its luminance, so dusk_sky / night_sky still set its brightness) in place of
// dusk_fill: warm fill at dusk and dawn as the game's light, cool at night. 0 = dusk_fill (old).
static bool gameLightSky = false;
// [sky] align_atmosphere=1: Evil/Good alignment ([0xFA2758], 0=Good, 1=Neutral, 2=Evil) modulates
// daytime sunlight (engaging bwExposureSunDarken + bwExposurePostDarken + bwSeaDeepLight), sky dome
// ambient, cloud darkness/tint, and cloud shadows. Neutral (1.0) is strictly unchanged.
static bool alignAtmosphere = false;
static float evilSun = .45f;        // [sky] evil_sun: daytime direct sun factor at Full Evil (align=2)
static float evilSky = .72f;        // [sky] evil_sky: daytime sky dome scale factor at Full Evil
static float evilCloud = .38f;      // [sky] evil_cloud: daytime cloud brightness factor at Full Evil
static float evilCloudHue = .65f;   // [sky] evil_cloud_hue: share of evil sky colour tinting daytime clouds
static float goodSun = 1.06f;       // [sky] good_sun: gentle daytime sun warmth/lift at Full Good (align=0)
static float evilDuskSun = .62f;    // [sky] evil_dusk_sun: dusk direct sun factor at Full Evil
static float evilDuskSky = .76f;    // [sky] evil_dusk_sky: dusk sky dome factor at Full Evil
static float evilNightSky = .80f;   // [sky] evil_night_sky: night sky dome factor at Full Evil
static float goodNightAurora = 1.28f; // [sky] good_night_aurora: Good night sky dome lift so green/cyan aurora shines
static float forceAlign = -1.f;     // [sky] force_align=A (diagnostic): hold [0xFA2758] at A (0..2); < 0 off
static float holdAligns[16] = {};
static int holdAlignCount = 0;
static LONG holdAlignFrom = 0, holdAlignFrames = 0;
static float SkyAlign();
static float EvilFactor();
static float GoodFactor();
// The dome's colour factors for this frame: dusk_fill, or the game light's hue ([sky] game_light_sky).
static float Blend();
static void DomeFill(float out[3]) {
    const float w = (std::min)(1.f, Blend());
    if (gameLight && gameLightSky) {
        const float l = .2126f * gameRatio[0] + .7152f * gameRatio[1] + .0722f * gameRatio[2];
        for (int k = 0; k < 3; ++k) out[k] = l > 1.e-3f ? gameRatio[k] / l : 1.f;
    } else {
        for (int k = 0; k < 3; ++k) out[k] = 1.f + (duskFill[k] - 1.f) * w;
    }
    const float ev = EvilFactor();
    if (ev > 0.f) {
        const float tint[3] = {.92f, .90f, .97f};
        for (int k = 0; k < 3; ++k) out[k] *= 1.f + (tint[k] - 1.f) * ev;
    }
}
// [sky] own_light=N (1..7; 18 Nov 2026): the sun and moon are the bridge's own
// directional light in D3D light slot N, set and enabled at every BeginScene
// from Sun(), and the game's light-0 sun is sent with a tiny negative colour
// (Remix drops it). The game sets its light-0 sun from the sun object, which it
// does not draw at night: at 0 h the sun set came once per frame and was
// overwritten by the camera/Hand copies before any draw, so no moon ever
// reached Remix and the island was black from high up. 0 = off (old).
static int ownLight = 0;
static volatile LONG ownLightSets = 0;
// [sky] state_light=1 (21 Nov 2026, with own_light): the own sun/moon light also carries the sky's
// state to the renderer: specular alpha 0.3125 marks it, ambient = the game's sky colour
// [0xFA26A4] (0..1 per channel) and, in alpha, the day/dusk/night blend / 2. The renderer
// (rtx.bwSeaSkyLight) lights the sea's body with it. Remix ignores ambient and specular of a
// directional light otherwise. 0 = off (old).
static bool stateLight = false;
// [sky] object_lights=0: the game's light 0 is also moved to the camera and
// to the Hand (white point lights, no falloff) to light objects; Remix turned
// each into a real light, a bright patch round the camera at dusk and night.
// Such a set goes to Remix with no colour (the game still reads its own back).
static bool dropObjectLights = false;
static bool objectLightsNegative = false;   // [sky] object_lights_negative=1: such lights sent with a tiny negative colour (Remix drops them)
// [sky] cloud_tint=1 (with cloud_blend=1): additive clouds modulated by a
// texture factor from the game's sky colour [0xFA26A4]: white by day, the
// sky's hue at dusk (cloud_dusk brightness), dim and cool at night (cloud_night).
static bool cloudTint = false;
static float cloudDusk = .85f, cloudNight = .25f;
// [sky] cloud_day=F (18 Nov 2026): brightness of the tinted clouds by day (1 = as before).
// The additive clouds went flat white at noon and painted white over the land behind them.
static float cloudDay = 1.f;
// [sky] cloud_sky=1 (18 Nov 2026): the mist class drawn as sky (at infinity, viewport
// pinned), so Remix puts it in the sky behind everything: it can no longer brighten the
// land behind it. 0 = as before (world-space billboards).
static bool cloudSky = false;
// [sky] cloud_vb_sky=M (10 Dec 2026; 0 = off, old): the mist class's cloud strips that the game draws through the
// vertex-buffer path (0x8847D3, returning to 0x7FA57C) - the low sunset clouds of the cutscene's end shot and the cloud
// layer seen from the beach - which cloud_sky (the 0x82F919 path only) never reached. They stayed world billboards far
// away, lit by the volumetric radiance cache, which left grey dot pairs in them (froxel reach and visibility are not
// the cause: 400 m gave more spots, visibility off left them). 1 = sky: viewport depth pinned to 1 (rtx.skyMinZThreshold),
// rasterised into the sky with the game's blend (no spots, but much fainter than today); 2 = marked with texture factor
// 0xFFFEFDF7 so rtx.bwCloudEmissive shades them unlit as world surfaces (10 Dec: the spots stayed, as pale blots);
// 3 = sky as 1, coloured texture x the clouds'
// sky tint as cloud_tint does for the 0x82F919 clouds; 4 = sky, colour = the texture only (white clouds, no darkening
// by the game's vertex colour); 5 = 4 with alpha = the texture's only; 6 = sky, colour = texture x vertex colour x 2;
// 7 = sky, colour = texture x CloudVbTint (white by day, warmed by cloud_vb_hue of the sky's hue at dusk, dimmed to
// cloud_vb_dusk at dusk, cloud_night at night), the game's alpha. [sky] cloud_vb_hue=H (default 0.3), cloud_vb_day=D
// (default 1), cloud_vb_dusk=K (default 0.9): own levels, as the 0x82F919 clouds' cloud_day / cloud_dusk are set for
// additive clouds (0.7 / 0.3) and left these strips faint. 7 is the one in use (10 Dec 2026: no spots in the end
// shot or the beach view, today's brightness at dusk; on the main menu by day the dark smeared cloud is soft white). cloud_vb_sky_at=F-T:M,... (diagnostic): camera frames F..T use M.
static int cloudVbSky = 0;
static volatile LONG cloudVbDraws = 0;   // draws changed by cloud_vb_sky (sky-state log)
static DWORD cloudVbStates[8] = {};      // the game's states for the last one: blend, src, dst, colour op/arg1/arg2, alpha op/arg1
static LONG cloudVbFrom[16] = {}, cloudVbTo[16] = {}; static int cloudVbValue[16] = {}; static int cloudVbCount = 0;
static float cloudVbHue = .3f, cloudVbDay = 1.f, cloudVbDusk = .9f;
static int CloudVbSkyNow() {
    if (cloudVbCount) {
        const LONG camera = ::bw_capture::CameraFrameNow();
        for (int k = 0; k < cloudVbCount; ++k) if (camera >= cloudVbFrom[k] && camera <= cloudVbTo[k]) return cloudVbValue[k];
    }
    return cloudVbSky;
}
// [sky] cloud_sky_blend=1 (22 Nov 2026, with cloud_sky=1 and cloud_blend=1): the clouds drawn as sky keep the game's
// own blend (SRCALPHA, INVSRCALPHA: a cloud covers the sky by its alpha) instead of the additive blend. Additive was
// chosen for clouds lit in the world; as sky they are rasterised into Remix's sky, where overlapping additive clouds
// (or one large cloud near the camera, which as sky spans much of the view: Land 5, launch l5sky-d1, one cloud over
// 58 % of the frame at alpha 0.77) push the sky past white: each channel clips at its own point, giving a flat grey
// wash with cyan/magenta steps at the clip edges. Over-blending can never exceed the cloud's own colour, as in 2001.
// 0 = additive (old). cloud_sky_blend_alt=N[:L]@A-B,... (diagnostic): mode N (and day level L for cloud_tint, in place
// of cloud_day) in these camera frames.
static int cloudSkyBlend = 0;
// [sky] cloud_sky_day=L (with cloud_sky_blend=1 and cloud_tint=1): the over-blended clouds' brightness by day in place
// of cloud_day (which was set for the additive blend); < 0 = cloud_day.
static float cloudSkyDay = -1.f;
static long cloudSkyAltFrom[16] = {}, cloudSkyAltTo[16] = {}; static int cloudSkyAltMode[16] = {}; static float cloudSkyAltDay[16] = {}; static int cloudSkyAltCount = 0;
static int CloudSkyBlendNow(float* day = nullptr) {
    if (cloudSkyAltCount) {
        const LONG camera = ::bw_capture::CameraFrameNow();
        for (int k = 0; k < cloudSkyAltCount; ++k) if (camera >= cloudSkyAltFrom[k] && camera <= cloudSkyAltTo[k]) {
            if (day && cloudSkyAltDay[k] >= 0.f) *day = cloudSkyAltDay[k];
            return cloudSkyAltMode[k];
        }
    }
    return cloudSkyBlend;
}
// [sky] mist_drop=A-B,C-D (diagnostic, 25 Nov 2026): the mist class left out in these camera frames.
static long mistDropFrom[4] = {}, mistDropTo[4] = {}; static int mistDropCount = 0;
// [sky] ground_mist=N (5 Dec 2026): the game's low mist over inland water (the Land 1 lake at dusk
// and night): a few alpha-blended billboards of the mist texture with the game's dark vertex colour
// (alpha 0.5), drawn by the mist routine's second call (return 0x7FA769 at +0x94 from the DIP return
// slot; not the [0xC39264] = 0xD2 weather clouds). Remix took them as objects drawn whole, lit
// translucent sheets: a purple-grey blob over the lake. 0 = as before; 1 = left out; 2 = drawn as the
// mist class is (additive, sky-tinted by [sky] cloud_blend/cloud_tint, in the world, not as sky).
// 3 (7 Dec 2026) = soft mist: every scripted mist object left undrawn and sent to the renderer as a fog volume
// (RenderBridge.cpp soft_mist; rtx.bwSoftMist), with soft_mist_slot / _max / _seen / _size / _height.
// ground_mist_alt=N@A-B,... (diagnostic): mode N in these camera frames.
static int groundMist = 0;
static long groundAltFrom[32] = {}, groundAltTo[32] = {}; static int groundAltMode[32] = {}, groundAltCount = 0;
// [sky] ground_mist_vb=1 (12 Dec 2026): the low mist's draws that go through the vertex buffer (the same hemisphere of
// mist.l3d, return 0x7FA769 at +0xA0 from the DrawIndexedPrimitiveVB return slot) take ground_mist as the transformed ones
// do: 1 left out, 3 marked seen for the soft mist and left out. They reached Remix as lit translucent meshes whose
// colour and opacity live in the D3D material (alpha 0.13-0.56), which Remix does not take: an opaque glowing white
// ball or a white sheet over a hill (Land 3), where 2001 shows a faint haze or a thin grey wisp. 0 = as before (they
// are drawn). 2 = left out whatever ground_mist is (no soft mist from them either): on Land 3 the soft mist they gave
// was a bright veil over a whole hill and bay (four volumes of radius 42 at sea level) where 2001 shows nothing.
// 3 = suppress the mesh, reconstruct a low-density wisp from the actual vertex buffer for soft mist.
// ground_mist_vb_alt=N@A-B,... (diagnostic): this value in these camera frames.
static int groundMistVb = 0;
static long groundVbAltFrom[16] = {}, groundVbAltTo[16] = {}; static int groundVbAltMode[16] = {}, groundVbAltCount = 0;
// [weather] page_snow=N (22 Nov 2026): the weather's snow on the land's colour pages. The game keeps a
// snow depth per 4 x 4 cells in its weather object ([0xFA2918]: 128 x 128 floats, row = z / 40, column
// = x / 40), saved with the game and changed by the weather; empty in the Land 1 test save). When a
// block's page is built, 0x8721A0 calls 0x86CBA0 (from 0x87253E), which per page texel takes the depth
// (bilinear, x 65536) less the noise map data\WeatherSystem\snowmap.raw, / 8 = k: 0 < k < 16 blends the
// page colour toward near-white grey by k/16 (frost), k >= 16 replaces it with white. Forced snow (launches
// cloud-c2/c3) paints soft pale-grey/white patches with brown holes; it is NOT the dark village blotches
// of rock-d1/d4 (those darken the page). The game's snow on trees and roofs is separate and stays.
// 1 = as the game (default); 0 = no snow in the pages (the call skipped; the snow itself is kept).
// page_snow_alt=N@A-B,... (diagnostic): N in these camera frames; every block's page is rebuilt
// (0x872050, the pages' restore callback) when the value changes, so both show in one run.
// snow_over=X,Z,R,D (diagnostic): snow depth D held within R world units of X,Z every frame.
static int pageSnow = 1;
static bool fieldOwner = false;             // [weather] surface_field with snow configured (set by Weather.inc)
static volatile bool fieldOwnsSnow = false; // this frame the renderer draws the settled snow (set by Weather.inc)
static long snowAltFrom[16] = {}, snowAltTo[16] = {}; static int snowAltValue[16] = {}, snowAltCount = 0;
static float snowOver[4] = {}; static bool snowOverOn = false;
static void RebuildPages() {
    typedef int(__stdcall * RequestPage)(int);
    const RequestPage request = reinterpret_cast<RequestPage>(uintptr_t(0x00872050));
    LONG count = 0;
    SIZE_T done = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00e9cd70)), &count, 4, &done) || count <= 1 || count > 1024) return;
    int queued = 0;
    for (LONG i = 1; i < count; ++i) {
        DWORD block = 0, texture = 0;
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00e9c564 + 4 * i)), &block, 4, &done);
        if (!block) continue;
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(block + 0x944)), &texture, 4, &done);
        if (!texture) continue;   // no page yet: the game builds it when the block is first drawn
        request(int(i));
        ++queued;
    }
    if (LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"page-snow\",\"camera_frame\":%ld,\"pages_queued\":%d}\n", ::bw_capture::CameraFrameNow(), queued); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock); }
}
static void SetPageSnow(int on) {
    // CALL 0x86CBA0 (thiscall, 4 stack arguments, callee pops) <-> ADD ESP,0x10 + 2 NOPs.
    unsigned char call[5] = {0xE8};
    const LONG displacement = 0x86CBA0 - (0x87253E + 5);
    memcpy(call + 1, &displacement, sizeof(displacement));
    static const unsigned char skip[5] = {0x83, 0xC4, 0x10, 0x90, 0x90};
    unsigned char* const site = reinterpret_cast<unsigned char*>(uintptr_t(0x0087253E));
    unsigned char now[5] = {};
    SIZE_T done = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), site, now, 5, &done) || done != 5) return;
    const unsigned char* want = on ? call : skip;
    if (!memcmp(now, want, 5)) return;
    if (memcmp(now, on ? skip : call, 5)) { static bool told = false; if (!told && LogFile) { told = true; AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"page-snow\",\"error\":\"unexpected code at 0x87253E, not patched\"}\n"); ReleaseSRWLockExclusive(&LogLock); } return; }
    DWORD old = 0;
    if (!VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &old)) return;
    memcpy(site, want, 5);
    VirtualProtect(site, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
}
// [weather] page_shadow_log=1 (diagnostic): every shadow caster the page builder 0x8721A0 takes from the
// game's object grid (its iterator [0xFA76A4] = 0x5E2C30, set at land load by 0x5E52E0) logged once
// (page-caster events: the 3D object, its class, mesh, position, the ground under it).
// page_rebuild_at=F,... (diagnostic): every block's page rebuilt at these camera frames.
static bool pageShadowLog = false;
static long rebuildAt[8] = {}; static int rebuildCount = 0;
static float GroundAt(float x, float z) {
    __try {
        const int bx = int(std::floor(x / 160.f)), bz = int(std::floor(z / 160.f));
        if (bx < 0 || bz < 0 || bx >= 32 || bz >= 32) return NAN;
        const unsigned char index = *reinterpret_cast<const volatile unsigned char*>(0x00e9c964 + bx * 32 + bz);
        if (!index) return NAN;
        const unsigned char* block = *reinterpret_cast<const unsigned char* const*>(0x00e9c564 + 4 * index);
        if (!block) return NAN;
        const float x0 = *reinterpret_cast<const float*>(block + 0x90c), z0 = *reinterpret_cast<const float*>(block + 0x910);
        const int r = (std::max)(0, (std::min)(16, int(std::lround((x - x0) / 10.f)))), c = (std::max)(0, (std::min)(16, int(std::lround((z - z0) / 10.f))));
        float scale = *reinterpret_cast<const volatile float*>(0x00c3720c);
        return block[8 * (r * 17 + c) + 4] * (scale < 0 ? -scale : scale);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return NAN; }
}
static void LogCaster(int object) {
    float at[3] = {}; DWORD vtable = 0, mesh = 0;
    __try {
        const float* p = reinterpret_cast<const float*>(object);
        vtable = *reinterpret_cast<const DWORD*>(object); mesh = *reinterpret_cast<const DWORD*>(object + 0x7c);
        at[0] = p[0xe]; at[1] = p[0xf]; at[2] = p[0x10];
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    const float ground = GroundAt(at[0], at[2]);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"page-caster\",\"camera_frame\":%ld,\"object\":\"%08x\",\"vtable\":\"%08lx\",\"mesh\":\"%08lx\",\"at\":[%.1f,%.1f,%.1f],\"ground\":%.1f}\n",
        ::bw_capture::CameraFrameNow(), object, vtable, mesh, at[0], at[1], at[2], ground);
    ReleaseSRWLockExclusive(&LogLock);
}
typedef int(__cdecl* CasterNext)();static CasterNext originalCasterNext = nullptr;
static int __cdecl LoggedCasterNext() {
    const int object = originalCasterNext();
    if (object && LogFile) {
        static std::unordered_set<int> seen;
        static int logged = 0;
        if (logged < 4000 && seen.insert(object).second) {
            ++logged;
            LogCaster(object);

        }
    }
    return object;
}
static void PageCasters() {
    if (!pageShadowLog) return;
    DWORD now = 0; SIZE_T done = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00fa76a4)), &now, 4, &done) || now != 0x005e2c30u) return;
    originalCasterNext = reinterpret_cast<CasterNext>(uintptr_t(now));
    const DWORD mine = DWORD(uintptr_t(&LoggedCasterNext));
    WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(0x00fa76a4)), &mine, 4, &done);
}
// [weather] cloud_shadows=N (22 Nov 2026): the weather clouds' shadows on the land. Each frame the cloud
// update 0x5E25C0 hands every weather cloud ([0xD1A270], stride 0x14: x, y, z, -, 3D object) to 0x86CFF0
// as a ground patch (record [0xFA2920 + 0x34 i], [0xFA51C0] of them: the picture sclouds.raw, 40 cells,
// strength = the cloud cover [0xBF3398] alpha x the cloud's edge fade, type 2) when the detail setting
// CloudShadows [0xC381F4] is on; world draw 0x5E5830 -> 0x86D360 -> 0x878C70 lowers each covered cell's
// light byte (+3, to no less than 0x30) for the frame and 0x86D460 puts it back after the draw. The light
// byte picks the terrain vertex colour from the light table [0xEDD90C]. 1 = as the game (default);
// 0 = CloudShadows held off. cloud_shadows_alt=N@A-B,... (diagnostic): N in these camera frames.
// cloud_over=X,Z (diagnostic): weather cloud 2 held at world X,Z (its patch covers X..X+400, Z..Z+400).
static int cloudShadows = 1;
static long cloudAltFrom[16] = {}, cloudAltTo[16] = {}; static int cloudAltValue[16] = {}, cloudAltCount = 0;
static float cloudOver[2] = {}; static bool cloudOverOn = false;
static void CloudShadows() {
    if (cloudShadows == 1 && cloudAltCount == 0 && !cloudOverOn) return;
    int want = cloudShadows;
    const LONG camera = ::bw_capture::CameraFrameNow();
    for (int i = 0; i < cloudAltCount; ++i) if (camera >= cloudAltFrom[i] && camera <= cloudAltTo[i]) want = cloudAltValue[i];
    static bool held = false; static DWORD saved = 1;
    SIZE_T done = 0;
    if (!want) {
        if (!held) { ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00c381f4)), &saved, 4, &done); held = true; }
        const DWORD zero = 0;
        WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(0x00c381f4)), &zero, 4, &done);
    } else if (held) {
        WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(0x00c381f4)), &saved, 4, &done);
        held = false;
    }
    if (cloudOverOn) {
        DWORD clouds = 0, count = 0;
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00d1a270)), &clouds, 4, &done);
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00d1a278)), &count, 4, &done);
        float c = 1.f, s = 0.f;   // world = (x c - z s + 1280, y, z c + x s + 1280), c = [0xBF33AC], s = [0xD1A27C]
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00bf33ac)), &c, 4, &done);
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00d1a27c)), &s, 4, &done);
        if (clouds && count > 2 && std::isfinite(c) && std::isfinite(s)) {
            const float dx = cloudOver[0] - 1280.f, dz = cloudOver[1] - 1280.f;
            const float x = dx * c + dz * s, z = dz * c - dx * s;
            WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(clouds + 2 * 0x14)), &x, 4, &done);
            WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(clouds + 2 * 0x14 + 8)), &z, 4, &done);
        }
    }
}
static void PageSnow() {
    CloudShadows();
    PageCasters();
    {
        const LONG camera = ::bw_capture::CameraFrameNow();
        for (int i = 0; i < rebuildCount; ++i) if (camera == rebuildAt[i]) { static LONG last = -1; if (last != camera) { last = camera; RebuildPages(); } }
    }
    if (pageSnow == 1 && snowAltCount == 0 && !snowOverOn && !fieldOwner) return;   // as the game: nothing touched
    int want = pageSnow;
    const LONG camera = ::bw_capture::CameraFrameNow();
    for (int i = 0; i < snowAltCount; ++i) if (camera >= snowAltFrom[i] && camera <= snowAltTo[i]) want = snowAltValue[i];
    // [weather] surface_field (Weather.inc): while the renderer draws the settled snow from the snow depth grid, the
    // game's own painting of it into the colour pages is skipped (it would be counted twice: the page went pale under
    // our snow and was classed as pale sand). Back on in 2001 raster frames, surface_alt windows and indoors.
    if (fieldOwnsSnow) want = 0;
    static int applied = 1;
    SetPageSnow(want);
    if (want != applied) { applied = want; if (snowAltCount > 0 || fieldOwner) RebuildPages(); }
    if (snowOverOn) {
        DWORD weather = 0;
        SIZE_T done = 0;
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00fa2918)), &weather, 4, &done);
        if (!weather) return;
        static float* grid = nullptr;
        if (!grid) grid = new float[128 * 128];
        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(weather)), grid, 128 * 128 * 4, &done)) return;
        bool changed = false;
        for (int r = 0; r < 128; ++r) for (int c = 0; c < 128; ++c) {
            const float dx = float(c) * 40.f - snowOver[0], dz = float(r) * 40.f - snowOver[1];
            if (dx * dx + dz * dz > snowOver[2] * snowOver[2]) continue;
            if (grid[r * 128 + c] != snowOver[3]) { grid[r * 128 + c] = snowOver[3]; changed = true; }
        }
        if (changed) WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(weather)), grid, 128 * 128 * 4, &done);
        static bool rebuilt = false;   // pages built before the snow was held: rebuild once, after the load
        if (!rebuilt && camera >= 300) { rebuilt = true; RebuildPages(); }
    }
}
// [sky] moon_azimuth=D moon_elevation=E (18 Nov 2026): where the moon light comes from
// at night, degrees (azimuth 0 = from +x, 90 = from +z); unset = as before (opposite the
// sun's bearing, 40 degrees up).
static float moonAzimuth = -1000.f, moonElevation = 40.f;
// [sky] fire_lights=N (18 Nov 2026): up to N warm point lights (D3D light slots fire_slot..)
// at the game's flames: additive billboards of the object sprite path (torches, braziers;
// stack +0x94 = 0x82F2A8) and of the fire particle path (campfires; +0x94 = 0x67B0E4), both
// through the billboard draw 0x840C50 (+0x30 = 0x840C5C). Positions from the previous frame,
// merged within fire_merge units; brightness grows from dusk to night. The lights carry
// specular alpha 0.4375, which the renderer scales by rtx.bwMarkedLightIntensity instead of
// rtx.lightConversionIntensityFactor (0 in general.conf). 0 = off (old).
static int fireLights = 0, fireSlot = 8;
static float fireColour[3] = {1.f, .55f, .2f};
static float fireRange = 30.f, fireMerge = 4.f, fireLift = 1.f;
// [sky] fire_flicker=A (22 Nov 2026): outdoors each fire light's brightness follows its flame's animation (the sprites'
// size x vertex brightness this frame over their slow mean), within 1 -+ A. Only the renderer's rtx.bwFireIntensity
// path uses the brightness (the old conversion normalises it away). 0 = steady (old).
static float fireFlicker = 0.f;
// [sky] fire_log=1 (8 Dec 2026, diagnostic): one line per new kind of flame sprite the fire lights take (texture, its mean
// colour, the vertex colour, the call stack's code addresses), at most 400 lines. 0 = off.
static bool fireLog = false;
// [sky] fire_skip_class=A,B,... (8 Dec 2026, engine agent "bridge fx"): a flame sprite is not a fire light when a game object
// on its call stack (the object whose effect draws it) has an RTTI class name containing one of these. Empty = none (old).
static char fireSkipClass[256] = {};
// [sky] fire_warm=F (8 Dec 2026, engine agent "bridge fx2"): outdoors a flame sprite is a fire light only when its colour
// (stage-0 texture mean x vertex colour) is warm: red >= green and blue <= F x red. Flames (torches, campfires, burning)
// are orange/red (blue/red 0.1-0.55); the bubbles' and the Hand's white glints (~0.92) and green/blue glows are skipped.
// 0 = no colour test (old).
static float fireWarm = 0.f;
// [sky] fire_min_dist=D (9 Dec 2026): outdoors a flame sprite whose unprojected world position is closer than D world units
// to CpuCamera (e.g. screen-space HUD/Hand flame icons unprojected near the near plane) is not a fire light. 0 = off (old).
static float fireMinDist = 0.f;
static volatile LONG statsEvery = 600;   // [sky] log_every: frames between sky-state lines (0 off)

static bool Read(const void* address, void* out, size_t bytes) {
    SIZE_T done = 0;
    return ReadProcessMemory(GetCurrentProcess(), address, out, bytes, &done) && done == bytes;
}
static float ReadFloat(DWORD address, float fallback) {
    float v = fallback;
    return Read(reinterpret_cast<const void*>(uintptr_t(address)), &v, 4) && std::isfinite(v) ? v : fallback;
}
static DWORD ReadDword(DWORD address) {
    DWORD v = 0;
    Read(reinterpret_cast<const void*>(uintptr_t(address)), &v, 4);
    return v;
}
// The game's time-of-day light (19 Dec 2026, Ghidra on runblack 1.42: 0x869850, called each frame):
// a palette of 8 rows x 32 steps over the clock ([0xEDC35C] -> dwords, row r step i at 4*(32r+i)),
// interpolated between two steps into 8 colours at 0xFA26C8.. : rows 0..2 the good/neutral/evil
// sky colours, cross-faded by the land's alignment [0xFA2758] into the sky colour [0xFA26A4];
// row 3 [0xFA26D4] the shade end of the light table, row 4 [0xFA26D8] the sea colour, row 5
// [0xFA26DC] the sun object, row 6 [0xFA26E0] the bright end. The 256-entry light table
// 0xEDD90C (terrain diffuse and the objects' software lighting) is built from row 3, the sky
// colour and row 6; the fog colour is the sky colour / 3.
static void LogGameLight(FILE* f) {
    fprintf(f, ",\"tod\":[");
    for (int k = 0; k < 8; ++k) fprintf(f, "%s\"%06lx\"", k ? "," : "", ReadDword(0x00fa26c8 + 4 * k) & 0xffffffu);
    fprintf(f, "],\"light_table\":[");
    static const int at[] = {0, 8, 16, 24, 32, 40, 47, 48, 64, 96, 128, 160, 192, 224, 255};
    for (int k = 0; k < int(sizeof(at) / sizeof(at[0])); ++k) fprintf(f, "%s\"%06lx\"", k ? "," : "", ReadDword(0x00edd90c + 4 * at[k]) & 0xffffffu);
    fprintf(f, "],\"game_ratio\":[%.3f,%.3f,%.3f],\"sky_align\":%.3f", gameRatio[0], gameRatio[1], gameRatio[2], SkyAlign());
}
// The game's sky colour now over its noon value, per channel ([sky] game_light). False if unreadable.
static bool GameRatio(float out[3]) {
    const DWORD table = ReadDword(0x00edc35c), sky = ReadDword(0x00fa26a4);
    if (!table) return false;
    float a = 1.f;
    Read(reinterpret_cast<const void*>(uintptr_t(0x00fa2758)), &a, 4);
    if (!std::isfinite(a)) a = 1.f;
    a = (std::min)(2.f, (std::max)(0.f, a));
    // 0x869850: the sky colour is row r of the palette at step (2 - blend) x 15, rows 0..2 cross-faded
    // by the alignment (0..1 good to neutral, 1..2 neutral to evil); noon (blend 0) is step 30.
    const int lo = a < 1.f ? 0 : 1;
    const float t = a < 1.f ? a : a - 1.f;
    const DWORD c0 = ReadDword(table + 4 * (32 * lo + 30)), c1 = ReadDword(table + 4 * (32 * (lo + 1) + 30));
    if (!c0 && !c1) return false;
    for (int k = 0; k < 3; ++k) {
        const int shift = 16 - 8 * k;
        const float noon = float((c0 >> shift) & 0xff) + (float((c1 >> shift) & 0xff) - float((c0 >> shift) & 0xff)) * t;
        const float now = float((sky >> shift) & 0xff);
        float r = noon > 1.f ? now / noon : 1.f;
        r = (std::min)(2.f, (std::max)(0.f, r));
        out[k] = gameLightStrength == 1.f ? r : std::pow(r, gameLightStrength);
    }
    return true;
}
static void LogPalette(FILE* f) {   // the palette itself, once per palette address (a land loads its own)
    static DWORD logged = 0;
    const DWORD table = ReadDword(0x00edc35c);
    if (!table || table == logged) return;
    logged = table;
    fprintf(f, "{\"event\":\"sky-palette\",\"address\":\"%08lx\",\"rows\":[", table);
    for (int r = 0; r < 8; ++r) {
        fprintf(f, "%s[", r ? "," : "");
        for (int i = 0; i < 32; ++i) fprintf(f, "%s\"%08lx\"", i ? "," : "", ReadDword(table + 4 * (32 * r + i)));
        fprintf(f, "]");
    }
    fprintf(f, "]}\n");
}
static void SetClock(float h) {
    float zero = 0.f;
    SIZE_T done = 0;
    WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(0x00bf3380)), &h, 4, &done);
    WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(0x00bf3384)), &h, 4, &done);
    WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(0x00d1a268)), &zero, 4, &done);
}
// [sky] sweep_from=F sweep_to=T: between bridge frames F and T step the clock
// through 0..24 h and log what the game derives from it (sky-sweep events),
// then put the clock back. A diagnostic of the game's time-of-day mapping.
static LONG sweepFrom = 0, sweepTo = 0;
static float sweepSaved = -1.f;
static float Hour();
static float Blend();
static void Sweep(LONG frame) {
    if (sweepTo <= sweepFrom || frame < sweepFrom || frame > sweepTo + 1) return;
    if (frame == sweepFrom) sweepSaved = Hour();
    if (frame == sweepTo + 1) { if (sweepSaved >= 0.f) SetClock(sweepSaved); return; }
    // The game derives the sky state from the clock during the frame, so log
    // the state of the hour set one frame earlier.
    if (frame > sweepFrom && (frame - sweepFrom) % 4 == 0 && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"sky-sweep\",\"frame\":%ld,\"hour\":%.3f,\"blend\":%.3f,\"sun_y\":%.0f,\"sun_alpha\":%.0f,\"fog\":[%.1f,%.1f],\"sky_colour\":\"%08lx\"",
            frame, Hour(), Blend(), ReadFloat(0x00fa2714, 0.f), ReadFloat(0x00c395a8, -1.f), ReadFloat(0x00c37220, 0.f), ReadFloat(0x00c37224, 0.f),
            [] { DWORD v = 0; Read(reinterpret_cast<const void*>(uintptr_t(0x00fa26a4)), &v, 4); return v; }());
        LogGameLight(LogFile);
        fprintf(LogFile, "}\n");
        LogPalette(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
    SetClock(24.f * float(frame - sweepFrom) / float(sweepTo - sweepFrom));
}
// [sky] hold_hours=H1,H2,... hold_from=F hold_frames=N: from bridge frame F
// hold the clock at H1 for N frames, then H2, ... (the last stays). One launch
// then shows the same view at several hours (diagnostic; off by default).
static float holdHours[16] = {};
static int holdCount = 0;
// [sky] hold_night_levels=L1,L2,...: with hold_hours, night_level for each
// segment (diagnostic: several night brightnesses in one launch).
static float holdNight[16] = {};
static int holdNightCount = 0;
static LONG holdFrom = 0, holdFrames = 0;
static void SetSkyAlign(float a) {
    a = (std::min)(2.f, (std::max)(0.f, a));
    SIZE_T done = 0;
    WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(0x00bf3378)), &a, 4, &done);
    WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(0x00bf337c)), &a, 4, &done);
    WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(0x00fa2758)), &a, 4, &done);
}
static float SkyAlign() {
    float a = 1.f;
    Read(reinterpret_cast<const void*>(uintptr_t(0x00fa2758)), &a, 4);
    if (!std::isfinite(a)) a = 1.f;
    return (std::min)(2.f, (std::max)(0.f, a));
}
static float EvilAlign() { return alignAtmosphere ? (std::min)(1.f, (std::max)(0.f, SkyAlign() - 1.f)) : 0.f; }
static float GoodAlign() { return alignAtmosphere ? (std::min)(1.f, (std::max)(0.f, 1.f - SkyAlign())) : 0.f; }
static float EvilFactor() {
    if (!alignAtmosphere) return 0.f;
    const float ev = (std::min)(1.f, (std::max)(0.f, SkyAlign() - 1.f));
    const float dayW = (std::min)(1.f, (std::max)(0.f, 1.f - Blend()));
    return ev * dayW;
}
static float GoodFactor() {
    if (!alignAtmosphere) return 0.f;
    const float gd = (std::min)(1.f, (std::max)(0.f, 1.f - SkyAlign()));
    const float dayW = (std::min)(1.f, (std::max)(0.f, 1.f - Blend()));
    return gd * dayW;
}
// Each frame (BeginScene): hold the clock, alignment, or sweep it.
static void PageSnow();
namespace moon { static void Phase(); }   // [sky] moon_days (SkyMoon.inc)
static void BeginFrame(LONG frame) {
    moon::Phase();
    PageSnow();
    Sweep(frame);
    if (holdAlignCount > 0 && holdAlignFrames > 0) {
        const LONG cam = ::bw_capture::CameraFrameNow();
        if (cam >= holdAlignFrom) {
            const LONG seg = (std::min)(LONG(holdAlignCount - 1), (cam - holdAlignFrom) / holdAlignFrames);
            SetSkyAlign(holdAligns[seg]);
        }
    } else if (forceAlign >= 0.f) {
        SetSkyAlign(forceAlign);
    }
    if (holdCount > 0 && holdFrames > 0 && frame >= holdFrom) {
        const LONG segment = (std::min)(LONG(holdCount - 1), (frame - holdFrom) / holdFrames);
        SetClock(holdHours[segment]);
        if (segment < holdNightCount) nightLevel = holdNight[segment];
        return;
    }
    if (forceHour >= 0.f && !(frame >= sweepFrom && frame <= sweepTo && sweepTo > sweepFrom)) SetClock(forceHour);
}
static float Hour() {
    float h = ReadFloat(0x00bf3380, 12.f);
    h = std::fmod(h, 24.f);
    return h < 0 ? h + 24.f : h;
}
// The game's day/dusk/night blend: 0 day, 1 dusk or dawn, 2 night.
static float Blend() { return (std::min)(2.f, (std::max)(0.f, ReadFloat(0x00fa26bc, 0.f))); }

// Sun (or, at night, moon) for the converted light 0: unit vector toward the
// light, and its colour times brightness.
static void Sun(float toward[3], float colour[3]) {
    const float pi = 3.14159265f;
    // The game's own sun: its sprite's height [0xFA2714] runs 0 (night) to 7500
    // (noon) with the clock (0x86C020), and the sky's blend [0xFA26BC] goes
    // day 0 -> dusk 1 -> night 2 (16 Nov 2026 sweep, Land 1: day from about
    // 2 h to 22 h, dusk about 22-23 h and 1-2 h, night about 23.5-0.5 h). The
    // light's elevation follows the sprite's height, lowered toward the
    // horizon as the sky turns to dusk, so light and sky always agree.
    const float height = (std::min)(1.f, (std::max)(0.f, ReadFloat(0x00fa2714, 7500.f) / 7500.f));
    const float b = Blend();
    float elevation = sunPeak * height * (1.f - (std::min)(1.f, b));
    auto smooth = [](float a, float c, float x) { const float t = (std::min)(1.f, (std::max)(0.f, (x - a) / (c - a))); return t * t * (3.f - 2.f * t); };
    // Colour: white at 25 degrees and above, warm toward the horizon and at
    // dusk, the moon's beyond dusk.
    const float t = smooth(0.f, 25.f, elevation) * (1.f - (std::min)(1.f, b));
    float c[3], level = duskLevel + (dayLevel - duskLevel) * t;
    for (int k = 0; k < 3; ++k) c[k] = duskColour[k] + (dayColour[k] - duskColour[k]) * t;
    if (gameLight && GameRatio(gameRatio)) {   // [sky] game_light: the game's own light over the day
        for (int k = 0; k < 3; ++k) c[k] = dayColour[k] * gameRatio[k];
        level = dayLevel;
    }
    if (alignAtmosphere) {
        const float ev = EvilFactor(), gd = GoodFactor();
        if (ev > 0.f) {
            // Brooding overcast storm pallor (keep B/R <= 1.02 so rtx.bwNightGrade never misfires by day).
            const float evTint[3] = {.94f, .90f, .95f};
            for (int k = 0; k < 3; ++k) c[k] *= 1.f + (evTint[k] - 1.f) * ev;
            level *= 1.f + (evilSun - 1.f) * ev;
        }
        if (gd > 0.f) {
            const float gdTint[3] = {1.03f, 1.01f, .93f};
            for (int k = 0; k < 3; ++k) c[k] *= 1.f + (gdTint[k] - 1.f) * gd;
            level *= 1.f + (goodSun - 1.f) * gd;
        }
        const float duskW = (std::max)(0.f, 1.f - std::abs(b - 1.f));
        const float evDusk = EvilAlign() * duskW;
        if (evDusk > 0.f) {
            const float edTint[3] = {1.06f, .84f, .86f};
            for (int k = 0; k < 3; ++k) c[k] *= 1.f + (edTint[k] - 1.f) * evDusk;
            level *= 1.f + (evilDuskSun - 1.f) * evDusk;
        }
    }
    float az[2] = {-.70710678f, -.70710678f};   // the sprite's bearing, (-x, -z)
    if (b > 1.f) {
        const float n = b - 1.f;   // 0 dusk .. 1 night
        // [sky] night_colour_power=P: the colour turns into the moon's by n ^ P (1 = linearly, old); above 1 the hour
        // after dusk keeps the game's own (purple-blue) light. Brightness and direction unchanged.
        const float nc = nightColourPower == 1.f ? n : std::pow(n, nightColourPower);
        for (int k = 0; k < 3; ++k) c[k] += (nightColour[k] - c[k]) * nc;
        level += (nightLevel - level) * n;
        if (alignAtmosphere) level *= 1.f - 0.18f * EvilAlign() * n;
        // The moon: high in the opposite quarter, so shadows never stretch
        // across the whole land.
        if (n > .5f) {
            if (moonAzimuth > -999.f) { const float a = moonAzimuth * pi / 180.f; az[0] = std::cos(a); az[1] = std::sin(a); }
            else { az[0] = -az[0]; az[1] = -az[1]; }
            elevation = moonElevation;
        }
    }
    elevation = (std::max)(elevation, minElevation);
    // Quantised to 0.25 degree: Remix keys converted lights by direction, so a
    // slowly moving sun becomes a new light only when it has moved visibly.
    elevation = std::round(elevation * 4.f) / 4.f;
    const float e = elevation * pi / 180.f;
    toward[0] = az[0] * std::cos(e); toward[1] = std::sin(e); toward[2] = az[1] * std::cos(e);
    for (int k = 0; k < 3; ++k) colour[k] = std::round(c[k] * level * 64.f) / 64.f;
}

// [sky] state_light: the sky colour (0..1) and blend / 2 for the own light's ambient.
static void SkyState(float out[4]) {
    DWORD sky = 0;
    Read(reinterpret_cast<const void*>(uintptr_t(0x00fa26a4)), &sky, 4);
    out[0] = float((sky >> 16) & 0xff) / 255.f; out[1] = float((sky >> 8) & 0xff) / 255.f; out[2] = float(sky & 0xff) / 255.f;
    out[3] = std::round(Blend() * 32.f) / 64.f;   // quantised: 1/64 steps of blend / 2
}

enum Kind { None = 0, Dome, SunObject, Moon, Glare, DepthQuad, MoonReflection };
// Which sky draw this is, from the DIP return address and return addresses
// at fixed stack offsets from it (as dumped at run time: the object renderer's
// dispatcher parent at +0x30, the sky function's call through the object
// vtable at +0x94). Fixed offsets, not a search: return addresses left in
// uninitialised locals by the sky code earlier in the frame would otherwise
// match later object draws.
// Texture factor for the clouds ([sky] cloud_tint).
static DWORD CloudTint(bool asSky) {
    DWORD sky = 0;
    Read(reinterpret_cast<const void*>(uintptr_t(0x00fa26a4)), &sky, 4);
    float c[3] = {float((sky >> 16) & 0xff), float((sky >> 8) & 0xff), float(sky & 0xff)};
    const float m = (std::max)(1.f, (std::max)(c[0], (std::max)(c[1], c[2])));
    const float b = Blend();
    float day = cloudDay;
    if (asSky) {   // [sky] cloud_sky_blend: the over-blended sky clouds' own day level; the _alt list may set it for its window
        if (cloudSkyDay >= 0.f) day = cloudSkyDay;
        if (CloudSkyBlendNow(&day) != 1) day = cloudDay;
    }
    const float ev = EvilFactor();
    const float hue = (std::max)((std::min)(1.f, b), ev * evilCloudHue);
    float level = b <= 1.f ? day + (cloudDusk - day) * b : cloudDusk + (cloudNight - cloudDusk) * (b - 1.f);
    level *= 1.f + (evilCloud - 1.f) * ev;
    DWORD out = 0xff000000u;
    for (int k = 0; k < 3; ++k) {
        const float v = (1.f + (c[k] / m - 1.f) * hue) * level;
        out |= DWORD((std::min)(255.f, (std::max)(0.f, v * 255.f + .5f))) << (16 - 8 * k);
    }
    return out;
}
// Texture factor for the vertex-buffer cloud strips ([sky] cloud_vb_sky=7).
static DWORD CloudVbTint() {
    DWORD sky = 0;
    Read(reinterpret_cast<const void*>(uintptr_t(0x00fa26a4)), &sky, 4);
    float c[3] = {float((sky >> 16) & 0xff), float((sky >> 8) & 0xff), float(sky & 0xff)};
    const float m = (std::max)(1.f, (std::max)(c[0], (std::max)(c[1], c[2])));
    const float b = Blend();
    const float ev = EvilFactor();
    const float hue = (std::max)((std::min)(1.f, b) * cloudVbHue, ev * evilCloudHue * .7f);
    float level = b <= 1.f ? cloudVbDay + (cloudVbDusk - cloudVbDay) * b : cloudVbDusk + (cloudNight - cloudVbDusk) * (b - 1.f);
    level *= 1.f + (evilCloud - 1.f) * ev;
    DWORD out = 0xff000000u;
    for (int k = 0; k < 3; ++k) {
        const float v = (1.f + (c[k] / m - 1.f) * hue) * level;
        out |= DWORD((std::min)(255.f, (std::max)(0.f, v * 255.f + .5f))) << (16 - 8 * k);
    }
    return out;
}
static Kind Classify(void* caller, const void* returnSlot) {
    if (caller == reinterpret_cast<void*>(0x0082f617)) return DepthQuad;
    if (caller != reinterpret_cast<void*>(0x0082f919) || !returnSlot) return None;
    const size_t avail = StackAvailableDwords(returnSlot, 41);
    if (avail <= 0x94u / 4u) return None;
    const DWORD* const s = static_cast<const DWORD*>(returnSlot);
    switch (s[0x94u / 4u]) {
    case 0x0086b77au: case 0x0086b7c1u: return Dome;       // 0x86B6B0 through vtable+0x108
    case 0x0086c20du: return SunObject;                    // 0x86C140
    case 0x0086bcc9u: return Glare;                        // 0x86BB60 from EndFrame
    case 0x0086ac1fu: case 0x0086ac4cu: return Moon;       // 0x86A930 moon mesh
    default: break;
    }
    // The moon halo quad: 0x81C090 (return 0x81C5B6 at +0x30) from 0x86A930
    // (0x86AB97 at +0x50); its caller in SkyRender says which pass.
    if (s[0x30u / 4u] == 0x0081c5b6u && s[0x50u / 4u] == 0x0086ab97u) {
        const size_t limit = avail <= 0xa0u / 4u ? avail : (0xa0u / 4u + 1u);
        for (size_t i = 0x54u / 4u; i < limit; ++i) {
            if (s[i] == 0x0086b6a1u) return MoonReflection;
            if (s[i] == 0x0086b662u) return Moon;
        }
        return Moon;
    }
    return None;
}
// The mist class's draws (weather clouds and other mist billboards): the mist
// draw 0x7FA300 sets [0xC39264] to 0xD2 around its object draw, and its
// return 0x7FA57C sits at +0xEC from the DIP return slot (run-time dump).
static volatile LONG mistDraws = 0;
static bool IsMist(void* caller, const void* returnSlot) {
    if (caller != reinterpret_cast<void*>(0x0082f919) || !returnSlot) return false;
    if ((*reinterpret_cast<const volatile DWORD*>(uintptr_t(0x00c39264)) & 0xffu) == 0xd2u) return true;
    DWORD ret = 0;
    return StackReadDword(returnSlot, 0xecu, ret) && ret == 0x007fa57cu;
}
static bool IsGroundMist(void* caller, const void* returnSlot) {
    if (caller != reinterpret_cast<void*>(0x0082f919) || !returnSlot) return false;
    DWORD ret = 0;
    return StackReadDword(returnSlot, 0x94u, ret) && ret == 0x007fa769u;
}
static int GroundMistVbNow() {
    if (groundVbAltCount) {
        const LONG camera = ::bw_capture::CameraFrameNow();
        for (int k = 0; k < groundVbAltCount; ++k) if (camera >= groundVbAltFrom[k] && camera <= groundVbAltTo[k]) return groundVbAltMode[k];
    }
    return groundMistVb;
}
static int GroundMistMode() {
    if (groundAltCount) {
        const LONG camera = ::bw_capture::CameraFrameNow();
        for (int k = 0; k < groundAltCount; ++k) if (camera >= groundAltFrom[k] && camera <= groundAltTo[k]) return groundAltMode[k];
    }
    return groundMist;
}
// Set by TraceIndexed for the draw being converted: place every vertex at
// infinity along its view ray and pin the viewport (Remix sky).
static thread_local bool forceInfinite = false;
// Dome colour factor for the current sky state: 1 by day, dusk_sky at dusk,
// night_sky at night (the sky dome lights the scene in Remix, so a bright
// orange dusk dome turned the whole land orange and overexposed it).
static float DomeScale() {
    const float b = Blend();
    float s = b <= 1.f ? 1.f + (duskSky - 1.f) * b : duskSky + (nightSky - duskSky) * (b - 1.f);
    if (alignAtmosphere) {
        const float duskW = (std::max)(0.f, 1.f - std::abs(b - 1.f));
        const float nightW = (std::min)(1.f, (std::max)(0.f, b - 1.f));
        s *= 1.f + (evilSky - 1.f) * EvilFactor() + .06f * GoodFactor()
            + (evilDuskSky - 1.f) * EvilAlign() * duskW
            + (evilNightSky - 1.f) * EvilAlign() * nightW
            + (goodNightAurora - 1.f) * GoodAlign() * nightW;
    }
    return s;
}
struct Scope {
    explicit Scope(bool on) { forceInfinite = on; }
    ~Scope() { forceInfinite = false; }
};
// [sky] deband=1 (22 Nov 2026, engine agent): the sky dome's textures are 16-bit (the sources
// Data\WeatherSystem\sky_*.555 are 5 bits per channel and the game blends them into 16-bit
// surfaces), so wide, slowly varying skies fall into flat steps one level (1/31) apart, which
// exposure and the 4K screen make read as posterised bands (strong in the dark dusk reds). For
// the dome's draw the bridge binds an 8-bit-per-channel copy instead, smoothed where neighbouring
// texels differ by at most deband_threshold source levels (deband_radius texels, tent weights,
// across then down; across wraps, as the dome's panorama does): the steps become ramps, while
// cloud edges (larger differences) stay sharp. Only rows that changed since the last draw are
// redone (the game refills 32 rows a frame; at a held hour the content is unchanged). Any 16-bit
// format (masks read from the surface); 32-bit textures are left as they are. 0 = off (old).
// deband_alt=M@A-B[,...]: mode M (0/1) for camera frames A..B (in-run comparisons).
// deband_dump=1: the first source and result written once to %TEMP%\bw-sky-deband-*.ppm.
static int deband = 0;
static int debandRadius = 4;
static float debandThreshold = 1.f;
static int debandAltMode[8] = {}; static long debandAltFrom[8] = {}, debandAltTo[8] = {}; static int debandAltCount = 0;
static int debandDump = 0;
static volatile LONG debandBuilds = 0, debandRowsDone = 0, debandUses = 0;
static double debandMs = 0.0;
static int DebandNow() {
    if (debandAltCount) {
        const LONG camera = ::bw_capture::CameraFrameNow();
        for (int k = 0; k < debandAltCount; ++k) if (camera >= debandAltFrom[k] && camera <= debandAltTo[k]) return debandAltMode[k];
    }
    return deband;
}
struct DebandEntry {
    IDirectDrawSurface7* out = nullptr;
    int w = 0, h = 0, channels = 0;
    DWORD masks[4] = {};
    std::vector<WORD> last;        // the source texels as last seen
    std::vector<float> levels;     // per texel and channel, in the channel's own levels (0..2^bits-1)
    std::vector<float> across;     // after the horizontal pass
    std::vector<DWORD> result;     // A8R8G8B8
    std::vector<DWORD> packed;     // source levels, one byte per channel (gating)
};
static std::unordered_map<IDirectDrawSurface7*, DebandEntry> debandCache;
static void MaskShift(DWORD mask, int& shift, int& bits) {
    shift = 0; bits = 0;
    if (!mask) return;
    while (!((mask >> shift) & 1u)) ++shift;
    while ((mask >> (shift + bits)) & 1u) ++bits;
}
static void DebandDumpPpm(const wchar_t* name, const DebandEntry& e, bool source) {
    wchar_t dir[MAX_PATH] = {}; GetTempPathW(MAX_PATH, dir);
    std::wstring path = std::wstring(dir) + name;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return;
    fprintf(f, "P6\n%d %d\n255\n", e.w, e.h);
    for (int i = 0; i < e.w * e.h; ++i) {
        unsigned char rgb[3];
        if (source) {
            for (int c = 0; c < 3; ++c) { int s, b; MaskShift(e.masks[c], s, b); const float m = float((1 << b) - 1); rgb[c] = (unsigned char)(m > 0 ? e.levels[size_t(i) * 4 + c] / m * 255.f + .5f : 0); }
        } else {
            const DWORD p = e.result[size_t(i)]; rgb[0] = (unsigned char)(p >> 16); rgb[1] = (unsigned char)(p >> 8); rgb[2] = (unsigned char)p;
        }
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}
// The smoothed copy of a 16-bit sky texture, or nullptr (leave the game's).
static IDirectDrawSurface7* Debanded(IDirect3DDevice7* device, IDirectDrawSurface7* source) {
    DDSURFACEDESC2 sd = {}; sd.dwSize = sizeof(sd);
    if (FAILED(source->GetSurfaceDesc(&sd)) || sd.ddpfPixelFormat.dwRGBBitCount != 16 || !(sd.ddpfPixelFormat.dwFlags & DDPF_RGB) ||
        sd.dwWidth < 2 || sd.dwHeight < 2 || sd.dwWidth > 2048 || sd.dwHeight > 2048) return nullptr;
    const int w = int(sd.dwWidth), h = int(sd.dwHeight);
    const DWORD masks[4] = {sd.ddpfPixelFormat.dwRBitMask, sd.ddpfPixelFormat.dwGBitMask, sd.ddpfPixelFormat.dwBBitMask,
                            (sd.ddpfPixelFormat.dwFlags & DDPF_ALPHAPIXELS) ? sd.ddpfPixelFormat.dwRGBAlphaBitMask : 0u};
    DebandEntry& e = debandCache[source];
    if (e.w != w || e.h != h || memcmp(e.masks, masks, sizeof(masks)) != 0) {
        if (e.out) { e.out->Release(); e.out = nullptr; }
        e.w = w; e.h = h; memcpy(e.masks, masks, sizeof(masks));
        e.last.assign(size_t(w) * h, 0); e.levels.assign(size_t(w) * h * 4, 0.f); e.across.assign(size_t(w) * h * 4, 0.f);
        e.result.assign(size_t(w) * h, 0xff000000u);
        e.channels = 0;
    }
    LARGE_INTEGER t0, t1, fq; QueryPerformanceCounter(&t0);
    std::vector<WORD> now(size_t(w) * h);
    {
        DDSURFACEDESC2 ld = {}; ld.dwSize = sizeof(ld);
        if (FAILED(source->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr)) || !ld.lpSurface) return e.out;
        for (int y = 0; y < h; ++y) memcpy(&now[size_t(y) * w], static_cast<const unsigned char*>(ld.lpSurface) + size_t(y) * ld.lPitch, size_t(w) * 2);
        source->Unlock(nullptr);
    }
    const bool fresh = e.out == nullptr;
    std::vector<char> dirty(size_t(h), 0);
    int dirtyCount = 0;
    for (int y = 0; y < h; ++y)
        if (fresh || memcmp(&now[size_t(y) * w], &e.last[size_t(y) * w], size_t(w) * 2) != 0) { dirty[size_t(y)] = 1; ++dirtyCount; }
    if (!dirtyCount) return e.out;
    if (!e.out) {
        IDirect3D7* d3d = nullptr; IDirectDraw7* dd = nullptr;
        if (FAILED(device->GetDirect3D(&d3d)) || !d3d) return nullptr;
        const HRESULT q = d3d->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&dd));
        d3d->Release();
        if (FAILED(q) || !dd) return nullptr;
        DDSURFACEDESC2 cd = {}; cd.dwSize = sizeof(cd);
        cd.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
        cd.dwWidth = DWORD(w); cd.dwHeight = DWORD(h);
        cd.ddsCaps.dwCaps = DDSCAPS_TEXTURE; cd.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
        cd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT); cd.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
        cd.ddpfPixelFormat.dwRGBBitCount = 32; cd.ddpfPixelFormat.dwRBitMask = 0x00ff0000; cd.ddpfPixelFormat.dwGBitMask = 0x0000ff00;
        cd.ddpfPixelFormat.dwBBitMask = 0x000000ff; cd.ddpfPixelFormat.dwRGBAlphaBitMask = 0xff000000;
        const HRESULT c = dd->CreateSurface(&cd, &e.out, nullptr);
        dd->Release();
        if (FAILED(c) || !e.out) { e.out = nullptr; return nullptr; }
    }
    int shift[4], bits[4]; float top[4];
    for (int c = 0; c < 4; ++c) { MaskShift(masks[c], shift[c], bits[c]); top[c] = float((1 << bits[c]) - 1); }
    const int smoothChannels = bits[3] >= 2 ? 4 : 3;   // 1-bit alpha (or none) is kept as it is
    // levels of the changed rows
    for (int y = 0; y < h; ++y) {
        if (!dirty[size_t(y)]) continue;
        for (int x = 0; x < w; ++x) {
            const WORD p = now[size_t(y) * w + x];
            float* l = &e.levels[(size_t(y) * w + x) * 4];
            for (int c = 0; c < 4; ++c) l[c] = bits[c] ? float((p & masks[c]) >> shift[c]) : 0.f;
        }
        memcpy(&e.last[size_t(y) * w], &now[size_t(y) * w], size_t(w) * 2);
    }
    const int R = debandRadius;
    // gating on whole source levels (packed one byte per channel, the alpha byte left out when it is kept)
    const int T = int(debandThreshold + .5f);
    std::vector<DWORD>& packed = e.packed;
    if (packed.size() != size_t(w) * h) packed.assign(size_t(w) * h, 0);
    for (int y = 0; y < h; ++y) {
        if (!dirty[size_t(y)]) continue;
        for (int x = 0; x < w; ++x) {
            const float* l = &e.levels[(size_t(y) * w + x) * 4];
            DWORD p = 0;
            for (int c = 0; c < smoothChannels; ++c) p |= DWORD(int(l[c]) & 0xff) << (8 * c);
            packed[size_t(y) * w + x] = p;
        }
    }
    auto close = [&](DWORD a, DWORD b) {
        for (int c = 0; c < smoothChannels; ++c) { const int d = int((a >> (8 * c)) & 0xff) - int((b >> (8 * c)) & 0xff); if (d > T || d < -T) return false; }
        return true;
    };
    std::vector<int> wrap(size_t(w) + 2 * size_t(R));
    for (int i = 0; i < w + 2 * R; ++i) wrap[size_t(i)] = ((i - R) % w + w) % w;
    // across (horizontal, wrapping) for the changed rows
    for (int y = 0; y < h; ++y) {
        if (!dirty[size_t(y)]) continue;
        for (int x = 0; x < w; ++x) {
            const DWORD centre = packed[size_t(y) * w + x];
            float sum[4] = {}, ws = 0.f;
            for (int d = -R; d <= R; ++d) {
                const int xx = wrap[size_t(x + d + R)];
                if (!close(centre, packed[size_t(y) * w + xx])) continue;
                const float* n = &e.levels[(size_t(y) * w + xx) * 4];
                const float wt = float(R + 1 - (d < 0 ? -d : d));
                for (int c = 0; c < 4; ++c) sum[c] += wt * n[c];
                ws += wt;
            }
            float* o = &e.across[(size_t(y) * w + x) * 4];
            for (int c = 0; c < 4; ++c) o[c] = sum[c] / ws;
        }
    }
    // down (vertical, clamped) for every row within R of a changed one; gate on the source levels
    std::vector<char> redo(size_t(h), 0);
    for (int y = 0; y < h; ++y) if (dirty[size_t(y)]) for (int d = -R; d <= R; ++d) { const int yy = y + d; if (yy >= 0 && yy < h) redo[size_t(yy)] = 1; }
    int rows = 0;
    for (int y = 0; y < h; ++y) {
        if (!redo[size_t(y)]) continue;
        ++rows;
        for (int x = 0; x < w; ++x) {
            const float* centre = &e.levels[(size_t(y) * w + x) * 4];
            float sum[4] = {}, ws = 0.f;
            for (int d = -R; d <= R; ++d) {
                const int yy = y + d;
                if (yy < 0 || yy >= h) continue;
                if (!close(packed[size_t(y) * w + x], packed[size_t(yy) * w + x])) continue;
                const float wt = float(R + 1 - (d < 0 ? -d : d));
                const float* a = &e.across[(size_t(yy) * w + x) * 4];
                for (int c = 0; c < 4; ++c) sum[c] += wt * a[c];
                ws += wt;
            }
            DWORD rgba[4];
            for (int c = 0; c < 4; ++c) {
                float v = c < smoothChannels ? sum[c] / ws : centre[c];
                v = top[c] > 0.f ? v / top[c] : (c == 3 ? 1.f : 0.f);
                rgba[c] = DWORD((std::min)(255.f, (std::max)(0.f, v * 255.f + .5f)));
            }
            e.result[size_t(y) * w + x] = (rgba[3] << 24) | (rgba[0] << 16) | (rgba[1] << 8) | rgba[2];
        }
    }
    {
        DDSURFACEDESC2 ld = {}; ld.dwSize = sizeof(ld);
        if (SUCCEEDED(e.out->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr)) && ld.lpSurface) {
            for (int y = 0; y < h; ++y) memcpy(static_cast<unsigned char*>(ld.lpSurface) + size_t(y) * ld.lPitch, &e.result[size_t(y) * w], size_t(w) * 4);
            e.out->Unlock(nullptr);
        }
    }
    QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&fq);
    debandMs += double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(fq.QuadPart);
    InterlockedIncrement(&debandBuilds); InterlockedExchangeAdd(&debandRowsDone, rows);
    if (debandDump == 1 && fresh) {
        debandDump = 2;
        DebandDumpPpm(L"bw-sky-deband-source.ppm", e, true);
        DebandDumpPpm(L"bw-sky-deband-result.ppm", e, false);
    }
    return e.out;
}
#include "SkyHires.inc"
#include "SkyMoon.inc"   // [sky] moon_file: the moon from a smooth copy of its 2001 picture
static volatile LONG counts[7] = {};
static void LogState(LONG frame) {
    if (!LogFile || statsEvery <= 0 || frame % statsEvery != 0) return;
    float toward[3], colour[3];
    Sun(toward, colour);
    DWORD sky = 0;
    Read(reinterpret_cast<const void*>(uintptr_t(0x00fa26a4)), &sky, 4);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"sky-state\",\"frame\":%ld,\"hour\":%.3f,\"target\":%.3f,\"blend\":%.3f,\"alignment\":%.3f,"
        "\"sun_sprite\":[%.0f,%.0f,%.0f],\"sun_alpha\":%.0f,\"glare\":%.0f,\"fog\":[%.1f,%.1f],\"sky_colour\":\"%08lx\","
        "\"light_toward\":[%.3f,%.3f,%.3f],\"light_colour\":[%.3f,%.3f,%.3f],\"draws\":{\"dome\":%ld,\"sun\":%ld,\"moon\":%ld,\"glare\":%ld,\"depth_quad\":%ld},\"mist\":%ld,\"mist_vb\":%ld,\"mist_vb_states\":[%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu],\"sky_after_ui\":%ld,\"sky_after_ui_dropped\":%ld,\"own_light_sets\":%ld,\"c39264\":\"%08lx\",\"clouds\":[%lu,%lu,%lu,\"%08lx\"]",
        frame, Hour(), ReadFloat(0x00bf3384, -1.f), Blend(), ReadFloat(0x00fa2758, -1.f),
        ReadFloat(0x00fa2710, 0.f), ReadFloat(0x00fa2714, 0.f), ReadFloat(0x00fa2718, 0.f), ReadFloat(0x00c395a8, -1.f), ReadFloat(0x00fa2778, -1.f),
        ReadFloat(0x00c37220, 0.f), ReadFloat(0x00c37224, 0.f), sky,
        toward[0], toward[1], toward[2], colour[0], colour[1], colour[2],
        counts[Dome], counts[SunObject], counts[Moon], counts[Glare], counts[DepthQuad], mistDraws, cloudVbDraws, cloudVbStates[0], cloudVbStates[1], cloudVbStates[2], cloudVbStates[3], cloudVbStates[4], cloudVbStates[5], cloudVbStates[6], cloudVbStates[7], ui_order::skyAfter, ui_order::dropped, ownLightSets, [] { DWORD v = 0; Read(reinterpret_cast<const void*>(uintptr_t(0x00c39264)), &v, 4); return v; }(),
        // the game's cloud settings: Clouds [0xC381F0], CloudShadows [0xC381F4] (per detail level), weather clouds [0xD1A278], cover [0xBF3398]
        [] { DWORD v = 0; Read(reinterpret_cast<const void*>(uintptr_t(0x00c381f0)), &v, 4); return v; }(), [] { DWORD v = 0; Read(reinterpret_cast<const void*>(uintptr_t(0x00c381f4)), &v, 4); return v; }(),
        [] { DWORD v = 0; Read(reinterpret_cast<const void*>(uintptr_t(0x00d1a278)), &v, 4); return v; }(), [] { DWORD v = 0; Read(reinterpret_cast<const void*>(uintptr_t(0x00bf3398)), &v, 4); return v; }());
    LogGameLight(LogFile);
    {   // the weather's snow depth grid (see page_snow): largest depth and grid points above 0
        DWORD weather = 0; SIZE_T done = 0;
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00fa2918)), &weather, 4, &done);
        static float grid[128 * 128];
        float most = 0.f; int covered = 0;
        if (weather && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(weather)), grid, sizeof(grid), &done) && done == sizeof(grid))
            for (const float v : grid) if (std::isfinite(v) && v > 0.f) { ++covered; most = (std::max)(most, v); }
        fprintf(LogFile, ",\"snow\":[%.1f,%d]", most, covered);
    }
    {   // cloud shadow diagnostics (see cloud_shadows): the game's ground patch records [0xFA2920] (stride 0x34),
        // weather cloud 2's position, and the light table [0xEDD90C] at 0x30 / 0x80 / 0xFF
        DWORD rec[13 * 3] = {}, light[3] = {}, clouds = 0; float cloud[3] = {}; SIZE_T done = 0;
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00fa2920)), rec, sizeof(rec), &done);
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00edd90c + 4 * 0x30)), &light[0], 4, &done);
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00edd90c + 4 * 0x80)), &light[1], 4, &done);
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00edd90c + 4 * 0xff)), &light[2], 4, &done);
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(0x00d1a270)), &clouds, 4, &done);
        if (clouds) ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(clouds + 2 * 0x14)), cloud, 12, &done);
        fprintf(LogFile, ",\"cloud2\":[%.0f,%.0f,%.0f],\"light_table\":[\"%08lx\",\"%08lx\",\"%08lx\"],\"patches\":[", cloud[0], cloud[1], cloud[2], light[0], light[1], light[2]);
        for (int i = 0; i < 3; ++i) {
            const DWORD* r = rec + 13 * i; float p[3]; memcpy(p, r, 12);
            fprintf(LogFile, "%s[%.0f,%.0f,%.0f,\"%08lx\",%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld]", i ? "," : "", p[0], p[1], p[2], r[3], long(r[4]), long(r[5]), long(r[6]), long(r[9]), long(r[10]), long(r[11]), long(r[12]), long(r[7]));
        }
        fprintf(LogFile, "]");
    }
    // [sky] deband: smoothed copies made, rows redone, draws that used one, CPU time
    fprintf(LogFile, ",\"deband\":[%d,%ld,%ld,%ld,%.2f,%zu]", DebandNow(), debandBuilds, debandRowsDone, debandUses, debandMs, debandCache.size());
    hires::Log(LogFile);
    moon::Log(LogFile);
    fprintf(LogFile, "}\n");
    LogPalette(LogFile);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
static void Configure(const wchar_t* configuration) {
    auto readFloat = [&](const wchar_t* key, float& value, float lo, float hi) {
        wchar_t text[32] = {};
        GetPrivateProfileStringW(L"sky", key, L"", text, 32, configuration);
        if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v) && v >= lo && v <= hi) value = v; }
    };
    readFloat(L"hour", forceHour, -1.f, 24.f);
    driveSun = GetPrivateProfileIntW(L"sky", L"sun", 0, configuration) != 0;
    markSky = GetPrivateProfileIntW(L"sky", L"mark", 0, configuration) != 0;
    dropGlare = GetPrivateProfileIntW(L"sky", L"glare", 1, configuration) == 0;
    dropDepthQuad = GetPrivateProfileIntW(L"sky", L"depth_quad", 1, configuration) == 0;
    cloudMark = GetPrivateProfileIntW(L"sky", L"cloud_mark", 0, configuration) != 0;
    cloudVbSky = int(GetPrivateProfileIntW(L"sky", L"cloud_vb_sky", 0, configuration));
    { wchar_t t[32] = {}; GetPrivateProfileStringW(L"sky", L"cloud_vb_hue", L"0.3", t, 32, configuration); cloudVbHue = float(_wtof(t)); }
    readFloat(L"cloud_vb_day", cloudVbDay, 0.f, 4.f);
    readFloat(L"cloud_vb_dusk", cloudVbDusk, 0.f, 4.f);
    {   // [sky] cloud_vb_sky_at=F-T:M,... (diagnostic)
        wchar_t t[512] = {}; GetPrivateProfileStringW(L"sky", L"cloud_vb_sky_at", L"", t, 512, configuration);
        cloudVbCount = 0;
        for (wchar_t* q = t; *q && cloudVbCount < 16;) {
            wchar_t* e = nullptr; const long a = wcstol(q, &e, 10); if (e == q || *e != L'-') break;
            const long b = wcstol(e + 1, &e, 10); if (*e != L':') break;
            const long v = wcstol(e + 1, &e, 10);
            cloudVbFrom[cloudVbCount] = a; cloudVbTo[cloudVbCount] = b; cloudVbValue[cloudVbCount] = int(v); ++cloudVbCount;
            while (*e == L',' || *e == L' ') ++e;
            q = e;
        }
    }
    cloudBlend = int(GetPrivateProfileIntW(L"sky", L"cloud_blend", 0, configuration));
    domeOpaque = GetPrivateProfileIntW(L"sky", L"dome_opaque", 0, configuration) != 0;
    readFloat(L"sun_peak", sunPeak, 5.f, 90.f);
    readFloat(L"min_elevation", minElevation, 0.f, 60.f);
    gameLight = GetPrivateProfileIntW(L"sky", L"game_light", 0, configuration) != 0;
    readFloat(L"game_light_strength", gameLightStrength, 0.f, 4.f);
    readFloat(L"night_colour_power", nightColourPower, .1f, 16.f);
    gameLightSky = GetPrivateProfileIntW(L"sky", L"game_light_sky", 0, configuration) != 0;
    alignAtmosphere = GetPrivateProfileIntW(L"sky", L"align_atmosphere", 0, configuration) != 0;
    readFloat(L"evil_sun", evilSun, .15f, 1.f);
    readFloat(L"evil_sky", evilSky, .2f, 1.f);
    readFloat(L"evil_cloud", evilCloud, .1f, 1.f);
    readFloat(L"evil_cloud_hue", evilCloudHue, 0.f, 1.f);
    readFloat(L"good_sun", goodSun, .8f, 1.5f);
    readFloat(L"evil_dusk_sun", evilDuskSun, .2f, 1.2f);
    readFloat(L"evil_dusk_sky", evilDuskSky, .2f, 1.2f);
    readFloat(L"evil_night_sky", evilNightSky, .3f, 1.2f);
    readFloat(L"good_night_aurora", goodNightAurora, .8f, 2.0f);
    readFloat(L"force_align", forceAlign, -1.f, 2.f);
    holdAlignFrom = LONG(GetPrivateProfileIntW(L"sky", L"hold_align_from", 0, configuration));
    holdAlignFrames = LONG(GetPrivateProfileIntW(L"sky", L"hold_align_frames", 0, configuration));
    {
        wchar_t text[256] = {};
        GetPrivateProfileStringW(L"sky", L"hold_aligns", L"", text, 256, configuration);
        holdAlignCount = 0;
        for (wchar_t* p = text; *p && holdAlignCount < 16;) {
            wchar_t* end = nullptr;
            const float v = float(wcstod(p, &end));
            if (end == p) { ++p; continue; }
            if (std::isfinite(v) && v >= 0.f && v <= 2.f) holdAligns[holdAlignCount++] = v;
            p = end;
        }
    }
    ownLight = (std::max)(0, (std::min)(7, int(GetPrivateProfileIntW(L"sky", L"own_light", 0, configuration))));
    stateLight = GetPrivateProfileIntW(L"sky", L"state_light", 0, configuration) != 0;
    readFloat(L"day_level", dayLevel, 0.f, 10.f);
    readFloat(L"dusk_level", duskLevel, 0.f, 10.f);
    readFloat(L"dusk_sky", duskSky, 0.f, 1.f);
    readFloat(L"night_sky", nightSky, 0.f, 1.f);
    readFloat(L"night_level", nightLevel, 0.f, 10.f);
    dropObjectLights = GetPrivateProfileIntW(L"sky", L"object_lights", 1, configuration) == 0;
    objectLightsNegative = GetPrivateProfileIntW(L"sky", L"object_lights_negative", 0, configuration) != 0;
    cloudTint = GetPrivateProfileIntW(L"sky", L"cloud_tint", 0, configuration) != 0;
    readFloat(L"cloud_dusk", cloudDusk, 0.f, 4.f);
    readFloat(L"cloud_night", cloudNight, 0.f, 4.f);
    readFloat(L"cloud_day", cloudDay, 0.f, 4.f);
    cloudSky = GetPrivateProfileIntW(L"sky", L"cloud_sky", 0, configuration) != 0;
    cloudSkyBlend = GetPrivateProfileIntW(L"sky", L"cloud_sky_blend", 0, configuration) == 1 ? 1 : 0;
    readFloat(L"cloud_sky_day", cloudSkyDay, -1.f, 4.f);
    {
        wchar_t text[512] = {};
        GetPrivateProfileStringW(L"sky", L"cloud_sky_blend_alt", L"", text, 512, configuration);
        cloudSkyAltCount = 0;
        for (wchar_t* q = text; *q && cloudSkyAltCount < 16;) {
            wchar_t* end = nullptr; const long m = wcstol(q, &end, 10);
            if (end == q) break;
            float day = -1.f;
            if (*end == L':') { day = float(wcstod(end + 1, &end)); if (!std::isfinite(day) || day < 0.f || day > 4.f) day = -1.f; }
            if (*end != L'@') break;
            const long a = wcstol(end + 1, &end, 10);
            if (*end != L'-') break;
            const long b = wcstol(end + 1, &end, 10);
            cloudSkyAltMode[cloudSkyAltCount] = m == 1 ? 1 : 0; cloudSkyAltDay[cloudSkyAltCount] = day;
            cloudSkyAltFrom[cloudSkyAltCount] = a; cloudSkyAltTo[cloudSkyAltCount++] = b;
            q = end; while (*q == L',' || *q == L' ') ++q;
        }
    }
    deband = GetPrivateProfileIntW(L"sky", L"deband", 0, configuration) == 1 ? 1 : 0;
    hires::Configure(configuration);
    moon::Configure(configuration);
    debandRadius = (std::max)(1, (std::min)(8, int(GetPrivateProfileIntW(L"sky", L"deband_radius", 4, configuration))));
    readFloat(L"deband_threshold", debandThreshold, 0.f, 8.f);
    debandDump = GetPrivateProfileIntW(L"sky", L"deband_dump", 0, configuration) != 0 ? 1 : 0;
    {
        wchar_t text[256] = {};
        GetPrivateProfileStringW(L"sky", L"deband_alt", L"", text, 256, configuration);
        debandAltCount = 0;
        for (wchar_t* q = text; *q && debandAltCount < 8;) {
            wchar_t* end = nullptr; const long m = wcstol(q, &end, 10);
            if (end == q || *end != L'@') break;
            const long a = wcstol(end + 1, &end, 10);
            if (*end != L'-') break;
            const long b = wcstol(end + 1, &end, 10);
            debandAltMode[debandAltCount] = m == 1 ? 1 : 0; debandAltFrom[debandAltCount] = a; debandAltTo[debandAltCount++] = b;
            q = end; while (*q == L',' || *q == L' ') ++q;
        }
    }
    ui_order::dropAfter = GetPrivateProfileIntW(L"sky", L"after_ui", 0, configuration) != 0;
    {
        wchar_t text[128] = {};
        GetPrivateProfileStringW(L"sky", L"mist_drop", L"", text, 128, configuration);
        mistDropCount = 0;
        for (wchar_t* q = text; *q && mistDropCount < 4;) {
            wchar_t* end = nullptr; const long a = wcstol(q, &end, 10);
            if (end == q || *end != L'-') break;
            const long b = wcstol(end + 1, &end, 10);
            mistDropFrom[mistDropCount] = a; mistDropTo[mistDropCount++] = b;
            q = end; while (*q == L',' || *q == L' ') ++q;
        }
    }
    groundMist = (std::max)(0, (std::min)(3, int(GetPrivateProfileIntW(L"sky", L"ground_mist", 0, configuration))));
    groundMistVb = (std::max)(0, (std::min)(3, int(GetPrivateProfileIntW(L"sky", L"ground_mist_vb", 0, configuration))));
    {
        wchar_t text[512] = {};
        GetPrivateProfileStringW(L"sky", L"ground_mist_vb_alt", L"", text, 512, configuration);
        groundVbAltCount = 0;
        for (wchar_t* q = text; *q && groundVbAltCount < 16;) {
            wchar_t* end = nullptr; const long m = wcstol(q, &end, 10);
            if (end == q || *end != L'@') break;
            const long a = wcstol(end + 1, &end, 10);
            if (*end != L'-') break;
            const long b = wcstol(end + 1, &end, 10);
            groundVbAltMode[groundVbAltCount] = int(m); groundVbAltFrom[groundVbAltCount] = a; groundVbAltTo[groundVbAltCount++] = b;
            q = end; while (*q == L',' || *q == L' ') ++q;
        }
    }
    {
        wchar_t text[1024] = {};
        GetPrivateProfileStringW(L"sky", L"ground_mist_alt", L"", text, 1024, configuration);
        groundAltCount = 0;
        for (wchar_t* q = text; *q && groundAltCount < 32;) {
            wchar_t* end = nullptr; const long m = wcstol(q, &end, 10);
            if (end == q || *end != L'@') break;
            const long a = wcstol(end + 1, &end, 10);
            if (*end != L'-') break;
            const long b = wcstol(end + 1, &end, 10);
            groundAltMode[groundAltCount] = int(m); groundAltFrom[groundAltCount] = a; groundAltTo[groundAltCount++] = b;
            q = end; while (*q == L',' || *q == L' ') ++q;
        }
    }
    {
        pageSnow = GetPrivateProfileIntW(L"weather", L"page_snow", 1, configuration) != 0 ? 1 : 0;
        wchar_t text[512] = {};
        GetPrivateProfileStringW(L"weather", L"page_snow_alt", L"", text, 512, configuration);
        snowAltCount = 0;
        for (wchar_t* q = text; *q && snowAltCount < 16;) {
            wchar_t* end = nullptr; const long v = wcstol(q, &end, 10);
            if (end == q || *end != L'@') break;
            const long a = wcstol(end + 1, &end, 10);
            if (*end != L'-') break;
            const long b = wcstol(end + 1, &end, 10);
            snowAltValue[snowAltCount] = v != 0 ? 1 : 0; snowAltFrom[snowAltCount] = a; snowAltTo[snowAltCount++] = b;
            q = end; while (*q == L',' || *q == L' ') ++q;
        }
        cloudShadows = GetPrivateProfileIntW(L"weather", L"cloud_shadows", 1, configuration) != 0 ? 1 : 0;
        wchar_t calt[512] = {};
        GetPrivateProfileStringW(L"weather", L"cloud_shadows_alt", L"", calt, 512, configuration);
        cloudAltCount = 0;
        for (wchar_t* q = calt; *q && cloudAltCount < 16;) {
            wchar_t* end = nullptr; const long v = wcstol(q, &end, 10);
            if (end == q || *end != L'@') break;
            const long a = wcstol(end + 1, &end, 10);
            if (*end != L'-') break;
            const long b = wcstol(end + 1, &end, 10);
            cloudAltValue[cloudAltCount] = v != 0 ? 1 : 0; cloudAltFrom[cloudAltCount] = a; cloudAltTo[cloudAltCount++] = b;
            q = end; while (*q == L',' || *q == L' ') ++q;
        }
        wchar_t cover[64] = {};
        GetPrivateProfileStringW(L"weather", L"cloud_over", L"", cover, 64, configuration);
        cloudOverOn = cover[0] && swscanf_s(cover, L"%f,%f", &cloudOver[0], &cloudOver[1]) == 2 && std::isfinite(cloudOver[0]) && std::isfinite(cloudOver[1]);
        pageShadowLog = GetPrivateProfileIntW(L"weather", L"page_shadow_log", 0, configuration) != 0;
        wchar_t frames[128] = {};
        GetPrivateProfileStringW(L"weather", L"page_rebuild_at", L"", frames, 128, configuration);
        rebuildCount = 0;
        for (wchar_t* q = frames; *q && rebuildCount < 8;) {
            wchar_t* end = nullptr; const long v = wcstol(q, &end, 10);
            if (end == q) break;
            rebuildAt[rebuildCount++] = v;
            q = end; while (*q == L',' || *q == L' ') ++q;
        }
        wchar_t over[96] = {};
        GetPrivateProfileStringW(L"weather", L"snow_over", L"", over, 96, configuration);
        snowOverOn = over[0] && swscanf_s(over, L"%f,%f,%f,%f", &snowOver[0], &snowOver[1], &snowOver[2], &snowOver[3]) == 4 &&
            std::isfinite(snowOver[0]) && std::isfinite(snowOver[1]) && snowOver[2] > 0.f && std::isfinite(snowOver[3]);
    }
    readFloat(L"moon_azimuth", moonAzimuth, -360.f, 360.f);
    readFloat(L"moon_elevation", moonElevation, 1.f, 90.f);
    // At most 40: the fire lights take slots fireSlot..fireSlot+39; the temple's glow lights start at fireSlot+40 (24 Nov 2026: was 32).
    fireLights = (std::max)(0, (std::min)(40, int(GetPrivateProfileIntW(L"sky", L"fire_lights", 0, configuration))));
    fireSlot = (std::max)(1, (std::min)(64, int(GetPrivateProfileIntW(L"sky", L"fire_slot", 8, configuration))));
    readFloat(L"fire_range", fireRange, 1.f, 1000.f);
    readFloat(L"fire_merge", fireMerge, 0.f, 100.f);
    readFloat(L"fire_lift", fireLift, -50.f, 50.f);
    readFloat(L"fire_flicker", fireFlicker, 0.f, .9f);
    fireLog = GetPrivateProfileIntW(L"sky", L"fire_log", 0, configuration) != 0;
    readFloat(L"fire_warm", fireWarm, 0.f, 4.f);
    readFloat(L"fire_min_dist", fireMinDist, 0.f, 100.f);
    {
        wchar_t t[256] = {};
        GetPrivateProfileStringW(L"sky", L"fire_skip_class", L"", t, 256, configuration);
        for (int k = 0; k < 255; ++k) { fireSkipClass[k] = char(t[k] < 128 ? t[k] : '?'); if (!t[k]) break; }
        fireSkipClass[255] = 0;
    }
    auto readColour = [&](const wchar_t* key, float* out) {
        wchar_t text[64] = {};
        GetPrivateProfileStringW(L"sky", key, L"", text, 64, configuration);
        float v[3];
        if (text[0] && swscanf_s(text, L"%f,%f,%f", &v[0], &v[1], &v[2]) == 3)
            for (int k = 0; k < 3; ++k) if (std::isfinite(v[k]) && v[k] >= 0.f && v[k] <= 4.f) out[k] = v[k];
    };
    readColour(L"dusk_colour", duskColour);   // sun colour at dusk, R,G,B
    readColour(L"night_colour", nightColour); // moon colour
    readColour(L"dusk_fill", duskFill);       // dome (sky light) factor at dusk and night
    readColour(L"fire_colour", fireColour);   // fire light colour (times brightness)
    statsEvery = LONG(GetPrivateProfileIntW(L"sky", L"log_every", 600, configuration));
    sweepFrom = LONG(GetPrivateProfileIntW(L"sky", L"sweep_from", 0, configuration));
    sweepTo = LONG(GetPrivateProfileIntW(L"sky", L"sweep_to", 0, configuration));
    holdFrom = LONG(GetPrivateProfileIntW(L"sky", L"hold_from", 0, configuration));
    holdFrames = LONG(GetPrivateProfileIntW(L"sky", L"hold_frames", 0, configuration));
    {
        wchar_t text[256] = {};
        GetPrivateProfileStringW(L"sky", L"hold_hours", L"", text, 256, configuration);
        holdCount = 0;
        for (wchar_t* p = text; *p && holdCount < 16;) {
            wchar_t* end = nullptr;
            const float v = float(wcstod(p, &end));
            if (end == p) { ++p; continue; }
            if (std::isfinite(v) && v >= 0.f && v <= 24.f) holdHours[holdCount++] = v;
            p = end;
        }
        wchar_t levels[128] = {};
        GetPrivateProfileStringW(L"sky", L"hold_night_levels", L"", levels, 128, configuration);
        holdNightCount = 0;
        for (wchar_t* p = levels; *p && holdNightCount < 16;) {
            wchar_t* end = nullptr;
            const float v = float(wcstod(p, &end));
            if (end == p) { ++p; continue; }
            if (std::isfinite(v) && v >= 0.f && v <= 10.f) holdNight[holdNightCount++] = v;
            p = end;
        }
    }
}
} // namespace sky_time

// Frame time over windows ([perf] from=F frames=N repeat=R gap=G): R periods
// from bridge frame F, each G frames to settle then N measured frames, logged
// as frame-time events. With [perf] phases=1 the period index also switches
// the bridge's geometry (PerfPhase: 0 as configured, 1 seabed mesh off,
// 2 terrain mesh off; back to as configured after the last period), so one
// launch measures all three. Measured between successive BeginScene calls in
// the game process: the Remix bridge client waits for the renderer's present,
// so this follows the rendered frame rate (with vsync it is capped at the
// display rate; Capture runs for timing set rtx.enableVsync = 0).
static void PerfPhase(int phase);   // RenderBridge.cpp, after the geometry namespaces
namespace perf {
static LONG from = 0, frames = 0, repeat = 1, gap = 0;
static bool phases = false;
static int phaseList[8] = {0, 1, 2, 3, 4, 5, 6, 7};   // [perf] phase_list=a,b,c: the phase of each window (default 0, 1, 2, ...)
static LARGE_INTEGER frequency = {}, last = {};
static std::vector<double> times;
static void Tick(LONG frame) {
    if (frames <= 0 || frame < from) return;
    const LONG period = frames + gap, k = (frame - from) / period, within = (frame - from) % period;
    if (k > repeat) return;
    if (k == repeat) { if (within == 0 && phases) PerfPhase(-1); return; }
    if (within == 0 && phases) PerfPhase(k < 8 ? phaseList[k] : int(k));
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    if (!frequency.QuadPart) QueryPerformanceFrequency(&frequency);
    if (within == gap) perf_sections::Reset();
    if (within > gap && last.QuadPart) times.push_back(double(now.QuadPart - last.QuadPart) * 1000.0 / double(frequency.QuadPart));
    last = now;
    if (within != period - 1 || times.empty()) return;
    std::vector<double> sorted = times;
    std::sort(sorted.begin(), sorted.end());
    double sum = 0; for (double t : sorted) sum += t;
    const size_t n = sorted.size(), worst = (std::max)(size_t(1), n / 100);
    double worstSum = 0; for (size_t i = n - worst; i < n; ++i) worstSum += sorted[i];
    const double avg = sum / double(n), low = worstSum / double(worst);
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"frame-time\",\"period\":%ld,\"phase\":%ld,\"to_frame\":%ld,\"frames\":%zu,\"avg_ms\":%.3f,\"avg_fps\":%.2f,\"p50_ms\":%.3f,\"p99_ms\":%.3f,"
            "\"low1_ms\":%.3f,\"low1_fps\":%.2f,\"min_ms\":%.3f,\"max_ms\":%.3f}\n",
            k, phases ? LONG(k < 8 ? phaseList[k] : k) : 0L, frame, n, avg, 1000.0 / avg, sorted[n / 2], sorted[(std::min)(n - 1, size_t(double(n) * .99))], low, 1000.0 / low, sorted[0], sorted[n - 1]);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
    perf_sections::Report(k, n, avg);
    times.clear();
}
static void Configure(const wchar_t* configuration) {
    from = LONG(GetPrivateProfileIntW(L"perf", L"from", 0, configuration));
    frames = LONG(GetPrivateProfileIntW(L"perf", L"frames", 0, configuration));
    repeat = (std::max)(1L, LONG(GetPrivateProfileIntW(L"perf", L"repeat", 1, configuration)));
    gap = LONG(GetPrivateProfileIntW(L"perf", L"gap", 0, configuration));
    phases = GetPrivateProfileIntW(L"perf", L"phases", 0, configuration) != 0;
    wchar_t list[64] = {};
    GetPrivateProfileStringW(L"perf", L"phase_list", L"", list, 64, configuration);
    int n = 0;
    for (wchar_t* q = list; *q && n < 8;) { wchar_t* end = nullptr; const long v = wcstol(q, &end, 10); if (end == q) { ++q; continue; } phaseList[n++] = int(v); q = end; }
}
} // namespace perf
