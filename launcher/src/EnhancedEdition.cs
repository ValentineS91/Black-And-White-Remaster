using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Xml;
using System.Xml.Linq;

namespace ReturnToEden
{
    internal sealed class DlssChoice
    {
        internal readonly int Profile;
        readonly string title;
        DlssChoice(int profile, string text) { Profile = profile; title = text; }
        public override string ToString() { return title; }
        // DLSSProfile in the pinned renderer. -1 follows the preset.
        // Keep native DLAA (5) unavailable after a 4K buffer allocation failure.
        internal static readonly DlssChoice[] All = {
            new DlssChoice(-1, "Use preset"), new DlssChoice(4, "Auto"),
            new DlssChoice(3, "Quality"),
            new DlssChoice(2, "Balanced"), new DlssChoice(1, "Performance"),
            new DlssChoice(0, "Ultra Performance")
        };
        internal static DlssChoice Find(int profile) { return All.FirstOrDefault(x => x.Profile == profile); }
        internal static bool IsOption(string line)
        {
            int split = line.IndexOf('=');
            if (split < 0) return false;
            string key = line.Substring(0, split).Trim();
            return key == "rtx.dlssPreset" || key == "rtx.upscalerType" || key == "rtx.qualityDLSS";
        }
        internal string Configure(string preset, string current)
        {
            if (Profile == -1 && current == null) return preset;
            var lines = (current ?? preset).Replace("\r\n", "\n").Split('\n').Where(x => !IsOption(x)).ToList();
            while (lines.Count > 0 && lines.Last() == "") lines.RemoveAt(lines.Count - 1);
            if (Profile == -1)
                lines.AddRange(preset.Replace("\r\n", "\n").Split('\n').Where(IsOption));
            else {
                lines.Add("rtx.dlssPreset = 2");
                lines.Add("rtx.upscalerType = 1");
                lines.Add("rtx.qualityDLSS = " + Profile.ToString(System.Globalization.CultureInfo.InvariantCulture));
            }
            return String.Join("\r\n", lines) + "\r\n";
        }
    }

    internal sealed class EnhancedPreset
    {
        internal string Id, Title, Digest;
        public override string ToString() { return Title; }
    }

    // Explicit package identity; native-image families never select the mode.
    internal sealed class EnhancedEdition
    {
        internal const string Marker = "enhanced-edition.xml";
        internal const int MaximumConfig = 65536;
        internal string NativeDigest, BridgeDigest, BaseConfigDigest, DefaultPreset;
        internal EnhancedPreset[] Presets;
        static InvalidDataException Invalid() { return new InvalidDataException("The RTX Enhanced package certificate is invalid. Keep the complete edition together."); }
        internal static bool Digest(string value)
        { return value != null && Regex.IsMatch(value, "\\A[a-f0-9]{64}\\z", RegexOptions.CultureInvariant); }
        internal static string HashFile(string path)
        { LauncherPaths.RejectLink(path); using (FileStream input = File.OpenRead(path)) using (SHA256 sha = SHA256.Create()) return BitConverter.ToString(sha.ComputeHash(input)).Replace("-", "").ToLowerInvariant(); }
        internal static EnhancedEdition Read(string package)
        {
            string file = LauncherPaths.Child(package, Marker); LauncherPaths.RejectLink(file);
            if (new FileInfo(file).Length > MaximumConfig) throw Invalid();
            XDocument xml;
            using (XmlReader reader = XmlReader.Create(file, new XmlReaderSettings { DtdProcessing = DtdProcessing.Prohibit, XmlResolver = null, MaxCharactersInDocument = MaximumConfig })) xml = XDocument.Load(reader);
            XElement root = xml.Root;
            if (root == null || root.Name != "EnhancedEdition" || (string)root.Attribute("version") != "1") throw Invalid();
            string[] names = { "version", "nativeSha256", "bridgeSha256", "bridgeNativeSha256", "baseConfigSha256", "defaultPreset" };
            if (root.Attributes().Count() != names.Length || root.Attributes().Any(a => !names.Contains(a.Name.ToString())) ||
                root.Nodes().Any(n => !(n is XElement) && !(n is XText && String.IsNullOrWhiteSpace(((XText)n).Value)))) throw Invalid();
            EnhancedEdition result = new EnhancedEdition { NativeDigest = (string)root.Attribute("nativeSha256"), BridgeDigest = (string)root.Attribute("bridgeSha256"), BaseConfigDigest = (string)root.Attribute("baseConfigSha256"), DefaultPreset = (string)root.Attribute("defaultPreset") };
            if (!Digest(result.NativeDigest) || !Digest(result.BridgeDigest) || !Digest(result.BaseConfigDigest) || (string)root.Attribute("bridgeNativeSha256") != result.NativeDigest) throw Invalid();
            List<EnhancedPreset> presets = new List<EnhancedPreset>(); HashSet<string> ids = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (XElement item in root.Elements()) {
                if (item.Name != "Preset" || item.HasElements || !String.IsNullOrWhiteSpace(item.Value) || item.Attributes().Count() != 3 || item.Attributes().Any(a => a.Name != "id" && a.Name != "title" && a.Name != "sha256")) throw Invalid();
                EnhancedPreset preset = new EnhancedPreset { Id = (string)item.Attribute("id"), Title = (string)item.Attribute("title"), Digest = (string)item.Attribute("sha256") };
                if (preset.Id == null || !Regex.IsMatch(preset.Id, "\\A[a-z][a-z0-9-]{0,23}\\z", RegexOptions.CultureInvariant) || !ids.Add(preset.Id) ||
                    String.IsNullOrWhiteSpace(preset.Title) || preset.Title.Length > 40 || preset.Title.Any(Char.IsControl) || !Digest(preset.Digest)) throw Invalid();
                presets.Add(preset);
            }
            if (presets.Count < 1 || presets.Count > 6 || !presets.Any(p => p.Id == result.DefaultPreset)) throw Invalid();
            result.Presets = presets.ToArray(); return result;
        }
        internal EnhancedPreset Find(string id) { return Presets.FirstOrDefault(p => p.Id == id); }
        internal string PresetFile(string package, EnhancedPreset preset)
        { return LauncherPaths.Child(LauncherPaths.Child(package, "enhanced-presets"), preset.Id + ".conf"); }
        internal void Validate(string package)
        {
            string native = HashFile(LauncherPaths.Child(package, "game/runblack.exe"));
            // The 4 GB switch (LargeAddress.cs) may have set the large-address flag of the known original.
            bool nativeOk = native == NativeDigest ||
                (NativeDigest == LargeAddressSwitch.OriginalSha256 && native == LargeAddressSwitch.PatchedSha256);
            if (!nativeOk ||
                HashFile(LauncherPaths.Child(package, "game/RenderBridge.asi")) != BridgeDigest ||
                HashFile(LauncherPaths.Child(package, "game/rtx.conf")) != BaseConfigDigest) throw Invalid();
            foreach (string relative in new[] { "game/d3d9.dll", "game/.trex/d3d9.dll", "game/.trex/NvRemixBridge.exe" }) {
                string file = LauncherPaths.Child(package, relative); LauncherPaths.RejectLink(file);
                if (!File.Exists(file) || new FileInfo(file).Length == 0) throw new FileNotFoundException("The RTX runtime is incomplete. Keep the complete Enhanced edition together.");
            }
            foreach (EnhancedPreset preset in Presets) {
                string file = PresetFile(package, preset);
                if (HashFile(file) != preset.Digest) throw Invalid();
                ValidateConfig(File.ReadAllBytes(file));
            }
        }
        internal static string ValidateConfig(byte[] bytes)
        {
            if (bytes.Length == 0 || bytes.Length > MaximumConfig) throw Invalid();
            string text = new UTF8Encoding(false, true).GetString(bytes);
            if (text.IndexOf('\0') >= 0) throw Invalid();
            HashSet<string> keys = new HashSet<string>(StringComparer.Ordinal);
            foreach (string line in text.Replace("\r\n", "\n").Split('\n')) {
                string value = line.Trim(); if (value.Length == 0 || value.StartsWith("#", StringComparison.Ordinal)) continue;
                int split = value.IndexOf('='); if (split < 1) throw Invalid();
                string key = value.Substring(0, split).Trim(), setting = value.Substring(split + 1).Trim();
                if (!Regex.IsMatch(key, "\\Artx\\.[A-Za-z0-9_.]+\\z", RegexOptions.CultureInvariant) || !keys.Add(key) ||
                    !Regex.IsMatch(setting, "\\A(?:True|False|[-+]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:[eE][-+]?[0-9]+)?)\\z", RegexOptions.CultureInvariant)) throw Invalid();
                double number;
                if (setting != "True" && setting != "False" && (!Double.TryParse(setting, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out number) || Double.IsInfinity(number) || Double.IsNaN(number))) throw Invalid();
                if ((key == "rtx.enableRaytracing" && setting == "False") || (key == "rtx.debugView.debugViewIdx" && setting != "0")) throw Invalid();
            }
            if (keys.Count == 0 || keys.Count > 512) throw Invalid();
            return text;
        }
        // Fixture callers inject the closed-game predicate; no registry/UI access.
        internal bool Apply(LauncherPaths paths, string id, bool reset, Func<bool> isRunning, int dlss = -1, GraphicsOptions options = null)
        {
            if (isRunning()) throw new InvalidOperationException("Exit Black & White before changing its RTX preset.");
            EnhancedPreset preset = Find(id); if (preset == null) throw Invalid();
            Validate(paths.Package);
            string receipt = Path.ChangeExtension(paths.Settings, ".rtx-preset.txt"); LauncherPaths.RejectLink(receipt);
            string user = LauncherPaths.Child(paths.Game, "user.conf"); LauncherPaths.RejectLink(user);
            DlssChoice choice = DlssChoice.Find(dlss);
            if (choice == null) throw Invalid();
            string prefix = preset.Id + "\n" + preset.Digest + "\n";
            string expected = prefix + (dlss == -1 ? "" : "dlss=" + dlss.ToString(System.Globalization.CultureInfo.InvariantCulture) + "\n");
            string previous = !reset && File.Exists(user) && File.Exists(receipt) && new FileInfo(receipt).Length <= MaximumConfig
                ? File.ReadAllText(receipt) : "";
            byte[] bytes = File.ReadAllBytes(PresetFile(paths.Package, preset));
            using (SHA256 sha = SHA256.Create()) if (BitConverter.ToString(sha.ComputeHash(bytes)).Replace("-", "").ToLowerInvariant() != preset.Digest) throw Invalid();
            string text = ValidateConfig(bytes);
            string current = null;
            Directory.CreateDirectory(Path.GetDirectoryName(paths.Settings));
            if (File.Exists(user)) {
                if (new FileInfo(user).Length > MaximumConfig) throw new InvalidDataException("The existing RTX options are too large to preserve automatically.");
                if (!reset) current = File.ReadAllText(user, new UTF8Encoding(false, true));
            }
            string owned;
            string last = previous.Split('\n').FirstOrDefault(x => x.StartsWith("owned=", StringComparison.Ordinal));
            text = (options ?? new GraphicsOptions()).Configure(text, id, dlss, current, last == null ? "" : last.Substring(6), out owned);
            expected += "owned=" + owned + "\n";
            if (Encoding.UTF8.GetByteCount(text) > MaximumConfig) throw Invalid();
            if (text == current && previous == expected) return false;
            if (isRunning()) throw new InvalidOperationException("Exit Black & White before changing its RTX preset.");
            if (File.Exists(user) && text != current) {
                string backup = Path.ChangeExtension(paths.Settings, ".rtx-before-" + DateTime.UtcNow.ToString("yyyyMMddTHHmmssfff") + "-" + Guid.NewGuid().ToString("N") + ".conf");
                LauncherPaths.RejectLink(backup); File.Copy(user, backup, false);
            }
            if (text != current) AtomicText.Write(user, text);
            AtomicText.Write(receipt, expected);
            return true;
        }
    }
}
