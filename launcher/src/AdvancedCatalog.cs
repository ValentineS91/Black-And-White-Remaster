namespace ReturnToEden
{
    // Only data from this list can become a launcher override. The first
    // choice is always the launcher default, including on older installs.
    internal static class AdvancedCatalog
    {
        static GraphicsOption Amount(string group, string name, string key, string text,
            string low, string normal, string high)
        {
            return new GraphicsOption(group, name, key, text,
                "Preset (" + normal + ")|" + low + "|" + normal + "|" + high,
                "|" + low + "|" + normal + "|" + high);
        }

        internal static GraphicsOption[] Create()
        {
            const string display = "Display & latency", rays = "Ray tracing", textures = "Textures",
                effects = "Lens effects", light = "Exposure & bloom";
            return new[] {
                new GraphicsOption(display, "Upscaler", "upscalerType",
                    "Auto uses DLSS on NVIDIA RTX GPUs and automatically falls back to Intel XeSS or TAAU on Intel Arc and AMD Radeon RT GPUs.",
                    "Auto (DLSS / XeSS)|DLSS (NVIDIA)|XeSS (Intel / AMD / NVIDIA)|TAAU (Universal)|NIS (Spatial)|Native (Off)",
                    "|1|4|3|2|0")
                    .Warn("0", "Native resolution without upscaling significantly increases GPU load."),
                new GraphicsOption(display, "Frame generation", "dlfg.enable",
                    "DLSS inserts one frame between rendered frames. Requires a compatible GPU and GPU scheduling. Forces Reflex on and V-Sync off. Try Off for ghosting.",
                    "2× if supported|Off", "True|False"),
                new GraphicsOption(display, "Ray Reconstruction", "enableRayReconstruction",
                    "Reconstructs ray-traced lighting with DLSS. Leave this on for steadier shadows, water and fine terrain.",
                    "On|Off", "True|False")
                    .Warn("False", "Shadows and water can fizz visibly in motion. Try a faster DLSS mode before turning this off."),
                new GraphicsOption("Performance overlay", "FPS counter", "bwFrameCounter",
                    "Shows the frame rate and frame time in the top left corner. The counter includes generated frames when active. Turn frame generation off to check base performance.",
                    "Off|On", "0|fps")
                    .ViaEnvironment("DXVK_HUD"),
                new GraphicsOption(display, "Reconstruction model", "rayreconstruction.model",
                    "Transformer favours detail and stability. CNN is an alternative for slower GPUs.", "Transformer|CNN", "1|0")
                    .Requires("enableRayReconstruction")
                    .Warn("0", "Fine detail and reflections can be less stable with CNN."),
                new GraphicsOption(display, "NVIDIA Reflex", "reflexMode",
                    "Reduces render queue latency. Boost also keeps GPU clocks high. Off only applies with frame generation off.",
                    "On|On + Boost|Off", "1|2|0")
                    .Warn("2", "Boost can increase power draw and fan noise.")
                    .Warn("0", "Turning Reflex off can make camera and hand movement feel less responsive."),
                new GraphicsOption(display, "Vertical sync", "enableVsync",
                    "V-Sync matches presentation to display refresh to reduce tearing.", "Preset|On|Off", "|1|0")
                    .Warn("1", "Waiting for refresh can add input lag or uneven frame pacing.")
                    .Warn("0", "Horizontal tearing may be visible when panning."),
                new GraphicsOption(display, "Frame rate limit", "bwFrameLimit",
                    "Caps rendered FPS when set. Uncapped by default for Enhanced sessions. Driver limits can still apply.",
                    "Uncapped|30 FPS|40 FPS|45 FPS|50 FPS|60 FPS|72 FPS|75 FPS|90 FPS|100 FPS|120 FPS|144 FPS|165 FPS|240 FPS",
                    "|30|40|45|50|60|72|75|90|100|120|144|165|240")
                    .ViaEnvironment("DXVK_FRAME_RATE")
                    .Warn("30|40|45|50", "Low caps reduce responsiveness. A cap that does not divide your refresh rate can cause judder."),
                new GraphicsOption(display, "Generated frame pacing", "dlfg.enablePresentMetering",
                    "Hardware metering spaces generated frames on the GPU, falling back to CPU timing if unavailable.",
                    "Preset|Hardware preferred|CPU", "|True|False")
                    .Requires("dlfg.enable")
                    .Warn("False", "CPU timing can make motion uneven, especially during busy scenes."),
                new GraphicsOption("Performance overlay", "FPS counter size", "bwCounterSize",
                    "Scale of the top left overlay. Use Large for a 4K screen.",
                    "Medium (150%)|Small (100%)|Large (200%)", "scale=1.5|scale=1|scale=2")
                    .ViaEnvironment("DXVK_HUD").Requires("bwFrameCounter"),
                new GraphicsOption("Performance overlay", "Frame time graph", "bwFrameGraph",
                    "Adds a graph of frame times under the counter to help spot hitches.", "Off|On", "0|frametimes")
                    .ViaEnvironment("DXVK_HUD").Requires("bwFrameCounter"),
                new GraphicsOption("Performance overlay", "GPU load", "bwGpuLoad",
                    "Adds estimated GPU load below the FPS counter.", "Off|On", "0|gpuload")
                    .ViaEnvironment("DXVK_HUD").Requires("bwFrameCounter"),
                new GraphicsOption("Performance overlay", "Memory statistics", "bwMemoryHud",
                    "Adds renderer memory allocations to the overlay. Includes GPU memory and host memory.", "Off|On", "0|memory")
                    .ViaEnvironment("DXVK_HUD").Requires("bwFrameCounter"),
                new GraphicsOption(rays, "Lite RT lighting", "bwLiteRt",
                    "Replaces multi-bounce path tracing with direct RT shadows, live sky/interior fill, short-range contact AO, and 1-bounce water reflections for much higher FPS.",
                    "Preset|Lite RT (AO + Water Reflections)|Ultra-Lite (Sky Fill Only)|Off (Full Path Tracing)",
                    "|1|2|0")
                    .Warn("2", "Ultra-Lite removes contact AO and real-time water reflections in favour of maximum frame rate."),
                new GraphicsOption(rays, "Indirect light bounces", "pathMaxBounces",
                    "Limits how many surfaces light can bounce off. Ultra uses four, other presets use two.",
                    "Preset|2|3|4|5|6", "|2|3|4|5|6")
                    .Requires("enableSecondaryBounces")
                    .Warn("3|4|5|6", "More bounces increase GPU time, especially around reflective water and indoors."),
                new GraphicsOption(rays, "Indirect lighting", "enableSecondaryBounces",
                    "Lights objects with light bouncing off other surfaces.")
                    .Warn("False", "Removing bounced light can leave buildings and shaded ground very dark."),
                new GraphicsOption(rays, "Mirror reflections", "enablePSRR",
                    "Traces a replacement surface behind mirror-like reflections.")
                    .Warn("False", "Smooth reflections can lose detail or become noisier."),
                new GraphicsOption(rays, "Clear refraction", "enablePSTR",
                    "Improves the view through transmissive surfaces.")
                    .Warn("False", "Glass and other clear surfaces may look cloudy or unstable."),
                new GraphicsOption(rays, "Translucent shadows", "enableDirectTranslucentShadows",
                    "Casts coloured shadows from translucent materials in direct light.")
                    .Warn("True", "Adds ray work and can tint shadows below water or glass."),
                new GraphicsOption(rays, "Blended shadows", "enableDirectAlphaBlendShadows",
                    "Casts direct shadows from semi-transparent textures.")
                    .Warn("True", "Extra shadow tests cost GPU time and can darken sprites and foliage."),
                new GraphicsOption(rays, "Indirect glass shadows", "enableIndirectTranslucentShadows",
                    "Traces coloured shadows through translucent surfaces in bounced light.")
                    .Requires("enableSecondaryBounces")
                    .Warn("True", "Extra tracing can slow scenes with water or glass."),
                new GraphicsOption(rays, "Indirect blended shadows", "enableIndirectAlphaBlendShadows",
                    "Includes partially transparent surfaces when tracing shadows in bounced light.")
                    .Requires("enableSecondaryBounces")
                    .Warn("False", "Indirect lighting may leak through partly transparent surfaces."),
                new GraphicsOption(textures, "Texture budget", "texturemanager.budgetPercentageOfAvailableVram",
                    "Share of available VRAM for streamed textures. The remaster requests 65%. Leave room for lighting and DLSS.",
                    "Preset|50%|55%|60%|65%|70%", "|50|55|60|65|70")
                    .Warn("50|55|60", "Textures may stay blurry or pop into detail during camera moves.")
                    .Warn("70", "Less room for render targets can cause stutter or allocation failures."),
                new GraphicsOption(textures, "Terrain texture range", "bwTerrainTextureRange",
                    "How far the bridge keeps detailed terrain. Extended reduces visible transitions on hills.",
                    "Extended|Original|Very far", "1400|0|1600")
                    .ViaEnvironment("BW_TERRAIN_TEXTURE_RANGE")
                    .Warn("0", "The original range makes terrain pop-in more noticeable.")
                    .Warn("1600", "Very far can increase memory use and streaming work."),
                new GraphicsOption(textures, "Anisotropic filtering", "useAnisotropicFiltering",
                    "Keeps textures clear at grazing angles, especially when looking along a slope.")
                    .Warn("False", "Roads, fields and distant slopes can look blurry."),
                new GraphicsOption(textures, "Anisotropy samples", "maxAnisotropySamples",
                    "Upper limit on samples used by the texture filter at shallow viewing angles.",
                    "Preset|2×|4×|8×|16×", "|2|4|8|16")
                    .Requires("useAnisotropicFiltering")
                    .Warn("2|4", "Low sample counts soften angled surfaces.")
                    .Warn("16", "Additional filtering can reduce frame rate on bandwidth-limited GPUs."),
                new GraphicsOption(textures, "DLSS texture bias", "upscalingMipBias",
                    "Mip bias while upscaling. Negative values request finer texture levels. Positive values favour smoother surfaces.",
                    "Preset|−1|−0.5|0|+0.5|+1", "|-1|-0.5|0|0.5|1")
                    .Warn("-1|-0.5", "Sharper levels can shimmer in motion and increase texture pressure.")
                    .Warn("0.5|1", "Fine markings and terrain will look softer."),
                new GraphicsOption(textures, "Decal blending", "enableDecalMaterialBlending",
                    "Blends decal materials with surfaces underneath them.")
                    .Warn("False", "Decals can look pasted on or lose their underlying surface detail."),
                new GraphicsOption(effects, "Post-processing", "postfx.enable",
                    "Master switch for motion blur, chromatic aberration and vignette. High and Ultra default to On. Bloom is separate.")
                    .Warn("True", "Extra effects use GPU time and can soften the image."),
                new GraphicsOption(effects, "Motion blur", "postfx.enableMotionBlur",
                    "Smears motion along the direction of travel. Off in the remaster by default.")
                    .Requires("postfx.enable")
                    .Warn("True", "Fast camera moves can obscure villagers and fine detail."),
                new GraphicsOption(effects, "Motion blur samples", "postfx.motionBlurSampleCount",
                    "Samples taken along a moving pixel's path.", "Preset|2|4|8|12|16", "|2|4|8|12|16")
                    .Requires("postfx.enableMotionBlur", false)
                    .Warn("2", "Low sample counts can show stepping during pans.")
                    .Warn("8|12|16", "High sample counts increase the cost of every blurred frame."),
                new GraphicsOption(effects, "Edge colour separation", "postfx.enableChromaticAberration",
                    "Chromatic aberration shifts colour channels apart near screen edges.")
                    .Requires("postfx.enable")
                    .Warn("True", "Coloured fringes can make fine outlines harder to read."),
                new GraphicsOption(effects, "Vignette", "postfx.enableVignette",
                    "Darkens the outer edges of the picture.").Requires("postfx.enable")
                    .Warn("True", "Corners become darker and may hide detail."),
                new GraphicsOption(light, "Bloom", "bloom.enable",
                    "Adds a halo around very bright objects and miracles.")
                    .Warn("False", "Bright lights and spells lose their glow."),
                new GraphicsOption(light, "Bloom intensity", "bloom.burnIntensity",
                    "Strength of glow around highlights.", "Preset|Soft|Normal|Strong", "|0.5|1|1.5")
                    .Requires("bloom.enable")
                    .Warn("1.5", "Bright spell effects may wash out nearby detail."),
                new GraphicsOption(light, "Local exposure", "localtonemap.exposure",
                    "Overall brightness during local tone mapping.", "Preset|Darker|Standard|Brighter", "|0.8|0.9|1"),
                new GraphicsOption(light, "Local contrast", "localtonemap.boostLocalContrast",
                    "Separates nearby bright and dark areas during tone mapping.")
                    .Warn("True", "Extra contrast can exaggerate noise and bright outlines."),
                new GraphicsOption(light, "Exposure metering", "autoExposure.exposureAverageMode",
                    "Median resists extreme highlights. Mean includes their full contribution.",
                    "Preset|Mean|Median", "|0|1")
                    .Warn("0", "Flashes and bright skies can cause abrupt exposure changes."),
                new GraphicsOption(light, "Centre metering", "autoExposure.exposureCenterMeteringEnabled",
                    "Gives the centre of the screen more weight when adjusting exposure.")
                    .Warn("True", "Exposure can shift noticeably when the camera crosses a dark building."),
                new GraphicsOption(light, "ACES tone mapping", "localtonemap.finalizeWithACES",
                    "Applies a final filmic curve to compress highlights.")
                    .Warn("False", "Highlights and sky colours can clip."),
                new GraphicsOption(light, "Gaussian tone filter", "localtonemap.useGaussian",
                    "Smooths transitions between differently exposed regions.")
                    .Warn("False", "Coarse transitions or halos may become visible."),

                // Reconstruction
                new GraphicsOption("Reconstruction", "Detail enhancement", "rayreconstruction.enableDetailEnhancement",
                    "Keeps normal map detail when reconstructing the image.")
                    .Requires("enableRayReconstruction")
                    .Warn("False", "Textures can look softer in motion."),
                new GraphicsOption("Reconstruction", "Secondary denoising", "rayreconstruction.preprocessSecondarySignal",
                    "Cleans up the secondary signal before Ray Reconstruction, including reflections.")
                    .Requires("enableRayReconstruction")
                    .Warn("False", "Water and glossy surfaces may show more noise."),
                new GraphicsOption("Reconstruction", "Combined specular colour", "rayreconstruction.combineSpecularAlbedo",
                    "Supplies combined primary and secondary reflection colours to the model.")
                    .Requires("enableRayReconstruction")
                    .Warn("False", "Reflections can lose colour or stability."),
                new GraphicsOption("Reconstruction", "Roughness detail", "rayreconstruction.demodulateRoughness",
                    "Preserves differences in surface roughness during reconstruction.")
                    .Requires("enableRayReconstruction")
                    .Warn("False", "Rock, metal and wet patches can lose surface detail."),
                new GraphicsOption("Reconstruction", "Transparency correction", "rayreconstruction.demodulateAttenuation",
                    "Compensates for light lost behind translucent textures.")
                    .Requires("enableRayReconstruction")
                    .Warn("False", "Moving objects seen through transparency may leave trails."),
                new GraphicsOption("Reconstruction", "Reveal smoothing", "rayreconstruction.enableDisocclusionMaskBlur",
                    "Softens the mask where moving objects uncover new pixels.")
                    .Requires("enableRayReconstruction")
                    .Warn("True", "Can reduce flickering but soften moving edges and add GPU work."),
                Amount("Reconstruction", "Reveal smoothing radius", "rayreconstruction.disocclusionMaskBlurRadius",
                    "Radius in pixels around newly revealed surfaces.", "8", "32", "64")
                    .Requires("rayreconstruction.enableDisocclusionMaskBlur", false)
                    .Warn("64", "A wide mask can soften nearby detail."),

                // Lens effects
                Amount("Lens effects", "Blur shutter duration", "postfx.exposureFraction",
                    "Fraction of a frame used for the motion blur trail.", "0.2", "0.4", "0.7")
                    .Requires("postfx.enableMotionBlur", false)
                    .Warn("0.7", "Long trails can obscure movement."),
                Amount("Lens effects", "Maximum blur diameter", "postfx.blurDiameterFraction",
                    "Caps the width of long motion blur streaks.", "0.01", "0.02", "0.04")
                    .Requires("postfx.enableMotionBlur", false)
                    .Warn("0.04", "Wide streaks can obscure the hand during camera moves."),
                Amount("Lens effects", "Blur jitter", "postfx.motionBlurJitterStrength",
                    "Offsets motion samples to break up banding.", "0", "0.6", "1")
                    .Requires("postfx.enableMotionBlur", false)
                    .Warn("1", "Strong jitter can look grainy."),
                new GraphicsOption("Lens effects", "Blur noise sampling", "postfx.enableMotionBlurNoiseSample",
                    "Randomises motion blur samples to reduce visible bands.")
                    .Requires("postfx.enableMotionBlur", false)
                    .Warn("False", "Stepping may become visible on fast movement."),
                new GraphicsOption("Lens effects", "Blur glowing objects", "postfx.enableMotionBlurEmissive",
                    "Applies motion blur to luminous materials.")
                    .Requires("postfx.enableMotionBlur", false)
                    .Warn("True", "Bright lights may leave long trails."),
                Amount("Lens effects", "Colour shift strength", "postfx.chromaticAberrationAmount",
                    "Distance between the colour channels near the screen edge.", "0.005", "0.02", "0.035")
                    .Requires("postfx.enableChromaticAberration")
                    .Warn("0.035", "Stronger fringing can obscure small text and details."),
                Amount("Lens effects", "Vignette darkness", "postfx.vignetteIntensity",
                    "Strength of the darkening towards the corners.", "0.35", "0.8", "1")
                    .Requires("postfx.enableVignette")
                    .Warn("1", "Strong vignettes can hide detail."),
                Amount("Lens effects", "Vignette radius", "postfx.vignetteRadius",
                    "How far from the centre the falloff starts.", "0.6", "0.8", "0.95")
                    .Requires("postfx.enableVignette")
                    .Warn("0.6", "A narrow radius darkens more of the play area."),
                Amount("Lens effects", "Vignette softness", "postfx.vignetteSoftness",
                    "Width of the transition into the darkened edge.", "0.1", "0.2", "0.35")
                    .Requires("postfx.enableVignette")
                    .Warn("0.1", "A short transition can leave a visible ring."),

                // Exposure & bloom
                Amount("Exposure & bloom", "Bloom threshold", "bloom.luminanceThreshold",
                    "Brightness at which surfaces start to glow.", "0.1", "0.25", "0.5")
                    .Requires("bloom.enable")
                    .Warn("0.1", "Low thresholds can make the whole scene look hazy."),
                Amount("Exposure & bloom", "Adaptation speed", "autoExposure.autoExposureSpeed",
                    "How quickly the eye adjusts between bright and dark views.", "2", "5", "9")
                    .Warn("9", "Fast adaptation can make brightness pump during pans."),
                Amount("Exposure & bloom", "Centre weighting", "autoExposure.centerMeteringSize",
                    "Influence of objects in the middle of the picture on exposure.", "0.25", "0.5", "0.75")
                    .Requires("autoExposure.exposureCenterMeteringEnabled", false)
                    .Warn("0.75", "High weighting can cause sudden brightness shifts."),
                Amount("Exposure & bloom", "Shadow lift", "localtonemap.shadows",
                    "Higher values lift dark areas without raising the entire image.", "1", "2", "3")
                    .Warn("3", "Heavy lifting can reveal noise in shaded areas."),
                Amount("Exposure & bloom", "Highlight compression", "localtonemap.highlights",
                    "Higher values darken bright regions such as clouds.", "2", "4", "6")
                    .Warn("2", "Less compression can lose detail in white surfaces."),
                Amount("Exposure & bloom", "Exposure blending", "localtonemap.exposurePreferenceSigma",
                    "Range of exposures blended by the local tone mapper.", "2", "4", "6")
                    .Warn("2", "Narrow blending may exaggerate contrast transitions."),

                // Terrain
                new GraphicsOption("Terrain", "Distant trees", "bwDistantTrees",
                    "Keep distant trees and their shadows visible as you move the camera. Turn off to use the original viewing distance.",
                    "On|Off", "1|0")
                    .ViaEnvironment("BW_DISTANT_TREES")
                    .Warn("0", "Whole groups of trees can appear or disappear at once as the camera moves."),
                new GraphicsOption("Terrain", "Near texture contrast", "bwTerrainNearDetail",
                    "Contrast of nearby grass, soil and sand. For finer terrain shapes, use High terrain detail in Graphics.", "Preset|Soft|Standard|Strong", "|0.25|0.5|0.75")
                    .Warn("0.75", "Fine textures may shimmer as you move."),
                Amount("Terrain", "Near texture fade start", "bwTerrainNearDetailStart",
                    "Distance in world units before the extra texture contrast starts to fade.", "8", "15", "24"),
                Amount("Terrain", "Near texture fade end", "bwTerrainNearDetailEnd",
                    "Distance in world units where the extra texture contrast has faded out.", "30", "40", "60")
                    .Warn("60", "Strong detail at a distance can shimmer."),
                Amount("Terrain", "Terrain contrast", "bwTerrainDetailContrast",
                    "Contrast contributed by terrain materials.", "1", "1.5", "1.85")
                    .Warn("1.85", "High contrast can emphasise tiling and rough edges."),
                Amount("Terrain", "Terrain colour detail", "bwTerrainDetailChroma",
                    "How much colour the detailed materials add to the original landscape.", "0.15", "0.3", "0.5")
                    .Warn("0.5", "Strong tinting can obscure painted markings."),
                Amount("Terrain", "Ground detail", "bwTerrainGroundDetail",
                    "Strength of the ground detail layer.", "1", "1.35", "1.65")
                    .Warn("1.65", "High values can make grass and soil look gritty."),
                Amount("Terrain", "Mid-distance contrast", "bwTerrainMidContrast",
                    "Strength of ground texture contrast at middle distances.", "0.2", "0.35", "0.55")
                    .Warn("0.55", "Distant patterns can shimmer when panning."),
                Amount("Terrain", "Low-angle clarity", "bwTerrainGrazingCrisp",
                    "Sharpness of layered ground textures seen at an angle.", "0.45", "0.75", "1")
                    .Warn("1", "Very sharp surfaces can crawl during camera moves."),
                Amount("Terrain", "Terrain reflectivity", "bwTerrainSpecular",
                    "Reflective component of the ground material.", "0.1", "0.2", "0.35")
                    .Warn("0.35", "Highlights can make dry ground appear wet."),
                Amount("Terrain", "Ground roughness floor", "bwTerrainRoughnessMin",
                    "Minimum roughness on ordinary terrain.", "0.7", "0.85", "0.95")
                    .Warn("0.7", "A lower floor can make soil look polished."),
                Amount("Terrain", "Distant roughness", "bwTerrainFarRoughness",
                    "Softens highlights on distant terrain.", "0.85", "0.95", "1")
                    .Warn("0.85", "Distant ground can develop flickering highlights."),
                Amount("Terrain", "Low-angle roughness", "bwTerrainGrazingRoughness",
                    "Softens reflections on grazing-angle surfaces.", "0.85", "0.95", "1")
                    .Warn("0.85", "Rolling hills may look glossy at low camera angles."),
                Amount("Terrain", "Material boundary noise", "bwTerrainNoiseAmount",
                    "Breaks up smooth borders between terrain materials.", "0.1", "0.25", "0.4")
                    .Warn("0.4", "High noise can make transitions look patchy."),
                Amount("Terrain", "Boundary pattern size", "bwTerrainNoiseScale",
                    "World-space size of the noise used at material transitions.", "25", "40", "60"),
                Amount("Terrain", "Height blending", "bwTerrainHeightBlend",
                    "Strength of material height maps when blending neighbouring surfaces.", "0.35", "0.6", "0.85")
                    .Warn("0.85", "Hard transitions can reveal material boundaries."),
                Amount("Terrain", "Blend depth", "bwTerrainBlendDepth",
                    "Width of the height-based material transition.", "0.08", "0.15", "0.25")
                    .Warn("0.08", "Thin transitions can look jagged."),
                Amount("Terrain", "Ground tint smoothing", "bwTerrainTintBlur",
                    "Smooths colour changes in the original landscape.", "0.75", "1.5", "2.5")
                    .Warn("2.5", "Heavy smoothing can erase painted detail."),
                Amount("Terrain", "Slope tint smoothing", "bwTerrainSteepTintBlur",
                    "Smooths changes in the original colour across steep land.", "2", "3", "4.5")
                    .Warn("2", "Low smoothing can reveal pixelation on steep faces."),
                Amount("Terrain", "Paint preservation", "bwTerrainPaintKeep",
                    "Retains the original painted colours on marked ground.", "0.5", "1", "0.8")
                    .Warn("0.5", "Reducing this may obscure signs painted on the land."),
                Amount("Terrain", "Stream preservation", "bwTerrainStreamKeep",
                    "Retains small watercourse markings on terrain.", "0.4", "0.65", "0.85")
                    .Warn("0.4", "Narrow streams may become hard to recognise."),

                // Grass & soil
                Amount("Grass & soil", "Ground variation", "bwTerrainVariation",
                    "Strength of the broad changes in ground colour and texture.", "0.15", "0.32", "0.5")
                    .Warn("0.5", "Excessive contrast can look blotchy."),
                Amount("Grass & soil", "Ground patch size", "bwTerrainVariationScale",
                    "Size of the patches that break up repeated textures.", "4", "6", "10"),
                Amount("Grass & soil", "Dry grass colour", "bwTerrainVariationHue",
                    "Adds straw tones to dry patches of grass.", "0.45", "1", "0.75"),
                Amount("Grass & soil", "Turf mottling", "bwTerrainTurfMottle",
                    "How much broad variation remains in the fine grass layer.", "0.25", "0.45", "0.7"),
                Amount("Grass & soil", "Grass sheen", "bwTerrainTurfSheen",
                    "Reflective sheen on grass.", "0.04", "0.12", "0.2")
                    .Warn("0.2", "Strong glints can look like glitter."),
                Amount("Grass & soil", "Grass texture size", "bwTerrainTurfPeriod",
                    "Repeat distance of the fine turf pattern.", "1", "1.5", "2")
                    .Warn("1", "Tiny grass details can shimmer."),
                Amount("Grass & soil", "Distant grass contrast", "bwTerrainTurfFarContrast",
                    "Amount of fine turf contrast carried into the distance.", "0.4", "0.6", "0.8")
                    .Warn("0.8", "Distant fields may shimmer in motion."),
                Amount("Grass & soil", "Meadow texture size", "bwTerrainGrassAltFinePeriod",
                    "Repeat distance for the alternative fine grass.", "1.75", "2.5", "3.25"),
                Amount("Grass & soil", "Distant meadow contrast", "bwTerrainGrassAltFineFarContrast",
                    "Fine detail kept on distant alternate grass.", "0.5", "0.7", "0.9")
                    .Warn("0.9", "Strong contrast can make distant grass sparkle."),
                Amount("Grass & soil", "Dry grass texture size", "bwTerrainDryFinePeriod",
                    "Repeat distance of fine dry ground detail.", "1.75", "2.5", "3.25"),
                Amount("Grass & soil", "Dry grass coverage", "bwTerrainDryGrass",
                    "Amount of dry grass on pale, olive-coloured land.", "0.4", "1", "0.75")
                    .Warn("0.4", "Lower coverage can turn dry fields into sand."),
                Amount("Grass & soil", "Grass on slopes", "bwTerrainSteepGrass",
                    "Controls how much steep grass gives way to exposed rock.", "0.5", "0.8", "1"),
                Amount("Grass & soil", "Moss bands", "bwTerrainMossBands",
                    "Keeps patches of green on exposed rock in horizontal bands.", "0.2", "0.5", "0.8"),
                Amount("Grass & soil", "Large ground features", "bwTerrainGroundMacroMix",
                    "Contribution of the larger ground texture that breaks up repetition.", "0.4", "1", "0.75")
                    .Warn("0.4", "Repetition may be visible from above."),
                Amount("Grass & soil", "Large ground scale", "bwTerrainGroundMacroScale",
                    "Size of the broad secondary ground texture.", "2.5", "3.5", "5"),
                Amount("Grass & soil", "Slope stretch correction", "bwTerrainGroundStretchGuard",
                    "Strength of the correction for stretched ground detail on slopes.", "0.2", "0.4", "0.65")
                    .Warn("0.2", "Lower correction can stretch grass across banks."),

                // Rock & cliffs
                Amount("Rock & cliffs", "Rock weathering", "bwTerrainGeology",
                    "Strength of weathered strata, broken grass edges and slope correction.", "0", "5", "7")
                    .Warn("0", "Turning this off can make cliffs look flat or stretched."),
                Amount("Rock & cliffs", "Rock texture size", "bwTerrainRockScale",
                    "Scale of the close rock texture on cliff faces.", "1.2", "1.6", "2"),
                Amount("Rock & cliffs", "Rock colour", "bwTerrainRockChroma",
                    "How much of the rock material's own hue is mixed into cliffs.", "0.5", "1", "0.8"),
                Amount("Rock & cliffs", "Rock desaturation", "bwTerrainRockTintDesat",
                    "Removes colour from the underlying terrain tint on rock.", "0.2", "0.4", "0.6"),
                Amount("Rock & cliffs", "Green tint suppression", "bwTerrainRockGreenClamp",
                    "Reduces green tint from grass on exposed rock faces.", "0.65", "0.85", "1"),
                Amount("Rock & cliffs", "Hollow shading", "bwTerrainRockCavity",
                    "Darkening of concave ground and rocky hollows.", "0.2", "0.35", "0.5"),
                Amount("Rock & cliffs", "Exposed ridge light", "bwTerrainRockExposure",
                    "Lightens convex edges of exposed rock.", "0.1", "0.2", "0.35"),
                Amount("Rock & cliffs", "Crevice shadows", "bwTerrainRockCreviceDarken",
                    "Darkens fine crevices in the rock surface.", "0.15", "0.3", "0.45"),
                Amount("Rock & cliffs", "Ledge vegetation", "bwTerrainRockLedge",
                    "Adds grass or snow to upward-facing facets on steep rock.", "0.3", "0.6", "0.85"),
                Amount("Rock & cliffs", "Ledge highlights", "bwTerrainRockLedgeLighten",
                    "Brightens upward-facing rock on steep cliffs.", "0.1", "0.3", "0.45"),
                Amount("Rock & cliffs", "Layer distortion", "bwTerrainRockStrataWarp",
                    "Bends the rock strata to break up straight bands.", "1.5", "4", "6")
                    .Warn("6", "Large offsets can distort natural rock shapes."),
                Amount("Rock & cliffs", "Strata spacing", "bwTerrainRockStrataWarpScale",
                    "World scale of the noise bending the rock layers.", "35", "60", "90"),
                Amount("Rock & cliffs", "Large rock features", "bwTerrainRockMacroScale",
                    "Size of the secondary rock texture.", "2", "3", "4.5"),
                Amount("Rock & cliffs", "Rock variation", "bwTerrainRockMacroMix",
                    "Strength of the larger rock layer that reduces repetition.", "0.4", "1", "0.75"),
                Amount("Rock & cliffs", "Cliff stretch correction", "bwTerrainRockStretchGuard",
                    "Corrects stretched textures on steep faces.", "0.2", "0.4", "0.7")
                    .Warn("0.2", "Lower correction can make cliff textures streak."),
                Amount("Rock & cliffs", "Distant rock scale", "bwTerrainRockFarScale",
                    "Size of the broad pattern used on distant rock.", "4", "6", "8"),
                Amount("Rock & cliffs", "Distant rock contrast", "bwTerrainRockFarContrast",
                    "Contrast of the distant rock texture.", "0.65", "1", "1.3")
                    .Warn("1.3", "Strong patterns may shimmer in motion."),
                Amount("Rock & cliffs", "Cliff tint smoothing", "bwTerrainCliffTintLength",
                    "Length of the smoothing applied along a cliff contour.", "8", "12", "18"),
                Amount("Rock & cliffs", "Cliff tint desaturation", "bwTerrainCliffTintDesat",
                    "Reduces colour in the smoothed cliff tint.", "0.1", "0.25", "0.4"),

                // Ocean
                new GraphicsOption("Ocean", "Ocean wave strength", "bwSeaWaveStrength",
                    "Strength of wave normals on open water.", "Preset|Calm|Standard|Rough", "|0.1|0.15|0.2")
                    .Warn("0.2", "Steeper waves can make reflections shimmer."),
                Amount("Ocean", "Wave speed", "bwSeaWaveSpeed",
                    "Speed of the moving wave pattern.", "0.5", "1", "1.5")
                    .Warn("1.5", "Fast waves can increase temporal noise."),
                Amount("Ocean", "Wave spacing", "bwSeaWavePeriod",
                    "World size of the main layer of waves.", "40", "55", "75"),
                Amount("Ocean", "Wave variation", "bwSeaWaveVariation",
                    "Amount of variation in wave strength across the ocean.", "0.4", "0.8", "1"),
                Amount("Ocean", "Distant wave filtering", "bwSeaWaveFade",
                    "Fades out waves as they approach pixel size. Higher values fade earlier.", "2", "4", "6")
                    .Warn("2", "Small distant waves can sparkle during pans."),
                Amount("Ocean", "Deep water chop", "bwSeaChop",
                    "Strength of short waves in deep water relative to shore.", "1", "1.5", "2")
                    .Warn("2", "Choppy water may shimmer."),
                Amount("Ocean", "Surface chop", "bwSeaChopScale",
                    "Short wave strength across all depths.", "0.8", "1.5", "2")
                    .Warn("2", "Sharp ripples can break up reflections."),
                Amount("Ocean", "Shallow wave strength", "bwSeaShallowCalm",
                    "Strength at the beach as a fraction of open-water waves.", "0.05", "0.15", "0.35"),
                Amount("Ocean", "Shallow wave depth", "bwSeaCalmDepth",
                    "Depth at which full wave strength returns.", "3", "6", "9"),
                Amount("Ocean", "Distant wave calming", "bwSeaFarCalm",
                    "Reduces wave strength on the horizon.", "0.55", "0.85", "1")
                    .Warn("0.55", "Less calming can bring back distant water shimmer."),
                new GraphicsOption("Ocean", "Whitecaps", "bwSeaWhitecaps",
                    "Amount of foam where wave crests meet.", "Preset|Low|Standard|High", "|0.2|0.4|0.6")
                    .Warn("0.6", "Bright crests can flicker in motion."),
                Amount("Ocean", "Sky reflection brightness", "bwSeaSkyReflectGain",
                    "Daytime gain of the reflected sky on the sea.", "1", "1.45", "1.8")
                    .Warn("1.8", "Bright reflections may wash out shallow water."),
                Amount("Ocean", "Sky reflection blur", "bwSeaSkyBlur",
                    "Softens detail in reflections of the sky.", "2", "4", "6")
                    .Warn("2", "Sharp reflections can fizz on moving water."),
                Amount("Ocean", "Distant sky reflection", "bwSeaFarFresnel",
                    "Reflected sky contribution where individual waves are too small to see.", "0.15", "0.3", "0.5"),
                Amount("Ocean", "Water exposure bias", "bwSeaExposureBias",
                    "How much the sea influences the exposure of a coastal view.", "0", "0.25", "0.5"),
                Amount("Ocean", "Dusk water colour", "bwSeaDuskBody",
                    "Amount of body colour retained in the sea at sunset.", "0.15", "0.3", "0.45"),
                Amount("Ocean", "Night water colour", "bwSeaNightBody",
                    "Amount of body colour retained in the sea at night.", "0.03", "0.06", "0.1"),
                Amount("Ocean", "Dusk sea glow", "bwSeaDuskGlow",
                    "Strength of the light visible under the water at dusk.", "5", "10", "15")
                    .Warn("15", "Heavy glow can make the seabed look luminous."),
                Amount("Ocean", "Night sea glow", "bwSeaDuskGlowNight",
                    "Strength of the light visible under the water at night.", "3", "6", "9")
                    .Warn("9", "A bright seabed can spoil dark scenes."),

                // Shore & seabed
                new GraphicsOption("Shore & seabed", "Shore foam", "bwTerrainFoam",
                    "Strength of the animated shoreline wash.", "Preset|Low|Standard|High", "|0.5|0.8|1"),
                Amount("Shore & seabed", "Beach wash", "bwTerrainFoamWash",
                    "How far the moving foam reaches up the beach.", "0.3", "0.6", "0.9"),
                Amount("Shore & seabed", "Foam depth", "bwTerrainFoamDepth",
                    "Depth of the wash below its moving edge.", "0.15", "0.3", "0.5"),
                Amount("Shore & seabed", "Waterline softness", "bwSeaEdgeSoft",
                    "Width of the transition along the waterline.", "0.12", "0.2", "0.32")
                    .Warn("0.12", "A sharp waterline can break into steps."),
                Amount("Shore & seabed", "Waterline variation", "bwSeaEdgeJitter",
                    "Breaks up the water's edge along the shore.", "0.05", "0.12", "0.2"),
                Amount("Shore & seabed", "Wet waterline", "bwSeaEdgeWet",
                    "Strength of the narrow wet fringe along the coast.", "0.1", "0.25", "0.4"),
                Amount("Shore & seabed", "Waterline foam", "bwSeaEdgeFoam",
                    "Amount of broken foam at the very edge of the sea.", "0.15", "0.3", "0.5"),
                Amount("Shore & seabed", "Wet sand width", "bwTerrainWetBand",
                    "Height above the shore over which wet sand fades into dry sand.", "0.7", "1.2", "1.8"),
                Amount("Shore & seabed", "Wet sand darkening", "bwTerrainWetDarken",
                    "Strength of wet sand shading near the water.", "0.1", "0.25", "0.4"),
                Amount("Shore & seabed", "Wet sand roughness", "bwTerrainWetGloss",
                    "Roughness multiplier for wet ground on the beach.", "0.6", "0.8", "1")
                    .Warn("0.6", "Low roughness can make sand look like a mirror."),
                Amount("Shore & seabed", "Underwater caustics", "bwSeaCaustics",
                    "Strength of the moving light pattern on the seabed.", "0", "0.8", "1")
                    .Warn("1", "Bright patterns can sparkle as the camera moves."),
                Amount("Shore & seabed", "Caustic pattern size", "bwSeaCausticScale",
                    "Size of the refracted light patches on the seabed.", "1.5", "2.5", "4")
                    .Requires("bwSeaCaustics")
                    .Warn("1.5", "Small caustics can look noisy."),
                Amount("Shore & seabed", "Evening caustics", "bwSeaCausticsGlow",
                    "How much the caustic pattern shapes underwater glow at dusk and night.", "0.4", "1", "0.75")
                    .Requires("bwSeaCaustics"),
                Amount("Shore & seabed", "Seabed colour", "bwTerrainSeabedTint",
                    "Amount of water colour mixed into the seabed.", "0.5", "1", "0.8"),
                Amount("Shore & seabed", "Seabed tint depth", "bwTerrainSeabedTintDepth",
                    "Depth at which the seabed takes the deep water tint.", "9", "14", "20"),
                Amount("Shore & seabed", "Water absorption", "bwTerrainSeabedAbsorb",
                    "Strength of light absorption through the water column.", "1", "1.5", "2"),
                Amount("Shore & seabed", "Seabed roughness", "bwTerrainSeabedRough",
                    "Softens highlights on submerged terrain.", "0.65", "0.85", "1")
                    .Warn("0.65", "A glossy seabed can sparkle through the water."),
                Amount("Shore & seabed", "Channel depth shading", "bwSeaChannelDeepen",
                    "Extra absorption in narrow, steep-sided channels.", "0.4", "1", "0.7"),
                Amount("Shore & seabed", "Deep ocean shading", "bwSeaAbyss",
                    "How strongly deep water darkens towards the abyss.", "0.5", "1", "0.8"),

                // Rain & puddles
                Amount("Rain & puddles", "Wet ground darkening", "bwWetDarken",
                    "Darkens porous surfaces as rain soaks in.", "0.25", "0.45", "0.6"),
                Amount("Rain & puddles", "Wet ground colour", "bwWetSaturation",
                    "Colour saturation gained at full wetness.", "0.15", "0.35", "0.5"),
                Amount("Rain & puddles", "Wet surface roughness", "bwWetRoughness",
                    "Multiplies dry surface roughness in heavy rain.", "0.25", "0.35", "0.55")
                    .Warn("0.25", "Low roughness can make grass look polished."),
                Amount("Rain & puddles", "Minimum wet roughness", "bwWetRoughnessMin",
                    "Limits the gloss of fully wet soil.", "0.12", "0.2", "0.35")
                    .Warn("0.12", "Bright highlights may sparkle after rain."),
                new GraphicsOption("Rain & puddles", "Rock sheen in rain", "bwWetRockSpecular",
                    "Strength of highlights on wet rocks.", "Preset|Muted|Standard|Glossy", "|0.125|0.25|0.4")
                    .Warn("0.4", "Strong glints can make rock look metallic."),
                Amount("Rain & puddles", "Wet rock roughness", "bwWetRockRoughnessMin",
                    "Lowest roughness allowed on rain-soaked stone.", "0.3", "0.45", "0.6")
                    .Warn("0.3", "Smooth stone can look artificially shiny."),
                Amount("Rain & puddles", "Rock absorption", "bwWetRockPorous",
                    "Share of the ground darkening applied to wet rock.", "0.5", "1", "0.75"),
                Amount("Rain & puddles", "Rain on objects", "bwWetObjects",
                    "Amount of wetness applied to buildings and props.", "0", "1", "0.5")
                    .Warn("0", "Objects will look dry during rain."),
                Amount("Rain & puddles", "Wet object darkening", "bwWetObjectDarken",
                    "How much darker wet roofs and props become.", "0.1", "0.2", "0.35")
                    .Requires("bwWetObjects"),
                Amount("Rain & puddles", "Wet object roughness", "bwWetObjectRoughness",
                    "Roughness multiplier on objects during rain.", "0.5", "0.7", "0.9")
                    .Requires("bwWetObjects")
                    .Warn("0.5", "Low roughness can make thatch look glossy."),
                Amount("Rain & puddles", "Puddles", "bwPuddle",
                    "Strength of rainwater collecting on the terrain.", "0", "1", "0.5")
                    .Warn("0", "Standing water disappears from low spots."),
                Amount("Rain & puddles", "Puddle slope limit", "bwPuddleFlat",
                    "How flat the ground must be to hold water. Higher values keep puddles on flatter ground.", "0.9", "0.95", "0.98")
                    .Requires("bwPuddle"),
                Amount("Rain & puddles", "Puddle roughness", "bwPuddleRoughness",
                    "Softens reflections in standing water.", "0.04", "0.08", "0.16")
                    .Requires("bwPuddle")
                    .Warn("0.04", "Mirror-like puddles can show more noise."),
                Amount("Rain & puddles", "Rain ripples", "bwPuddleRipple",
                    "Disturbance from raindrops hitting puddles.", "0", "0.25", "0.5")
                    .Requires("bwPuddle")
                    .Warn("0.5", "Strong ripples can make reflections shimmer."),
                Amount("Rain & puddles", "Ripple size", "bwPuddleRippleScale",
                    "Spacing of individual ripples in world units.", "0.4", "0.6", "0.9")
                    .Requires("bwPuddleRipple"),
                Amount("Rain & puddles", "Rainbow after rain", "bwRainbow",
                    "Strength of the arc visible in the sky after rain.", "0", "0.3", "0.5"),

                // Snow & frost
                Amount("Snow & frost", "Snow relief", "bwTerrainSnowRelief",
                    "Wind-scoured drifts and exposed edges on mountains and settled snow.", "0", "5", "7")
                    .Warn("0", "Disabling relief can flatten snow-covered slopes."),
                Amount("Snow & frost", "Snow brightness", "bwTerrainSnowBrightness",
                    "Brightness of natural snow on mountains.", "0.72", "0.85", "0.95")
                    .Warn("0.95", "Highlights may wash out snow detail."),
                Amount("Snow & frost", "Mountain snow contrast", "bwTerrainSnowDetail",
                    "Contrast of detail in the mountain snow texture.", "0.2", "0.35", "0.55"),
                Amount("Snow & frost", "Snow surface detail", "bwTerrainSnowNormalStrength",
                    "Strength of small ridges and hollows in the mountain snow material.", "0.35", "0.6", "0.85"),
                Amount("Snow & frost", "Mountain slope coverage", "bwTerrainSnowSlope",
                    "Share of steep snowy land that stays snow instead of exposed rock.", "0.45", "0.7", "0.9"),
                Amount("Snow & frost", "Snow sparkle", "bwTerrainSnowSparkle",
                    "Strength of glints in the snow.", "0", "0.6", "0.85")
                    .Warn("0.85", "Bright glints can fizz during camera pans."),
                Amount("Snow & frost", "Snow glint size", "bwTerrainSnowSparkleScale",
                    "Spacing of individual sparkling cells.", "0.08", "0.12", "0.2")
                    .Requires("bwTerrainSnowSparkle")
                    .Warn("0.08", "Tiny highlights can shimmer in motion."),
                Amount("Snow & frost", "Settled snow roughness", "bwSnowRoughness",
                    "Softens reflections on freshly deposited snow.", "0.45", "0.6", "0.8")
                    .Warn("0.45", "Smooth snow can look icy."),
                Amount("Snow & frost", "Ground frost", "bwSnowFrost",
                    "Amount of frost between patches of settled snow.", "0.2", "0.4", "0.65"),
                Amount("Snow & frost", "Grass through frost", "bwSnowDust",
                    "Amount of underlying grass and rock detail showing through a light dusting.", "0.5", "0.8", "1"),
                Amount("Snow & frost", "Snow drift strength", "bwSnowDrift",
                    "Strength of gentle undulations in settled snow.", "0.1", "0.25", "0.4"),
                Amount("Snow & frost", "Snow on objects", "bwSnowObjects",
                    "Coverage of buildings and props standing in snow.", "0", "1", "0.5")
                    .Warn("0", "Snow will settle only on the terrain."),
                Amount("Snow & frost", "Roof snow grain", "bwSnowCapGrain",
                    "Fine texture where roof material shows through a thin layer.", "0.15", "0.3", "0.45")
                    .Requires("bwSnowObjects"),
                Amount("Snow & frost", "Roof snow detail", "bwSnowCapDetail",
                    "How strongly partial cover follows individual shingles and thatch.", "0.3", "0.6", "0.85")
                    .Requires("bwSnowObjects"),
                Amount("Snow & frost", "Snow cap softness", "bwSnowCapSoft",
                    "Softens the boundary between covered and exposed areas.", "0.2", "0.35", "0.5")
                    .Requires("bwSnowObjects"),
                Amount("Snow & frost", "Snow cap variation", "bwSnowCapEdge",
                    "Irregularity along the lower edge of settled snow.", "0.06", "0.12", "0.18")
                    .Requires("bwSnowObjects"),
                Amount("Snow & frost", "Snow on leaves", "bwSnowCapFoliage",
                    "How strongly foliage uses its surface normals to catch snow.", "0.4", "1", "0.7")
                    .Requires("bwSnowObjects"),

                // Storms & wind
                Amount("Storms & wind", "Foliage motion", "bwWind",
                    "Wind response of trees, bushes and crops. Zero keeps them still.", "0", "1", "0.5"),
                Amount("Storms & wind", "Wind sway", "bwWindSway",
                    "Bending of trees and crops at full wind.", "0.01", "0.02", "0.035")
                    .Requires("bwWind")
                    .Warn("0.035", "High values can make trunks lean unnaturally."),
                Amount("Storms & wind", "Gust strength", "bwWindStorm",
                    "Additional movement under a storm.", "0.75", "1.5", "2")
                    .Requires("bwWind")
                    .Warn("2", "Strong gusts can cause foliage to overlap buildings."),
                Amount("Storms & wind", "Cloud shadows", "bwCloudShadow",
                    "Shadow strength under individual clouds.", "0", "0.22", "0.35"),
                Amount("Storms & wind", "Cloud shadow softness", "bwCloudShadowEdge",
                    "Width of the shadow edge relative to cloud size.", "0.18", "0.32", "0.5")
                    .Requires("bwCloudShadow"),
                Amount("Storms & wind", "Cloud shadow shape", "bwCloudShadowNoise",
                    "How irregular the cloud shadow outline is.", "0.2", "0.42", "0.6")
                    .Requires("bwCloudShadow"),
                Amount("Storms & wind", "Storm shading", "bwStorm",
                    "Overall effect of storm clouds on the land below.", "0.5", "1", "0.8"),
                Amount("Storms & wind", "Storm sunlight loss", "bwStormSunCut",
                    "Amount of direct sun and moonlight blocked by a storm.", "0.6", "0.85", "1")
                    .Warn("1", "Direct light can vanish under a dense storm."),
                Amount("Storms & wind", "Storm skylight loss", "bwStormSkyCut",
                    "How much indirect sky light storms absorb.", "0.4", "0.65", "0.85")
                    .Warn("0.85", "Shadowed ground can look very dark."),
                Amount("Storms & wind", "Storm brightness", "bwStormShade",
                    "Final brightness multiplier under a storm.", "0.55", "0.7", "0.85")
                    .Warn("0.55", "Dark storms can obscure figures and buildings."),
                Amount("Storms & wind", "Storm desaturation", "bwStormDesat",
                    "Colour removed from the ground during a storm.", "0.25", "0.45", "0.65"),
                Amount("Storms & wind", "Snow in storms", "bwStormSnowKeep",
                    "Preserves brightness and colour on pale surfaces during storms.", "0.4", "0.6", "0.8"),
                Amount("Storms & wind", "Inside storm shading", "bwStormCamera",
                    "Amount of shading applied to the entire view when the camera enters a storm.", "0.55", "0.8", "1"),
                Amount("Storms & wind", "Cloud underside", "bwStormCloudBody",
                    "Strength of the dark underside seen beneath storm clouds.", "0.5", "0.85", "1"),
                Amount("Storms & wind", "Lightning illumination", "bwLightning",
                    "Light cast on the world by a strike. At zero the lightning bolt itself remains visible.", "0", "700", "1000")
                    .Warn("1000", "Stronger flashes can be uncomfortable and wash out detail."),
                Amount("Storms & wind", "Flash recovery", "bwLightningExposureHold",
                    "Frames to hold exposure after a lightning strike.", "10", "20", "30")
                    .Requires("bwLightning")
                    .Warn("10", "Short holds can cause brightness to pump after a flash."),

                // Sky & mist
                new GraphicsOption("Sky & mist", "Daytime haze", "bwAerialHaze",
                    "Strength of the soft atmospheric veil over distant land.", "Preset|Light|Standard|Heavy", "|0.08|0.115|0.15")
                    .Warn("0.15", "Heavy haze can hide distant detail."),
                Amount("Sky & mist", "Haze start distance", "bwAerialStart",
                    "Distance from the camera where daytime haze begins.", "120", "180", "260"),
                Amount("Sky & mist", "Sky brightness", "bwSkyViewGain",
                    "Brightness of the visible sky, separate from the light cast on land.", "0.8", "1", "1.2")
                    .Warn("1.2", "Bright skies can lose cloud detail."),
                Amount("Sky & mist", "Sky saturation", "bwSkyViewSaturation",
                    "Colour intensity of the visible sky.", "0.8", "1", "1.2"),
                Amount("Sky & mist", "Skylight colour", "bwSkyLightSaturation",
                    "Saturation of the light cast by the sky onto the world.", "0.2", "0.35", "0.55")
                    .Warn("0.55", "Strong skylight can tint neutral materials."),
                Amount("Sky & mist", "Cloud brightness", "bwCloudEmissive",
                    "Brightness of cloud and mist surfaces marked by the game.", "1.4", "2", "2.6"),
                Amount("Sky & mist", "Mist density", "bwSoftMist",
                    "Density of local mist volumes.", "0.8", "1.2", "1.5")
                    .Warn("1.5", "Dense mist may obscure villagers and landmarks."),
                Amount("Sky & mist", "Mist opacity limit", "bwSoftMistMaxOpacity",
                    "Maximum share of the background hidden by mist.", "0.25", "0.4", "0.6")
                    .Warn("0.6", "High opacity can hide terrain."),
                Amount("Sky & mist", "Daytime mist", "bwSoftMistDay",
                    "Mist density in full daylight.", "0.85", "1.18", "1.4"),
                Amount("Sky & mist", "Dusk mist", "bwSoftMistDusk",
                    "Mist density around sunset and sunrise.", "0.8", "1.08", "1.3"),
                Amount("Sky & mist", "Night mist light", "bwSoftMistNightFloor",
                    "Minimum ambient light on mist at midnight.", "0.03", "0.06", "0.1"),
                Amount("Sky & mist", "Daytime mist contrast", "bwSoftMistDayGain",
                    "Scattering contrast in daylight.", "1.15", "1.48", "1.75"),
                Amount("Sky & mist", "Mist reflections", "bwSoftMistWaterReflect",
                    "Strength of mist reflected on water.", "0.45", "0.8", "1"),

                // Dusk & night
                Amount("Dusk & night", "Twilight desaturation", "bwDuskDesaturate",
                    "Colour removed from dim areas at full dusk.", "0", "0.15", "0.3"),
                Amount("Dusk & night", "Dusk fill light", "bwDuskSkyFill",
                    "Amount of ambient light added to the landscape at dusk.", "0.65", "0.88", "1.1"),
                Amount("Dusk & night", "Sunset brightness", "bwSkyViewDuskGain",
                    "Visible sky brightness at dusk and dawn.", "0.65", "0.83", "1"),
                Amount("Dusk & night", "Sunset saturation", "bwSkyViewDuskSaturation",
                    "Colour intensity in the visible sunset sky.", "1", "1.24", "1.45"),
                Amount("Dusk & night", "Dusk skylight colour", "bwSkyLightSaturationDusk",
                    "Colour in the illumination cast by the sky at sunset.", "0.7", "0.9", "1"),
                Amount("Dusk & night", "Night exposure", "bwNightExposure",
                    "Brightness scale applied by the night grade.", "0.35", "0.5", "0.7")
                    .Warn("0.35", "Lower exposure can hide dark buildings."),
                Amount("Dusk & night", "Midnight brightness", "bwMidnightScale",
                    "Additional outdoor brightness multiplier at the darkest part of the night.", "0.45", "0.6", "0.8")
                    .Warn("0.45", "Low values can hide figures in moonlit areas."),
                Amount("Dusk & night", "Night desaturation", "bwNightDesaturate",
                    "Colour removed from dimly lit regions at night.", "0.4", "0.6", "0.8"),
                Amount("Dusk & night", "Warm night colours", "bwNightKeepWarm",
                    "Preserves warm colours from fire and firelit ground.", "0.5", "1", "0.75"),
                Amount("Dusk & night", "Firelight colour", "bwNightFirePool",
                    "Colour retained on surfaces lit mainly by outdoor fires.", "0.55", "0.8", "1"),

                // Fire & objects
                Amount("Fire & objects", "Outdoor fire brightness", "bwFireIntensity",
                    "Strength of light cast on the ground by outdoor fires.", "600", "950", "1250")
                    .Warn("1250", "Bright fires can blow out nearby detail."),
                Amount("Fire & objects", "Fire light radius", "bwFireRadius",
                    "Size of the spherical light source used for outdoor fires.", "2", "3", "4.5"),
                Amount("Fire & objects", "Burst illumination", "bwBurstPool",
                    "Strength of ground illumination from fireballs and lightning.", "0.5", "0.8", "1"),
                Amount("Fire & objects", "Figure lighting", "bwFigureLight",
                    "Extra light on characters marked by the game at night.", "1", "1.5", "2")
                    .Warn("2", "High values can make figures look detached from the scene."),
                Amount("Fire & objects", "Influence ring brightness", "bwRingEmissive",
                    "Glow strength of the marked influence ring.", "0.05", "0.1", "0.2")
                    .Warn("0.05", "A very dim ring may be difficult to spot."),
                Amount("Fire & objects", "Temple exposure", "bwInteriorExposure",
                    "Brightness adjustment in stops when inside the temple.", "-1.3", "-0.9", "-0.5")
                    .Warn("-1.3", "Darker rooms can hide details."),
                Amount("Fire & objects", "Lit interior surfaces", "bwScaledEmissive",
                    "Brightness multiplier for emissive surfaces marked by the bridge.", "0.65", "1", "1.3"),
            };
        }
    }
}
