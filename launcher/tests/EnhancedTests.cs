using System;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Text;
using System.Xml;
using System.Xml.Linq;
using Microsoft.Win32;

namespace ReturnToEden
{
    internal static partial class LauncherSelfTest
    {
        static void EnhancedRefuses(Action action, string label)
        {
            bool refused = false;
            try { action(); } catch (InvalidDataException) { refused = true; } catch (XmlException) { refused = true; } catch (InvalidOperationException) { refused = true; }
            Check(refused, label);
        }
        static void EnhancedTests(string root)
        {
            string package = Path.Combine(root, "enhanced-package"), game = Path.Combine(package, "game");
            Directory.CreateDirectory(Path.Combine(game, ".trex")); Directory.CreateDirectory(Path.Combine(package, "enhanced-presets"));
            File.WriteAllText(Path.Combine(game, "runblack.exe"), "Fixture only. Never execute.");
            File.WriteAllText(Path.Combine(game, "RenderBridge.asi"), "fixture bridge");
            File.WriteAllText(Path.Combine(game, "dxwrapper.ini"), "[Compatibility]\nDd7to9=1\n");
            File.WriteAllText(Path.Combine(game, "rtx.conf"), "rtx.enableRaytracing = True\n");
            foreach (string name in new[] { "d3d9.dll", ".trex/d3d9.dll", ".trex/NvRemixBridge.exe" }) File.WriteAllText(Path.Combine(game, name), "fixture runtime; never execute");
            File.WriteAllText(Path.Combine(package, "enhanced-presets/quality.conf"), "rtx.graphicsPreset = 4\nrtx.pathMaxBounces = 2\n");
            File.WriteAllText(Path.Combine(package, "enhanced-presets/performance.conf"), "rtx.graphicsPreset = 4\nrtx.pathMaxBounces = 1\n");
            string native = EnhancedEdition.HashFile(Path.Combine(game, "runblack.exe"));
            XElement certificate = new XElement("EnhancedEdition", new XAttribute("version", "1"), new XAttribute("nativeSha256", native),
                new XAttribute("bridgeSha256", EnhancedEdition.HashFile(Path.Combine(game, "RenderBridge.asi"))), new XAttribute("bridgeNativeSha256", native),
                new XAttribute("baseConfigSha256", EnhancedEdition.HashFile(Path.Combine(game, "rtx.conf"))), new XAttribute("defaultPreset", "quality"),
                new[] { "quality", "performance" }.Select(id => new XElement("Preset", new XAttribute("id", id), new XAttribute("title", id), new XAttribute("sha256", EnhancedEdition.HashFile(Path.Combine(package, "enhanced-presets/" + id + ".conf"))))));
            string marker = Path.Combine(package, EnhancedEdition.Marker); File.WriteAllText(marker, certificate.ToString());
            LauncherPaths paths = new LauncherPaths(package, Path.Combine(root, "enhanced-local"), Path.Combine(root, "enhanced-documents")); paths.ValidatePackage();
            Check(paths.Enhanced && !paths.RemixTrial && paths.Edition.DefaultPreset == "quality", "explicit Enhanced certificate selects production mode");
            Check(paths.Saves.EndsWith(@"My Games\Black & White") && paths.User.EndsWith("BlackAndWhiteRTXRemaster"), "Remaster uses normal protected saves and separate preferences");
            Check(GraphicsPreset.ForDisplay(new Rectangle(0, 0, 3840, 2160)).Id == "4k", "Enhanced suitable-display default remains 4K output");
            Check(GameSession.GraphicsValues(GraphicsPreset.All[0], true)["FullScreen"] == 1 && GameSession.GraphicsValues(GraphicsPreset.All[0])["FullScreen"] == 0,
                "Enhanced renderer fullscreen is distinct from Classic without registry access");
            Check(new Guid(GameSession.EnhancedHardwareGuid()).ToString() == "f5049e78-4861-11d2-a407-00a0c90629a8", "Enhanced hardware selector has exact native TnL HAL binary GUID");
            string fixture = File.ReadAllText(paths.Wrapper);
            var selectedOutput = GraphicsPreset.Find("1440p");
            var sessionOutput = WrapperConfiguration.Apply(paths, Point.Empty, selectedOutput);
            Check(File.ReadAllText(paths.Wrapper).Contains("DdrawOverrideWidth         = 2560"), "first device gets the selected output before start");
            Check(sessionOutput.Restore() && File.ReadAllText(paths.Wrapper) == WrapperConfiguration.Update(fixture, Point.Empty),
                "failed start restores previously absent output keys and retains ordinary window settings");
            string previousOutput = fixture + "[Dd7to9]\r\nDdrawOverrideWidth=1280\r\nDdrawOverrideHeight=720\r\n";
            File.WriteAllText(paths.Wrapper, previousOutput);
            sessionOutput = WrapperConfiguration.Apply(paths, Point.Empty, selectedOutput);
            Check(GameSessionLifecycle.FinishExited(() => { if (!sessionOutput.Restore()) throw new IOException(); }, () => 0, () => {}, null) == 0 &&
                File.ReadAllText(paths.Wrapper) == WrapperConfiguration.Update(previousOutput, Point.Empty),
                "confirmed exit restores the prior DirectDraw pair");
            sessionOutput = WrapperConfiguration.Apply(paths, Point.Empty, selectedOutput);
            string changed = File.ReadAllText(paths.Wrapper).Replace("= 2560", "= 1920") + "[Custom]\r\nDdrawOverrideHeight=1440\r\n";
            File.WriteAllText(paths.Wrapper, changed);
            Check(sessionOutput.Restore() && File.ReadAllText(paths.Wrapper) == changed.Replace("DdrawOverrideHeight        = 1440", "DdrawOverrideHeight=720"),
                "session cleanup preserves manual changes and other sections");
            sessionOutput = WrapperConfiguration.Apply(paths, Point.Empty, selectedOutput);
            using (var held = File.Open(paths.Wrapper, FileMode.Open, FileAccess.ReadWrite, FileShare.None))
                Check(!sessionOutput.Restore(), "locked wrapper cleanup reports failure without replacing it");
            Check(sessionOutput.Restore(), "wrapper can be restored after unlocking");
            File.WriteAllText(paths.Wrapper, fixture);
            sessionOutput = WrapperConfiguration.Apply(paths, new Point(-3840, 0), selectedOutput, true);
            string scaledApplied = File.ReadAllText(paths.Wrapper);
            Check(scaledApplied.Contains("EnableWindowMode           = 1") &&
                scaledApplied.Contains("WindowModeBorder           = 0") &&
                scaledApplied.Contains("FullscreenWindowMode       = 1") &&
                scaledApplied.Contains("InitialWindowPositionLeft  = -3840") &&
                scaledApplied.Contains("DdrawOverrideWidth         = 2560"),
                "Enhanced Apply writes scaled fullscreen wrapper settings for smaller output");
            Check(sessionOutput.Restore() &&
                File.ReadAllText(paths.Wrapper) == WrapperConfiguration.Update(fixture, new Point(-3840, 0), false, null, true),
                "scaled fullscreen session cleanup restores DirectDraw overrides while keeping wrapper settings");
            File.WriteAllText(paths.Wrapper, fixture);
            sessionOutput = WrapperConfiguration.Apply(paths, Point.Empty, GraphicsPreset.Find("4k"), true);
            string nativeApplied = File.ReadAllText(paths.Wrapper);
            Check(nativeApplied.Contains("WindowModeBorder           = 0") &&
                nativeApplied.Contains("FullscreenWindowMode       = 0") &&
                nativeApplied.Contains("DdrawOverrideWidth         = 3840"),
                "Enhanced Apply keeps native 4K borderless with FullscreenWindowMode off");
            Check(sessionOutput.Restore(), "native 4K session cleanup succeeds");
            var fast = new GraphicsOptions();
            var fastEnv = new System.Collections.Specialized.StringDictionary();
            fast.ApplyEnvironment(fastEnv, "high");
            Check(fastEnv["BW_DISTANT_TREES"] == "1", "existing settings default to distant trees on");
            var trees = new GraphicsOptions();
            trees.Load("rtx.bwDistantTrees", "0");
            trees.ResetPresetSettings();
            foreach (string id in new[] { "lite-rt", "performance", "balanced", "high", "ultra" }) {
                trees.ApplyEnvironment(fastEnv, id);
                Check(fastEnv["BW_DISTANT_TREES"] == "0", "preserve the distant tree opt-out on " + id);
            }
            fast.ApplyEnvironment(fastEnv, "high");
            Check(fast.ReleaseWrapperLimit && !fastEnv.ContainsKey("DXVK_FRAME_RATE") && fast.Changed == 0,
                "Enhanced defaults are uncapped and release legacy wrapper cap even with frame generation on");
            fast.Load("rtx.bwFrameLimit", "0");
            Check(fast.Changed == 0 && fast.ReleaseWrapperLimit, "legacy uncapped value 0 maps cleanly to default Uncapped");
            fast.Load("rtx.dlfg.enable", "False");
            fast.Load("rtx.bwFrameLimit", "120");
            sessionOutput = WrapperConfiguration.Apply(paths, Point.Empty, selectedOutput, true, fast);
            Check(File.ReadAllText(paths.Wrapper).Contains("LimitPerFrameFPS           = 0"), "Enhanced session releases legacy wrapper cap");
            File.AppendAllText(paths.Wrapper, "\r\n[Custom]\r\nLimitPerFrameFPS=9\r\n");
            Check(sessionOutput.Restore() && File.ReadAllText(paths.Wrapper).Contains("LimitPerFrameFPS           = 60") &&
                File.ReadAllText(paths.Wrapper).Contains("LimitPerFrameFPS=9"), "session restores wrapper cap only in its own section");
            fast.Load("rtx.bwFrameLimit", "60");
            fastEnv.Clear();
            fast.ApplyEnvironment(fastEnv, "high");
            Check(fast.ReleaseWrapperLimit && fastEnv["DXVK_FRAME_RATE"] == "60", "explicit 60 FPS cap uses DXVK limiter and releases legacy wrapper cap");
            var presetReset = new GraphicsOptions();
            Check(GraphicsOptions.PresetAffectedKeys.All(k => GraphicsOptions.All.Any(o => o.Key == k)), "all PresetAffectedKeys exist in catalog");
            presetReset.Load("rtx.bwLiteRt", "2");
            presetReset.Load("rtx.pathMaxBounces", "4");
            presetReset.Load("rtx.postfx.enable", "False");
            presetReset.Load("rtx.bwFrameCounter", "fps");
            presetReset.Load("rtx.bwFrameLimit", "120");
            Check(presetReset.ResetPresetSettings() == 3 &&
                presetReset.Value(GraphicsOptions.All.Single(o => o.Key == "rtx.bwLiteRt")) == "" &&
                presetReset.Value(GraphicsOptions.All.Single(o => o.Key == "rtx.pathMaxBounces")) == "" &&
                presetReset.Value(GraphicsOptions.All.Single(o => o.Key == "rtx.postfx.enable")) == "" &&
                presetReset.Value(GraphicsOptions.All.Single(o => o.Key == "rtx.bwFrameCounter")) == "fps" &&
                presetReset.Value(GraphicsOptions.All.Single(o => o.Key == "rtx.bwFrameLimit")) == "120",
                "preset reset clears preset-governed overrides while preserving user overlay and frame limit");
            File.WriteAllText(paths.Wrapper, fixture);
            UserSettings preferences = new UserSettings { PresetId = "4k", Display = "fixture", RtxPreset = "quality", ResetRtxPreset = true, FullscreenScale = true, LockCursor = false, Alignment = 75, MatchLocalWeather = true, WeatherLocation = "Reykjavik" }; preferences.Save(paths.Settings);
            UserSettings loaded = UserSettings.Load(paths.Settings, GraphicsPreset.All[3], "fallback");
            Check(loaded.RtxPreset == "quality" && loaded.ResetRtxPreset && loaded.FullscreenScale && !loaded.LockCursor && loaded.Alignment == 75 && loaded.MatchLocalWeather && loaded.WeatherLocation == "Reykjavik", "RTX selection, explicit reset, fullscreen scale, cursor lock, alignment, local weather and location preferences round trip");
            File.WriteAllText(Path.Combine(game, "user.conf"), "rtx.graphicsPreset = 1\n");
            Check(paths.Edition.Apply(paths, "quality", false, () => false), "first selected qualified preset applies through production config code");
            Check(Directory.GetFiles(Path.GetDirectoryName(paths.Settings), "*.rtx-before-*.conf").Any(p => File.ReadAllText(p) == "rtx.graphicsPreset = 1\n"), "previous RTX options preserved before preset replacement");
            File.WriteAllText(Path.Combine(game, "user.conf"), "rtx.pathMaxBounces = 9\n");
            Check(paths.Edition.Apply(paths, "quality", false, () => false) && File.ReadAllText(Path.Combine(game, "user.conf")).Contains("rtx.pathMaxBounces = 2"), "missing preset and stale managed key repaired despite matching receipt");
            Check(paths.Edition.Apply(paths, "quality", true, () => false) && File.ReadAllText(Path.Combine(game, "user.conf")).Contains("= 2"), "explicit reset reapplies exact selected profile");
            Check(paths.Edition.Apply(paths, "performance", false, () => false) && File.ReadAllText(Path.Combine(game, "user.conf")).Contains("= 1"), "changing preset applies its complete reviewed options");
            string options = Path.Combine(game, "user.conf");
            Check(loaded.Dlss == -1, "follow the preset by default");
            File.AppendAllText(options, "\n# manual edit\nrtx.other = 7\n");
            foreach (DlssChoice choice in DlssChoice.All.Where(x => x.Profile >= 0)) {
                preferences.Dlss = choice.Profile;
                preferences.Save(paths.Settings);
                Check(UserSettings.Load(paths.Settings, GraphicsPreset.All[3], "fallback").Dlss == choice.Profile, "DLSS mode persists");
                Check(paths.Edition.Apply(paths, "performance", false, () => false, choice.Profile), "change DLSS without changing preset");
                string[] custom = File.ReadAllLines(options);
                Check(custom.Count(DlssChoice.IsOption) == 3 && custom.Contains("rtx.dlssPreset = 2") &&
                    custom.Contains("rtx.upscalerType = 1") && custom.Contains("rtx.qualityDLSS = " + choice.Profile) &&
                    custom.Contains("rtx.other = 7"), "one override per key and unrelated edits retained");
                Check(!paths.Edition.Apply(paths, "performance", false, () => false, choice.Profile), "no needless rewrite");
            }
            Check(paths.Edition.Apply(paths, "performance", false, () => false) &&
                !File.ReadAllLines(options).Any(DlssChoice.IsOption) && File.ReadAllText(options).Contains("rtx.other = 7"), "preset restores implicit DLSS");
            EnhancedRefuses(() => paths.Edition.Apply(paths, "performance", false, () => false, 5), "unsupported native DLAA refused");
            EnhancedRefuses(() => paths.Edition.Apply(paths, "performance", false, () => false, 6), "unknown DLSS profile refused");
            File.AppendAllText(paths.Settings, "Dlss=999\n");
            Check(UserSettings.Load(paths.Settings, GraphicsPreset.All[3], "fallback").Dlss == preferences.Dlss, "invalid mode is ignored");
            Check(WindowPresentation.PresentationSize(selectedOutput, new Rectangle(-3840, 0, 3840, 2160), true) == new Size(3840,2160) &&
                WindowPresentation.PresentationSize(selectedOutput, new Rectangle(0, 0, 3840, 2160), false).Width == selectedOutput.Width,
                "scaled window uses the monitor independently of the output lease");
            var customOptions = new GraphicsOptions();
            Check(customOptions.TerrainRange == "1400", "extended terrain range default");
            customOptions.Load("rtx.bwTerrainTextureRange", "1600");
            customOptions.Load("rtx.bwTerrainTextureRange", "12345678");
            Check(customOptions.TerrainRange == "1600", "bridge range uses fixed choices");
            customOptions.Load("rtx.bwTerrainTextureRange", "0");
            customOptions.Load("rtx.dlfg.enable", "False");
            customOptions.Load("rtx.enableRayReconstruction", "False");
            customOptions.Load("rtx.enableVsync", "1");
            customOptions.Load("rtx.bloom.enable", "False");
            customOptions.Load("rtx.texturemanager.budgetPercentageOfAvailableVram", "999");
            preferences.Options = customOptions;
            preferences.Save(paths.Settings);
            var reloaded = UserSettings.Load(paths.Settings, GraphicsPreset.All[3], "fixture");
            Check(reloaded.Options.Save() == customOptions.Save() && !customOptions.Save().Contains("999"), "safe advanced preferences persist");
            paths.Edition.Apply(paths, "performance", false, () => false, 3, reloaded.Options);
            Check(reloaded.Options.TerrainRange == "0" && !File.ReadAllText(options).Contains("bwTerrainTextureRange"),
                  "terrain range uses launcher preferences and stays out of Remix");
            Check(File.ReadAllLines(options).Contains("rtx.dlfg.enable = False") &&
                File.ReadAllLines(options).Contains("rtx.enableRayReconstruction = False") &&
                File.ReadAllLines(options).Contains("rtx.enableVsync = 1"), "disable FG and RR independently");
            File.AppendAllText(options, "rtx.graphicsPreset = 3\nrtx.qualityDLSS = 0\nrtx.freehand = 11\n");
            paths.Edition.Apply(paths, "performance", false, () => false, 3, reloaded.Options);
            Check(File.ReadAllLines(options).Count(x => x.StartsWith("rtx.graphicsPreset")) == 1 &&
                File.ReadAllLines(options).Single(x => x.StartsWith("rtx.qualityDLSS")) == "rtx.qualityDLSS = 3" &&
                File.ReadAllLines(options).Contains("rtx.freehand = 11"), "stale receipt repaired without dropping custom keys");
            paths.Edition.Apply(paths, "quality", false, () => false);
            Check(!File.ReadAllText(options).Contains("rtx.bloom.enable") &&
                File.ReadAllLines(options).Contains("rtx.dlfg.enable = True") &&
                File.ReadAllLines(options).Contains("rtx.enableVsync = 0") &&
                File.ReadAllLines(options).Contains("rtx.freehand = 11"), "reset advanced overrides and retain freehand keys");
            // Exercise the full catalogue, including an ownership receipt
            // larger than the old 4 KiB limit, against disposable files.
            var all = new GraphicsOptions();
            Check(GraphicsOptions.All.Length >= 200 && GraphicsOptions.All.Select(o => o.Key).Distinct().Count() == GraphicsOptions.All.Length,
                "advanced catalogue has unique keys");
            foreach (var o in GraphicsOptions.All) {
                for (int n = 0; n < o.Values.Length; n++) {
                    all.Load(o.Key, o.Values[n]);
                    if (all.Index(o) != n) throw new InvalidDataException("Cannot load " + o.Key);
                    all.Load(o.Key, "True\nrtx.injected = 1");
                    if (all.Index(o) != n) throw new InvalidDataException("Accepted extra text " + o.Key);
                }
                all.Select(o, 1);
            }
            all.Load("rtx.dlfg.enable", "False");
            all.Load("rtx.enableRayReconstruction", "True");
            all.Load("rtx.bwLiteRt", "0");
            all.Load("rtx.bwWind", "1");
            all.Load("rtx.bwPuddle", "1");
            all.Load("rtx.bwFrameLimit", "60");
            preferences.Options = all;
            preferences.Save(paths.Settings);
            var restored = UserSettings.Load(paths.Settings, GraphicsPreset.All[3], "fallback").Options;
            Check(restored.Save() == all.Save(), "all advanced preferences persist, including overlay scale");
            paths.Edition.Apply(paths, "quality", false, () => false, 3, restored);
            string[] applied = File.ReadAllLines(options);
            var appliedKeys = applied.Select(GraphicsOptions.Key).Where(k => k != "").ToArray();
            Check(appliedKeys.Distinct().Count() == appliedKeys.Length &&
                !appliedKeys.Contains("rtx.bwFrameLimit") && !appliedKeys.Contains("rtx.bwFrameCounter") &&
                !appliedKeys.Contains("rtx.bwTerrainTextureRange") && !appliedKeys.Contains("rtx.bwDistantTrees"),
                "unique overrides and no environment settings in user.conf");
            foreach (var o in GraphicsOptions.All.Where(o => o.EnvironmentKey == null)) {
                bool enabled = restored.DisabledReason(o, "quality") == "";
                if (applied.Contains(o.Key + " = " + restored.Value(o)) != enabled)
                    throw new Exception("Incorrect override for " + o.Key);
            }
            Check(new FileInfo(Path.ChangeExtension(paths.Settings, ".rtx-preset.txt")).Length > 4096 &&
                !paths.Edition.Apply(paths, "quality", false, () => false, 3, restored), "large override receipt stable on second play");
            var environment = new System.Collections.Specialized.StringDictionary();
            restored.ApplyEnvironment(environment, "quality");
            Check(environment["DXVK_FRAME_RATE"] == "60" && environment["DXVK_HUD"] == "fps,scale=1,frametimes,gpuload,memory",
                "process-local FPS cap and extended performance HUD");
            var defaults = new GraphicsOptions();
            var env = new System.Collections.Specialized.StringDictionary();
            defaults.ApplyEnvironment(env, "high");
            Check(env["DXVK_HUD"] == "0" && !env.ContainsKey("DXVK_FRAME_RATE") && env["BW_TERRAIN_TEXTURE_RANGE"] == "1400" &&
                defaults.RiskCount("high") == 0 && defaults.Changed == 0, "overlay and cap off by default");
            restored.Load("rtx.dlfg.enable", "True");
            restored.Load("rtx.reflexMode", "0");
            restored.Load("rtx.bwFrameGraph", "0");
            restored.Load("rtx.bwCounterSize", "scale=1.5");
            restored.Load("rtx.bwGpuLoad", "0");
            restored.Load("rtx.bwMemoryHud", "0");
            restored.Load("rtx.bwFrameCounter", "fps,full");
            restored.ApplyEnvironment(env, "high");
            Check(env["DXVK_HUD"] == "fps,scale=1.5" && !env.ContainsKey("DXVK_FRAME_RATE"), "counter only and no launcher cap with generation");
            restored.Load("rtx.postfx.enable", "False");
            restored.Load("rtx.bloom.enable", "False");
            restored.Load("rtx.enableRayReconstruction", "False");
            paths.Edition.Apply(paths, "quality", false, () => false, 3, restored);
            var gated = File.ReadAllLines(options);
            Check(!gated.Any(x => x.StartsWith("rtx.rayreconstruction.") || x.StartsWith("rtx.postfx.motionBlur") ||
                x.StartsWith("rtx.bloom.burnIntensity")) && gated.Contains("rtx.reflexMode = 1") && gated.Contains("rtx.enableVsync = 0"),
                "dependencies remove stale overrides and force safe latency options");
            restored.Load("rtx.postfx.enable", "");
            var blur = GraphicsOptions.All.Single(o => o.Key == "rtx.postfx.enableMotionBlur");
            Check(restored.DisabledReason(blur, "balanced") != "" && restored.DisabledReason(blur, "high") == "",
                "post effects follow preset when master is inherited");
            paths.Edition.Apply(paths, "quality", false, () => false);
            Check(File.ReadAllLines(options).Contains("rtx.freehand = 11") &&
                !File.ReadAllText(options).Contains("rtx.bw") && !File.ReadAllText(options).Contains("rtx.localtonemap"),
                "reset cleans large ownership receipt and preserves manual values");
            // Lite-RT and non-DLSS upscaler (Intel XeSS / TAAU / NIS) option checks
            var liteOpts = new GraphicsOptions();
            var bouncesOpt = GraphicsOptions.All.Single(o => o.Key == "rtx.pathMaxBounces");
            var secOpt = GraphicsOptions.All.Single(o => o.Key == "rtx.enableSecondaryBounces");
            var rrOpt = GraphicsOptions.All.Single(o => o.Key == "rtx.enableRayReconstruction");
            Check(liteOpts.DisabledReason(bouncesOpt, "lite-rt") != "" && liteOpts.DisabledReason(secOpt, "lite-rt") != "",
                "lite-rt preset disables multi-bounce indirect options");
            Check(liteOpts.DisabledReason(bouncesOpt, "balanced") == "" && liteOpts.DisabledReason(secOpt, "balanced") == "",
                "balanced preset keeps multi-bounce indirect options active");
            liteOpts.Load("rtx.bwLiteRt", "1");
            liteOpts.Load("rtx.upscalerType", "4");
            Check(liteOpts.DisabledReason(bouncesOpt, "balanced") != "" && liteOpts.DisabledReason(rrOpt, "balanced") != "" && !liteOpts.Generation,
                "explicit Lite RT + XeSS disables multi-bounce indirect, DLSS-RR and frame generation");
            paths.Edition.Apply(paths, "quality", false, () => false, 3, liteOpts);
            var liteLines = File.ReadAllLines(options);
            Check(liteLines.Contains("rtx.bwLiteRt = 1") && liteLines.Contains("rtx.upscalerType = 4") &&
                liteLines.Contains("rtx.xess.preset = 3") && liteLines.Contains("rtx.enableRayReconstruction = False") &&
                liteLines.Contains("rtx.dlfg.enable = False"),
                "Lite RT + XeSS writes expected renderer keys and quality mapping");
            paths.Edition.Apply(paths, "quality", false, () => false);
            var cleanAfterLite = File.ReadAllText(options);
            Check(!cleanAfterLite.Contains("rtx.bwLiteRt") && !cleanAfterLite.Contains("rtx.xess.preset"),
                "switching away from Lite RT + XeSS cleanly relinquishes owned keys");
            string current = EnhancedEdition.HashFile(options);
            EnhancedRefuses(() => paths.Edition.Apply(paths, "quality", false, () => true), "active game refuses preset edits");
            Check(EnhancedEdition.HashFile(Path.Combine(game, "user.conf")) == current, "active-game refusal preserves current RTX bytes");
            File.AppendAllText(Path.Combine(package, "enhanced-presets/quality.conf"), "# tampered\n");
            EnhancedRefuses(() => paths.Edition.Apply(paths, "quality", true, () => false), "changed preset SHA refuses before current options change");
            Check(EnhancedEdition.HashFile(Path.Combine(game, "user.conf")) == current, "preset integrity refusal leaves current options unchanged");
            File.WriteAllText(Path.Combine(package, "enhanced-presets/quality.conf"), "rtx.graphicsPreset = 4\nrtx.pathMaxBounces = 2\n");
            File.AppendAllText(Path.Combine(game, "runblack.exe"), "mismatch");
            EnhancedRefuses(() => paths.ValidatePackage(), "native/bridge package pin mismatch refuses");
            File.WriteAllText(Path.Combine(game, "runblack.exe"), "Fixture only. Never execute.");
            foreach (string bad in new[] { "rtx.a=1\nrtx.a=2\n", "rtx.a=NaN\n", "rtx.a=1e999\n", "include=external.conf\n", "rtx.a=1\0\n", "rtx.a=../other\n", "rtx.enableRaytracing=False\n", "rtx.debugView.debugViewIdx=1\n" })
                EnhancedRefuses(() => EnhancedEdition.ValidateConfig(Encoding.UTF8.GetBytes(bad)), "unsafe or ambiguous RTX config rejected");
            foreach (Action<XElement> change in new Action<XElement>[] {
                x => x.SetAttributeValue("bridgeNativeSha256", new string('0', 64)),
                x => x.Elements().First().SetAttributeValue("id", "../outside"),
                x => x.Add(new XElement(x.Elements().First())), x => x.SetAttributeValue("unknown", "1") }) {
                XElement altered = new XElement(certificate); change(altered); File.WriteAllText(marker, altered.ToString());
                EnhancedRefuses(() => EnhancedEdition.Read(package), "malformed Enhanced metadata refuses");
            }
            File.WriteAllText(marker, "<!DOCTYPE EnhancedEdition [<!ENTITY x SYSTEM 'file:///C:/enhanced-fixture-never-exists'>]><EnhancedEdition>&x;</EnhancedEdition>");
            EnhancedRefuses(() => EnhancedEdition.Read(package), "Enhanced XML external entity never resolves");
            File.WriteAllText(marker, certificate.ToString());
            File.WriteAllText(Path.Combine(package, "remix-compatibility-trial.json"), "{}");
            EnhancedRefuses(() => new LauncherPaths(package, Path.Combine(root, "l"), Path.Combine(root, "d")), "Lab and Enhanced markers cannot be combined");
            File.Delete(marker);
            LauncherPaths lab = new LauncherPaths(package, Path.Combine(root, "l"), Path.Combine(root, "d"));
            Check(lab.RemixTrial && !lab.Enhanced && lab.Saves.EndsWith(@"My Games\B&W Remix Lab"), "experimental Lab behavior remains isolated");
            File.Delete(Path.Combine(package, "remix-compatibility-trial.json")); File.WriteAllText(marker, certificate.ToString());
            string mind = Path.Combine(game, "Scripts/CreatureMind"); Directory.CreateDirectory(mind);
            File.WriteAllText(Path.Combine(mind, "C1234.erc"), "fixture creature mind"); File.WriteAllText(Path.Combine(mind, "PhysiqueC1234.erc"), "fixture physique");
            string save = LauncherPaths.Child(paths.Saves, "Profiles/_q/world.sav"); Directory.CreateDirectory(Path.GetDirectoryName(save)); File.WriteAllText(save, "fixture Enhanced world");
            FixtureProfiles registry = new FixtureProfiles { Current = Wide("Profile", "q", RegistryValueKind.Binary) }; registry.Data.Add("_q", FixtureProfile("_q", "C1234.erc"));
            string backup = SaveService.Backup(paths, registry, () => false, false);
            using (RestorePlan plan = SaveService.Stage(backup, paths.Staging, () => false)) {
                Check(plan.Profiles.Profiles.Count == 1 && plan.Profiles.Profiles[0].Values.Count == 13 && plan.Profiles.CreatureFiles.Count == 2, "Enhanced backup includes protected typed offline profile and referenced creature pair");
                File.WriteAllText(save, "changed fixture world"); SaveService.Restore(plan, paths, registry, () => false);
                Check(File.ReadAllText(save) == "fixture Enhanced world" && registry.Current.Kind == RegistryValueKind.Binary, "Enhanced save/profile roundtrip uses injected backend only");
                Check(!ReadEntry(backup, ProfileState.Manifest).Contains("login"), "Enhanced portable backup excludes fixture online credentials");
            }
        }
    }
}
