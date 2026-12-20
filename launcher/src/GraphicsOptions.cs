using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;

namespace ReturnToEden
{
    // Only fixed choices can pass from a preference file into the renderer.
    internal sealed class GraphicsOption
    {
        internal readonly string Group, Caption, Key, Help;
        internal readonly string[] Warnings;
        internal string Parent, EnvironmentKey;
        internal bool DefaultOn = true;
        public override string ToString() { return Caption; }
        internal readonly string[] Names, Values;
        internal GraphicsOption(string group, string caption, string key,
            string help, string names = "Preset|On|Off", string values = "|True|False")
        {
            Group = group; Help = help; Caption = caption; Key = "rtx." + key;
            Names = names.Split('|'); Values = values.Split('|');
            if (Names.Length != Values.Length || Values.Distinct().Count() != Values.Length) throw new ArgumentException(key);
            Warnings = Enumerable.Repeat("", Values.Length).ToArray();
        }
        internal GraphicsOption Warn(string values, string message)
        {
            foreach (var value in values.Split('|')) Warnings[Array.IndexOf(Values, value)] = message;
            return this;
        }
        internal GraphicsOption Requires(string parent, bool defaultOn = true)
        {
            Parent = "rtx." + parent; DefaultOn = defaultOn; return this;
        }
        internal GraphicsOption ViaEnvironment(string variable)
        {
            EnvironmentKey = variable; return this;
        }
    }

    internal sealed class GraphicsOptions
    {
        internal const string FrameRuntime = "8d59d49b36410dd6b62fef2503a5871d347415bd85d943fa0848563a95dd50c7";
        internal static string RuntimePin(string game)
        {
            string library = LauncherPaths.Child(game, ".trex/nvngx_dlssg.dll");
            return File.Exists(library) && EnhancedEdition.HashFile(library) == FrameRuntime ? FrameRuntime : "";
        }

        internal static readonly GraphicsOption[] All = AdvancedCatalog.Create();
        static readonly Dictionary<string,GraphicsOption> ByKey = All.ToDictionary(o => o.Key);
        internal string TerrainRange { get { return Value(ByKey["rtx.bwTerrainTextureRange"]); } }
        internal bool IsNonDlssUpscaler()
        {
            string u = Value(ByKey["rtx.upscalerType"]);
            return u == "4" || u == "3" || u == "2" || u == "0";
        }
        internal bool IsLiteRt(string preset)
        {
            string v = Value(ByKey["rtx.bwLiteRt"]);
            return v == "" ? preset == "lite-rt" : (v == "1" || v == "2");
        }
        internal static readonly HashSet<string> PresetAffectedKeys = new HashSet<string>(StringComparer.Ordinal) {
            "rtx.bwLiteRt",
            "rtx.pathMaxBounces",
            "rtx.enableSecondaryBounces",
            "rtx.enablePSRR",
            "rtx.enablePSTR",
            "rtx.enableDirectTranslucentShadows",
            "rtx.enableDirectAlphaBlendShadows",
            "rtx.enableIndirectTranslucentShadows",
            "rtx.enableIndirectAlphaBlendShadows",
            "rtx.postfx.enable",
            "rtx.rayreconstruction.model"
        };
        internal bool Generation { get { return !IsNonDlssUpscaler() && Value(ByKey["rtx.dlfg.enable"]) == "True"; } }
        internal bool ReleaseWrapperLimit { get { return true; } }
        internal int ResetPresetSettings()
        {
            int count = 0;
            foreach (var o in All) {
                if (!PresetAffectedKeys.Contains(o.Key)) continue;
                if (Index(o) != 0) count++;
                Select(o, 0);
            }
            return count;
        }
        internal int Changed { get { return All.Count(o => Index(o) != 0); } }
        internal static string WarningsText(int n) { return n + (n == 1 ? " warning" : " warnings"); }
        internal int RiskCount(string preset) { return All.Count(o => Warning(o, preset) != ""); }
        internal string Value(GraphicsOption o) { return o.Values[Index(o)]; }

        // Preferences stay intact while a parent is off. Both the preview and
        // writer resolve the same dependencies, including preset-specific ones.
        internal string DisabledReason(GraphicsOption o, string preset)
        {
            if (IsNonDlssUpscaler() && (o.Key == "rtx.enableRayReconstruction" || o.Key == "rtx.rayreconstruction.model" || o.Key == "rtx.dlfg.enable"))
                return "Select Auto or DLSS upscaler on an NVIDIA RTX GPU to use this setting. Your selection is remembered.";
            if (IsLiteRt(preset) && (o.Key == "rtx.pathMaxBounces" || o.Key == "rtx.enableSecondaryBounces" ||
                o.Key == "rtx.enableIndirectTranslucentShadows" || o.Key == "rtx.enableIndirectAlphaBlendShadows"))
                return "Turn off Lite RT lighting to adjust multi-bounce indirect settings. Your selection is remembered.";
            if (Generation && (o.Key == "rtx.enableVsync" || o.Key == "rtx.bwFrameLimit"))
                return "Turn off frame generation to change this. Your selection is remembered.";
            if (o.Parent == null) return "";
            var parent = ByKey[o.Parent];
            string reason = DisabledReason(parent, preset);
            if (reason.Length != 0) return reason;
            var value = Value(parent);
            bool enabled = value == "" ? (parent.Key == "rtx.postfx.enable" ?
                preset != "performance" && preset != "balanced" : o.DefaultOn) : value != "False" && value != "0";
            return enabled ? "" : "Enable " + parent.Caption + " to use this setting. Your selection is remembered.";
        }
        internal string Warning(GraphicsOption o, string preset)
        {
            if (DisabledReason(o, preset) != "") return "";
            if (o.Key == "rtx.reflexMode" && Generation && Value(o) == "0") return "";
            if (o.Key == "rtx.pathMaxBounces" && preset == "ultra" && Value(o) == "4") return "";
            if (o.Key == "rtx.pathMaxBounces" && preset == "ultra" && (Value(o) == "2" || Value(o) == "3"))
                return "Fewer bounces than Ultra can darken indirect lighting in temples and shadows.";
            return o.Warnings[Index(o)];
        }
        internal string Display(GraphicsOption o, string preset)
        {
            if (Generation && o.Key == "rtx.enableVsync") return "Off";
            if (Generation && o.Key == "rtx.reflexMode" && Value(o) == "0") return "On";
            if (DisabledReason(o, preset) != "") return "Inactive";
            return o.Names[Index(o)];
        }
        internal void ApplyEnvironment(System.Collections.Specialized.StringDictionary env, string preset)
        {
            var overlay = new List<string>();
            foreach (var o in All) {
                if (o.EnvironmentKey == null || DisabledReason(o, preset) != "" || Value(o) == "") continue;
                if (o.EnvironmentKey == "DXVK_HUD") {
                    if (Value(o) != "0") overlay.Add(Value(o));
                } else env[o.EnvironmentKey] = Value(o);
            }
            // The renderer falls back to dxvk.conf on an empty value.
            env["DXVK_HUD"] = overlay.Count == 0 ? "0" : String.Join(",", overlay);
        }
        readonly Dictionary<string,int> picks = new Dictionary<string,int>();
        internal int Index(GraphicsOption opt) { int n; return picks.TryGetValue(opt.Key, out n) ? n : 0; }
        internal void Select(GraphicsOption opt, int index)
        {
            if (index < 0 || index >= opt.Values.Length) throw new InvalidDataException("Invalid graphics option.");
            picks[opt.Key] = index;
        }
        internal GraphicsOptions Clone()
        {
            var result = new GraphicsOptions();
            foreach (var opt in All) result.Select(opt, Index(opt));
            return result;
        }
        internal void Load(string key, string value)
        {
            GraphicsOption opt;
            if (!ByKey.TryGetValue(key, out opt)) return;
            if (key == "rtx.bwFrameLimit" && value == "0") value = "";
            int n = Array.IndexOf(opt.Values, value);
            if (n >= 0) Select(opt, n);
        }
        internal string Save()
        {
            return String.Concat(All.Select(o => o.Key + "=" + o.Values[Index(o)] + Environment.NewLine));
        }
        internal string Describe(string preset)
        {
            return String.Concat(All.Where(o => Value(o) != "" && DisabledReason(o, preset) == "").Select(o =>
                o.Caption + "   " + Display(o, preset) + Environment.NewLine));
        }
        internal static string Key(string line)
        {
            int split = line.IndexOf('=');
            return split < 1 ? "" : line.Substring(0, split).Trim().TrimStart('\ufeff');
        }
        internal string Configure(string preset, string id, int dlss, string current, string previous, out string owned)
        {
            var lines = DlssChoice.Find(dlss).Configure(preset, null).Replace("\r\n", "\n").Split('\n')
                .Where(x => Key(x) != "").ToList();
            // RC1 used High twice, with a different DLSS setting. Use Remix Ultra for Ultra.
            if (id == "ultra") {
                lines.RemoveAll(x => Key(x) == "rtx.graphicsPreset");
                lines.Add("rtx.graphicsPreset = 0");
            }
            var overrides = new Dictionary<string,string>();
            foreach (var o in All) {
                if (o.EnvironmentKey != null || DisabledReason(o, id) != "") continue;
                string v = o.Values[Index(o)];
                if (v != "") overrides[o.Key] = v;
            }
            overrides["rtx.dlfg.maxInterpolatedFrames"] = "1";
            if (IsNonDlssUpscaler()) {
                string u = Value(ByKey["rtx.upscalerType"]);
                overrides["rtx.dlssPreset"] = "2";
                overrides["rtx.enableRayReconstruction"] = "False";
                overrides["rtx.dlfg.enable"] = "False";
                bool low = id == "performance" || id == "lite-rt";
                if (u == "4") {
                    overrides["rtx.xess.preset"] = dlss == 0 ? "0" : dlss == 1 ? "1" : dlss == 2 ? "2" : dlss == 3 ? "3" : (low ? "1" : "2");
                } else if (u == "3") {
                    overrides["rtx.taauPreset"] = dlss == 0 ? "0" : dlss == 1 ? "1" : dlss == 2 ? "2" : dlss == 3 ? "3" : (low ? "1" : "2");
                } else if (u == "2") {
                    overrides["rtx.nisPreset"] = (dlss == 0 || dlss == 1) ? "0" : dlss == 3 ? "2" : (low ? "0" : "1");
                }
            }
            if (Generation) {
                if (overrides["rtx.reflexMode"] == "0") overrides["rtx.reflexMode"] = "1";
                overrides["rtx.enableVsync"] = "0";
            }
            lines.RemoveAll(x => overrides.ContainsKey(Key(x)));
            lines.AddRange(overrides.OrderBy(x => x.Key, StringComparer.Ordinal).Select(x => x.Key + " = " + x.Value));
            var keys = new HashSet<string>(lines.Select(Key), StringComparer.Ordinal);
            owned = String.Join(",", keys.OrderBy(x => x, StringComparer.Ordinal));
            // Only relinquish keys actually previously owned by this launcher.
            // Ignore forged/unknown receipt entries. Clear stale DLSS when following a preset.
            var allowed = new HashSet<string>(All.Where(o => o.EnvironmentKey == null).Select(o => o.Key));
            allowed.Add("rtx.bwLiteRt");
            allowed.Add("rtx.xess.preset");
            allowed.Add("rtx.taauPreset");
            allowed.Add("rtx.nisPreset");
            allowed.Add("rtx.dlfg.maxInterpolatedFrames");
            foreach (string key in previous.Split(',')) if (allowed.Contains(key)) keys.Add(key);
            if (current != null) {
                var keep = current.Replace("\r\n", "\n").Split('\n')
                    .Where(x => !keys.Contains(Key(x)) && !DlssChoice.IsOption(x)).ToList();
                while (keep.Count > 0 && keep.Last().Length == 0) keep.RemoveAt(keep.Count-1);
                lines.InsertRange(0, keep);
            }
            return String.Join("\r\n", lines) + "\r\n";
        }
    }
}
