using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using Microsoft.Win32;

namespace ReturnToEden
{
    internal sealed class GraphicsPreset
    {
        internal readonly string Id, Title;
        internal readonly int Width, Height;
        internal GraphicsPreset(string id, string title, int width, int height)
        { Id = id; Title = title; Width = width; Height = height; }
        public override string ToString() { return Title; }
        internal static readonly GraphicsPreset[] All = {
            new GraphicsPreset("4k", "4K  ·  3840 × 2160", 3840, 2160),
            new GraphicsPreset("1440p", "1440p  ·  2560 × 1440", 2560, 1440),
            new GraphicsPreset("1080p", "1080p  ·  1920 × 1080", 1920, 1080),
            new GraphicsPreset("windowed", "Windowed  ·  1280 × 720", 1280, 720)
        };
        internal static GraphicsPreset Find(string id)
        { return All.FirstOrDefault(p => p.Id == id); }
        internal bool Fits(Rectangle bounds) { return Width <= bounds.Width && Height <= bounds.Height; }
        internal static GraphicsPreset ForDisplay(Rectangle bounds)
        { return All.FirstOrDefault(p => p.Fits(bounds)) ?? All[3]; }
    }

    internal sealed class LauncherPaths
    {
        internal readonly string Package, Game, Exe, Wrapper, User, Saves, Backups, Staging, Settings;
        internal readonly bool RemixTrial;
        internal readonly EnhancedEdition Edition;
        internal bool Enhanced { get { return Edition != null; } }
        internal LauncherPaths(string package, string local, string documents)
        {
            Package = Path.GetFullPath(package);
            Game = Child(Package, "game");
            Exe = Child(Game, "runblack.exe");
            Wrapper = Child(Game, "dxwrapper.ini");
            RemixTrial = File.Exists(Child(Package, "remix-compatibility-trial.json"));
            bool enhanced = File.Exists(Child(Package, EnhancedEdition.Marker));
            if (enhanced && RemixTrial) throw new InvalidDataException("The Enhanced edition and experimental Lab markers cannot be combined.");
            if (enhanced) Edition = EnhancedEdition.Read(Package);
            string id;
            using (SHA256 sha = SHA256.Create())
                id = BitConverter.ToString(sha.ComputeHash(Encoding.UTF8.GetBytes(Package.ToUpperInvariant())))
                    .Replace("-", "").Substring(0, 12).ToLowerInvariant();
            User = Child(Path.GetFullPath(local), Enhanced ? "BlackAndWhiteRTXRemaster" : "BlackAndWhiteReturnToEden");
            Settings = Child(Child(User, "Packages"), id + ".ini");
            Backups = Child(User, "Backups");
            Staging = Child(User, "Staging");
            Saves = Child(Child(Path.GetFullPath(documents), "My Games"), RemixTrial ? "B&W Remix Lab" : "Black & White");
        }
        // The extracted public download has this launcher in its Files folder, beside Setup's list and without the game.
        internal static string NotInstalled(string package)
        {
            string above = Path.GetDirectoryName(Path.GetFullPath(package).TrimEnd('\\'));
            return above == null || File.Exists(Path.Combine(package, "game", "runblack.exe")) || !File.Exists(Path.Combine(above, "payload.manifest"))
                ? null : "This folder holds the files that Setup installs, not the finished game.\n\nGo to the folder above and start \"Setup Black & White RTX Enhanced\". Then play from the folder you installed to.";
        }
        internal static string Child(string root, string relative)
        {
            if (String.IsNullOrWhiteSpace(relative) || Path.IsPathRooted(relative))
                throw new InvalidDataException("An invalid folder was requested.");
            string full = Path.GetFullPath(Path.Combine(root, relative));
            if (!full.StartsWith(Path.GetFullPath(root).TrimEnd(Path.DirectorySeparatorChar) +
                Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("A folder points outside its expected location.");
            return full;
        }
        internal static void RejectLink(string path)
        {
            ReparsePath.RejectLink(path);
        }
        internal void ValidatePackage()
        {
            RejectLink(Package); RejectLink(Game); RejectLink(Exe); RejectLink(Wrapper);
            if (!File.Exists(Exe) || !File.Exists(Wrapper))
                throw new FileNotFoundException("The game files are missing. Keep this launcher beside the game folder.");
            if (Enhanced) Edition.Validate(Package);
        }
        internal string Log(string message)
        {
            string log = Child(User, "launcher.log");
            try {
                Directory.CreateDirectory(User);
                File.AppendAllText(log, DateTimeOffset.Now.ToString("o") + " " + message + Environment.NewLine);
            } catch { /* A log failure must not mask a useful user-facing error. */ }
            return log;
        }
    }

    internal sealed class UserSettings
    {
        internal string PresetId, Display, RtxPreset;
        internal bool ResetRtxPreset;
        public bool FullscreenScale { get; set; }
        private bool lockCursor = true;
        public bool LockCursor { get { return lockCursor; } set { lockCursor = value; } }
        private int alignment;
        public int Alignment { get { return alignment; } set { alignment = Math.Max(-100, Math.Min(100, value)); } }
        public bool MatchLocalWeather { get; set; }
        // Enhanced only. Test packages start at 2 GB until dense terrain has passed the release checks.
#if STANDARD_TERRAIN_DEFAULT
        private bool largeAddress;
#else
        private bool largeAddress = true;
#endif
        public bool LargeAddress { get { return largeAddress; } set { largeAddress = value; } }
        private string weatherLocation = "";
        public string WeatherLocation { get { return weatherLocation; } set { weatherLocation = value == null ? "" : value.Trim(); } }
        internal int Dlss = -1;
        internal GraphicsOptions Options = new GraphicsOptions();
        internal static UserSettings Load(string path, GraphicsPreset fallback, string display)
        {
            UserSettings result = new UserSettings { PresetId = fallback.Id, Display = display };
            if (!File.Exists(path)) return result;
            LauncherPaths.RejectLink(path);
            foreach (string line in File.ReadAllLines(path)) {
                int separator = line.IndexOf('=');
                if (separator < 1) continue;
                string key = line.Substring(0, separator).Trim();
                string value = line.Substring(separator + 1).Trim();
                if (key == "Preset" && GraphicsPreset.Find(value) != null) result.PresetId = value;
                if (key == "RtxPreset" && System.Text.RegularExpressions.Regex.IsMatch(value, "\\A[a-z][a-z0-9-]{0,23}\\z")) result.RtxPreset = value;
                int profile;
                if (key == "Dlss" && Int32.TryParse(value, System.Globalization.NumberStyles.Integer,
                    System.Globalization.CultureInfo.InvariantCulture, out profile) && DlssChoice.Find(profile) != null)
                    result.Dlss = profile;
                if (key.StartsWith("rtx.", StringComparison.Ordinal)) result.Options.Load(key, value);
                if (key == "ResetRtxPreset") result.ResetRtxPreset = value == "1";
                if (key == "FullscreenScale") result.FullscreenScale = value == "1";
                if (key == "LockCursor" && (value == "0" || value == "1")) result.LockCursor = value == "1";
                int align;
                if (key == "Alignment" && Int32.TryParse(value, System.Globalization.NumberStyles.Integer,
                    System.Globalization.CultureInfo.InvariantCulture, out align) && align >= -100 && align <= 100)
                    result.Alignment = align;
                if (key == "MatchLocalWeather") result.MatchLocalWeather = value == "1";
                if (key == "LargeAddress" && (value == "0" || value == "1")) result.LargeAddress = value == "1";
                if (key == "WeatherLocation" && value.Length <= 80 && value.IndexOfAny(new[] {'\r', '\n', '\0'}) < 0)
                    result.WeatherLocation = value;
                if (key == "Display" && value.Length < 128 && value.IndexOfAny(new[] {'\r', '\n', '\0'}) < 0)
                    result.Display = value;
            }
            return result;
        }
        internal void Save(string path)
        {
            if (GraphicsPreset.Find(PresetId) == null || Display == null ||
                Display.IndexOfAny(new[] {'\r', '\n', '\0'}) >= 0 ||
                WeatherLocation.Length > 80 || WeatherLocation.IndexOfAny(new[] {'\r', '\n', '\0'}) >= 0)
                throw new InvalidDataException("The graphics selection is invalid.");
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            LauncherPaths.RejectLink(path);
            if (DlssChoice.Find(Dlss) == null) throw new InvalidDataException("The DLSS selection is invalid.");
            if (RtxPreset != null && !System.Text.RegularExpressions.Regex.IsMatch(RtxPreset, "\\A[a-z][a-z0-9-]{0,23}\\z")) throw new InvalidDataException("The RTX preset selection is invalid.");
            AtomicText.Write(path, "Preset=" + PresetId + Environment.NewLine + "Display=" + Display + Environment.NewLine +
                "FullscreenScale=" + (FullscreenScale ? "1" : "0") + Environment.NewLine +
                "LockCursor=" + (LockCursor ? "1" : "0") + Environment.NewLine +
                "Alignment=" + Alignment.ToString(System.Globalization.CultureInfo.InvariantCulture) + Environment.NewLine +
                "MatchLocalWeather=" + (MatchLocalWeather ? "1" : "0") + Environment.NewLine +
                "LargeAddress=" + (LargeAddress ? "1" : "0") + Environment.NewLine +
                "WeatherLocation=" + WeatherLocation + Environment.NewLine +
                (RtxPreset == null ? "" : "RtxPreset=" + RtxPreset + Environment.NewLine + Options.Save() +
                "Dlss=" + Dlss.ToString(System.Globalization.CultureInfo.InvariantCulture) + Environment.NewLine + "ResetRtxPreset=" + (ResetRtxPreset ? "1" : "0") + Environment.NewLine));
        }
    }

    internal static class AtomicText
    {
        internal static void Write(string path, string text)
        {
            string temporary = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try {
                File.WriteAllText(temporary, text, new UTF8Encoding(false));
                if (File.Exists(path)) File.Replace(temporary, path, null);
                else File.Move(temporary, path);
            } finally { if (File.Exists(temporary)) File.Delete(temporary); }
        }
    }

    internal static class WrapperConfiguration
    {
        // Preserve the package's tested compatibility switches, including Dd7to9.
        internal static string Update(string contents, Point position, bool borderless = false, GraphicsPreset enhancedOutput = null, bool fullscreenScale = false)
        {
            bool scaledFullscreen = fullscreenScale && !borderless;
            Dictionary<string, string> values = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) {
                { "LimitPerFrameFPS", "60" }, { "ShowFPSCounter", "0" },
                { "EnableWindowMode", "1" }, { "WindowModeBorder", (borderless || scaledFullscreen) ? "0" : "1" },
                { "FullscreenWindowMode", scaledFullscreen ? "1" : "0" }, { "SetInitialWindowPosition", "1" },
                { "InitialWindowPositionLeft", position.X.ToString(System.Globalization.CultureInfo.InvariantCulture) },
                { "InitialWindowPositionTop", position.Y.ToString(System.Globalization.CultureInfo.InvariantCulture) }
            };
            contents = UpdateSection(contents, "[d3d9]", values);
            if (enhancedOutput == null) return contents;
            // Remix can retain the desktop-sized first device for HUD coordinates
            // even after BWSetup resets the game to a smaller render target.
            return UpdateSection(contents, "[Dd7to9]", new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) {
                { "DdrawOverrideWidth", enhancedOutput.Width.ToString(System.Globalization.CultureInfo.InvariantCulture) },
                { "DdrawOverrideHeight", enhancedOutput.Height.ToString(System.Globalization.CultureInfo.InvariantCulture) }
            });
        }
        private static string UpdateSection(string contents, string heading, Dictionary<string, string> values)
        {
            List<string> lines = contents.Replace("\r\n", "\n").Split('\n').ToList();
            bool section = false, seenSection = false;
            HashSet<string> seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            int insertAt = lines.Count;
            for (int i = 0; i < lines.Count; i++) {
                string trimmed = lines[i].Trim();
                if (trimmed.StartsWith("[") && trimmed.EndsWith("]")) {
                    if (section) insertAt = i;
                    section = trimmed.Equals(heading, StringComparison.OrdinalIgnoreCase);
                    if (section) { seenSection = true; insertAt = lines.Count; }
                    continue;
                }
                if (!section || trimmed.StartsWith(";") || trimmed.StartsWith("#")) continue;
                int separator = trimmed.IndexOf('=');
                if (separator < 1) continue;
                string key = trimmed.Substring(0, separator).Trim();
                if (values.ContainsKey(key)) { lines[i] = key.PadRight(26) + " = " + values[key]; seen.Add(key); }
            }
            List<string> additions = values.Where(p => !seen.Contains(p.Key))
                .Select(p => p.Key.PadRight(26) + " = " + p.Value).ToList();
            if (!seenSection) { lines.Add(heading); lines.AddRange(additions); }
            else lines.InsertRange(insertAt, additions);
            return String.Join("\r\n", lines).TrimEnd('\r', '\n') + "\r\n";
        }
        // Keep the ordinary window settings, but release the DirectDraw size
        // when this session ends. A previous launcher may use another resolution.
        internal sealed class OutputLease
        {
            readonly LauncherPaths paths;
            readonly string persistent, applied;

            internal OutputLease(LauncherPaths paths, string persistent, string applied)
            { this.paths = paths; this.persistent = persistent; this.applied = applied; }

            static IEnumerable<int> OutputLines(IList<string> lines, string key)
            {
                bool section = false;
                for (int i = 0; i < lines.Count; i++) {
                    string line = lines[i].Trim();
                    if (line.StartsWith("[") && line.EndsWith("]"))
                        section = line.Equals(key == "LimitPerFrameFPS" ? "[d3d9]" : "[Dd7to9]", StringComparison.OrdinalIgnoreCase);
                    int separator = line.IndexOf('=');
                    if (section && separator > 0 && line.Substring(0, separator).Trim().Equals(key, StringComparison.OrdinalIgnoreCase))
                        yield return i;
                }
            }

            // Only put back entries we still own. Leave manual edits, deleted
            // keys and ambiguous duplicates intact, including any other section.
            string Merge(string current)
            {
                if (current == applied) return persistent;
                string[] before = persistent.Split('\n'), during = applied.Split('\n');
                List<string> now = current.Split('\n').ToList();
                foreach (string key in new[] { "DdrawOverrideWidth", "DdrawOverrideHeight", "LimitPerFrameFPS" }) {
                    int[] original = OutputLines(before, key).ToArray();
                    int[] set = OutputLines(during, key).ToArray();
                    int[] found = OutputLines(now, key).ToArray();
                    if (found.Length != set.Length) continue;
                    for (int i = found.Length - 1; i >= 0; i--) {
                        if (now[found[i]].TrimEnd('\r') != during[set[i]].TrimEnd('\r')) continue;
                        if (original.Length == 0) now.RemoveAt(found[i]);
                        else now[found[i]] = before[original[i]].TrimEnd('\r') + (now[found[i]].EndsWith("\r") ? "\r" : "");
                    }
                }
                return String.Join("\n", now);
            }

            internal bool Restore()
            {
                try {
                    LauncherPaths.RejectLink(paths.Package);
                    LauncherPaths.RejectLink(paths.Game);
                    LauncherPaths.RejectLink(paths.Wrapper);
                    using (var input = new FileStream(paths.Wrapper, FileMode.Open, FileAccess.Read, FileShare.Read | FileShare.Delete))
                    using (var bytes = new MemoryStream()) {
                        input.CopyTo(bytes);
                        string current = new UTF8Encoding(false, true).GetString(bytes.ToArray());
                        string restored = Merge(current);
                        if (restored != current) AtomicText.Write(paths.Wrapper, restored);
                    }
                    return true;
                } catch (Exception e) {
                    paths.Log("Display override cleanup failed: " + e.GetType().Name);
                    return false;
                }
            }
        }

        internal static OutputLease Apply(LauncherPaths paths, Point position, GraphicsPreset preset, bool fullscreenScale = false, GraphicsOptions options = null)
        {
            paths.ValidatePackage();
            Directory.CreateDirectory(Path.GetDirectoryName(paths.Settings));
            string original = Path.ChangeExtension(paths.Settings, ".dxwrapper-original.ini");
            if (!File.Exists(original)) File.Copy(paths.Wrapper, original, false);
            string before = File.ReadAllText(paths.Wrapper);
            string persistent = Update(before, position, preset.Id == "4k", null, fullscreenScale);
            string after = paths.Enhanced ? Update(persistent, position, preset.Id == "4k", preset, fullscreenScale) : persistent;
            // The legacy 60 FPS cap precedes the DXVK limiter. Lift it only
            // for the active Enhanced session, inside the same restore lease.
            if (paths.Enhanced && options != null && options.ReleaseWrapperLimit)
                after = UpdateSection(after, "[d3d9]", new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) {
                    { "LimitPerFrameFPS", "0" }
                });
            var lease = persistent == after ? null : new OutputLease(paths, persistent, after);
            if (before != after) AtomicText.Write(paths.Wrapper, after);
            return lease;
        }
    }

    internal static class GameSession
    {
        internal const string SetupKey = @"Software\Lionhead Studios Ltd\Black & White\BWSetup";
        internal static bool IsRunning()
        {
            Process[] processes = Process.GetProcessesByName("runblack");
            try { return processes.Any(p => !p.HasExited); }
            finally { foreach (Process process in processes) process.Dispose(); }
        }
        internal static Dictionary<string, int> GraphicsValues(GraphicsPreset preset, bool rendererFullscreen = false)
        {
            return new Dictionary<string, int> {
                { "FullScreen", rendererFullscreen ? 1 : 0 }, { "ScreenW", preset.Width }, { "ScreenH", preset.Height },
                { "ScreenD", 32 }, { "detailidx", 4 }, { "VSync", 1 }
            };
        }
        internal static byte[] EnhancedHardwareGuid()
        { return new Guid("f5049e78-4861-11d2-a407-00a0c90629a8").ToByteArray(); }
        internal static Process Start(LauncherPaths paths, GraphicsPreset preset, Rectangle workingArea, out EnhancedSelectorLease selectors, out WrapperConfiguration.OutputLease output, string rtxPreset = null, bool resetRtxPreset = false, int dlss = -1, bool fullscreenScale = false, GraphicsOptions options = null, bool lockCursor = true, bool matchLocalWeather = false, bool? largeAddress = null, Action<string> notice = null)
        {
            selectors = null; output = null;
            paths.ValidatePackage();
            if (IsRunning()) throw new InvalidOperationException("Black & White is already running.");
            // 4 GB switch (LargeAddress.cs): null leaves runblack.exe as it is. A failure keeps the game runnable
            // and gives the player one line; the package check below accepts either version of the file.
            if (paths.Enhanced && largeAddress.HasValue) {
                string line = LargeAddressSwitch.Apply(paths.Exe, largeAddress.Value, LauncherPaths.Child(paths.User, "Originals"), message => paths.Log(message));
                if (line != null && notice != null) notice(line);
                paths.ValidatePackage();
            }
            string enhancedRtxConfig = null;
            string enhancedBridgePin = null;
            if (paths.Enhanced) {
                enhancedRtxConfig = LauncherPaths.Child(paths.Game, "rtx.conf");
                if (enhancedRtxConfig.IndexOfAny(new[] { ',', '\r', '\n' }) >= 0)
                    throw new InvalidDataException("The Enhanced game folder cannot contain commas or line breaks.");
                string bridgePath = LauncherPaths.Child(paths.Game, "RenderBridge.asi");
                long bridgeLength = new FileInfo(bridgePath).Length;
                if (bridgeLength <= 0 || bridgeLength > 16 * 1024 * 1024)
                    throw new InvalidDataException("The RTX Enhanced bridge size is invalid.");
                enhancedBridgePin = bridgeLength.ToString(System.Globalization.CultureInfo.InvariantCulture) + ":" + paths.Edition.BridgeDigest;
            }
            Point position = fullscreenScale
                ? new Point(workingArea.Left, workingArea.Top)
                : new Point(Math.Max(workingArea.Left, workingArea.Left + (workingArea.Width - preset.Width) / 2),
                    Math.Max(workingArea.Top, workingArea.Top + (workingArea.Height - preset.Height - 40) / 2));
            var effectiveOptions = options ?? new GraphicsOptions();
            if (paths.Enhanced) paths.Edition.Apply(paths, rtxPreset ?? paths.Edition.DefaultPreset, resetRtxPreset, IsRunning, dlss, effectiveOptions);
            output = WrapperConfiguration.Apply(paths, position, preset, fullscreenScale, effectiveOptions);
            using (RegistryKey user = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry32))
            using (RegistryKey settings = user.CreateSubKey(SetupKey))
                {
                foreach (KeyValuePair<string, int> value in GraphicsValues(preset, paths.RemixTrial || paths.Enhanced))
                    settings.SetValue(value.Key, value.Value, RegistryValueKind.DWord);
            }
            Process process = new Process { StartInfo = new ProcessStartInfo {
                FileName = paths.Exe, WorkingDirectory = paths.Game, Arguments = "-NOINETCONN",
                UseShellExecute = false
            }};
            try {
                if (paths.Enhanced) {
                    var env = process.StartInfo.EnvironmentVariables;
                    env.Remove("DXVK_CONFIG_FILE");
                    env.Remove("DXVK_USE_CONF_FOR_EXE");
                    env.Remove("DXVK_DUMP_SCREENSHOT_FRAME");
                    env["DXVK_RTX_CONFIG_FILE"] = enhancedRtxConfig;
                    env.Remove("RTX_PREWARM_ALL_VARIANTS");
                    env.Remove("BW_SERIAL_USD");
                    effectiveOptions.ApplyEnvironment(env, rtxPreset);
                    string pin = GraphicsOptions.RuntimePin(paths.Game);
                    env["BW_DLFG_RUNTIME_V1"] = pin;
                    if (pin == "") paths.Log("Frame generation unavailable. The matching NVIDIA library is missing or changed.");
                    env["BW_TERRAIN_COMBINED_ASI_PIN_V1"] = enhancedBridgePin;
                    env["BW_TERRAIN_PRIMARY_PBR_V1"] = "0";
                    env["BW_TERRAIN_PRIMARY_MIXED_V1"] = "0";
                    env["BW_TERRAIN_OWNED_NORMAL_V1"] = "0";
                    env["BW_TERRAIN_OWNED_DETAIL_V1"] = "0";
                    env["BW_TERRAIN_OWNED_POM_V1"] = "0";
                    env["BW_LOCK_CURSOR"] = lockCursor ? "1" : "0";
                    env["BW_REAL_WEATHER"] = matchLocalWeather ? "1" : "0";
                }
                if (paths.Enhanced) selectors = new EnhancedSelectorLease(new WindowsEnhancedSelectorStore(), message => paths.Log(message));
                Func<Process> start = () => {
                    if (!process.Start()) throw new InvalidOperationException("The game could not be started.");
                    return process;
                };
                if (selectors == null) start(); else selectors.Start(start);
            } catch { process.Dispose(); throw; }
            paths.Log("Process started: pid=" + process.Id + ", resolution=" + preset.Width + "x" + preset.Height +
                ". Process creation does not establish gameplay or rendering verification.");
            return process;
        }
    }
}
