using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;

namespace ReturnToEden
{
    // Read-only feedback for one owned launch. Evidence here never authorises
    // a launch or changes the bridge's independent admission checks.
    internal sealed class EnhancedStartup
    {
        const string Prefix = "terrain-live-metadata-v6-";
        const int Limit = 16384;
        static readonly Regex Event = new Regex(
            @"^\{""tid"":\d+,""qpc"":\d+,""event"":""(entry-refused|bootstrap-refused|bootstrap-installed)""(?:,""reason"":""([a-zA-Z0-9_-]{1,80})"")?[,}]", RegexOptions.CultureInvariant);
        readonly string game;
        readonly HashSet<string> prior = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        readonly bool snapshot;
        string current, reason, lastReport;
        internal string State { get; private set; }

        internal EnhancedStartup(string directory)
        {
            game = directory;
            State = "pending";
            try { oldHeader = Header(RendererFile()); } catch (Exception) { oldHeader = null; }
            try {
                // EntryAdmission.cpp uses CREATE_NEW, trying up to 63 extra
                // suffixes after PID reuse. Last-write times can lag until exit.
                foreach (string path in Directory.EnumerateFiles(game, Prefix + "*.jsonl"))
                    prior.Add(Path.GetFileName(path));
                snapshot = true;
            } catch (Exception) { State = "unavailable"; }
        }

        void Read(int pid)
        {
            if (!snapshot || State == "installed" || Refused) return;
            if (current == null) {
                string stem = Prefix + pid.ToString(CultureInfo.InvariantCulture);
                for (int i = 0; i < 64; i++) {
                    string name = stem + (i == 0 ? "" : "-" + i.ToString(CultureInfo.InvariantCulture)) + ".jsonl";
                    if (!prior.Contains(name)) { current = Path.Combine(game, name); break; }
                }
            }
            if (current == null || !File.Exists(current)) return;
            if (((File.GetAttributes(game) | File.GetAttributes(current)) & FileAttributes.ReparsePoint) != 0) {
                State = "unavailable"; return;
            }
            // OpenLog shares reads while the native game still owns a write handle.
            byte[] bytes = new byte[Limit];
            int count = 0;
            using (FileStream input = new FileStream(current, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) {
                int n;
                while (count < Limit && (n = input.Read(bytes, count, Limit - count)) > 0) count += n;
            }
            string[] lines = Encoding.ASCII.GetString(bytes, 0, count).Split('\n');
            State = count == 0 ? "pending" : "initialising";
            // Ignore the unterminated tail, even when the writer has already
            // emitted the event name. Retry transient read errors next tick.
            for (int i = 0; i < lines.Length - 1; i++) {
                if (!lines[i].TrimEnd('\r').EndsWith("}", StringComparison.Ordinal)) continue;
                Match m = Event.Match(lines[i]);
                if (!m.Success) continue;
                if (m.Groups[1].Value == "bootstrap-installed") State = "installed";
                else {
                    State = m.Groups[1].Value;
                    reason = m.Groups[2].Value;
                    return;
                }
            }
        }

        // Remix truncates this file at launch. Only follow a new timestamped
        // game header. LastWriteTime can lag for the life of the open writer.
        string RendererFile()
        {
            string path = game;
            foreach (string part in new[] { "rtx-remix", "logs", "remix-dxvk.log" }) {
                path = Path.Combine(path, part);
                if (!File.Exists(path) && !Directory.Exists(path)) return null;
                if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0) return null;
            }
            return path;
        }

        static string Header(string file)
        {
            if (file == null) return "";
            byte[] bytes = new byte[128];
            using (var f = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) {
                string line = Encoding.ASCII.GetString(bytes, 0, f.Read(bytes, 0, bytes.Length));
                int end = line.IndexOf('\n');
                return end == -1 ? "" : line.Substring(0, end).TrimEnd('\r');
            }
        }

        string oldHeader, rendererHeader, tail = "", groups;
        long offset;
        bool compiling, assets, traced, rr, fg, fgUnavailable, stopped;
        void Progress()
        {
            if (stopped || oldHeader == null) return;
            string file = RendererFile();
            if (file == null) return;
            if (rendererHeader == null) {
                string header = Header(file);
                if (header == oldHeader || !Regex.IsMatch(header, @"^\[\d\d:\d\d:\d\d\.\d\d\d\]\s+info:\s+Game: runblack\.exe$")) return;
                rendererHeader = header;
            }
            using (var f = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) {
                if (f.Length < offset || offset >= 4194304) { stopped = true; return; }
                if (f.Length == offset) return;
                f.Position = offset;
                var bytes = new byte[65536];
                int count = f.Read(bytes, 0, bytes.Length);
                offset += count;
                string[] lines = (tail + Encoding.ASCII.GetString(bytes, 0, count)).Split('\n');
                tail = lines[lines.Length - 1];
                if (tail.Length > Limit) tail = "";
                for (int i = 0; i + 1 < lines.Length; i++) {
                    string line = lines[i];
                    if (line.Contains("[BW-loading] mesh groups=")) {
                        Match m = Regex.Match(line, @"mesh groups=(\d{1,6}) ");
                        if (m.Success) groups = m.Groups[1].Value;
                    }
                    if (line.Contains("[BW-pipeline] compile ")) compiling = true;
                    if (line.Contains("[BW-assets] replacement assets loaded in ")) assets = true;
                    if (line.Contains("[BW-loading] first traced output recorded")) traced = true;
                    if (line.Contains("[BW-ngx] RR success count=")) rr = true;
                    if (line.Contains("[BW-ngx] FG 2x submitted pairs=")) fg = true;
                    if (line.Contains("Failed to create DLFG feature") || line.Contains("NGX_VK_EVALUATE_DLSSG failed") ||
                        line.Contains("[BW-ngx] FG unavailable") || (line.Contains("[BW-graphics]") && line.Contains("fgSupported=0")))
                        fgUnavailable = true;
                }
                if (assets && traced && offset >= f.Length) stopped = true;
            }
        }

        string Feedback()
        {
            if (assets && traced) return "Black & White is running with RTX." + (rr ? " Ray Reconstruction active." : "") +
                (fgUnavailable ? " Frame generation unavailable." : fg ? " 2× frame generation active." : "");
            if (!assets && groups != null) return "Loading replacement models… " + groups + " mesh groups processed.";
            if (assets) return "Models loaded. Waiting for the first ray-traced frame…";
            if (compiling && !traced) return "Preparing RTX shaders. A first launch can take several minutes.";
            return null;
        }

        bool Refused { get { return State == "entry-refused" || State == "bootstrap-refused"; } }

        internal string Observe(int pid, double seconds, bool exited, int? exitCode, Action<string> log)
        {
            try { Read(pid); } catch (Exception) { State = "unavailable"; }
            string report = State + (String.IsNullOrEmpty(reason) ? "" : " reason=" + reason);
            if (State == "installed" && !exited && seconds < 900) {
                try { Progress(); } catch (Exception) { } // Temporary sharing violations are harmless.
                if (rendererHeader != null) report += " models=" + (groups ?? "-") + " assets=" + assets +
                    " traced=" + traced + " RR=" + rr + " FG=" + fg + " FGUnavailable=" + fgUnavailable;
            }
            if (exited) report += " exit=" + (exitCode.HasValue ? "0x" + exitCode.Value.ToString("X8") : "unknown");
            if (lastReport != report) {
                lastReport = report;
                try { log("Enhanced startup pid=" + pid + " seconds=" + seconds.ToString("F1", CultureInfo.InvariantCulture) + " " + report); }
                catch (Exception) { } // Diagnostics cannot interrupt selector recovery.
            }
            if (Refused) {
                string advice = reason == "DDRAW-IAT" ? "RTX startup failed (DDRAW-IAT)." : "The game rejected the RTX bridge.";
                return advice + (exited ? " Check the installation before playing again." : " Exit the game and check the installation.");
            }
            if (State == "installed") {
                if (!exited && seconds < 900 && Feedback() != null) return Feedback();
                if (!exited) return seconds < 30 ? "RTX bridge started. Loading the world may take a few minutes." :
                    "Black & White is running with the RTX bridge.";
                if (!exitCode.HasValue) return "The game ended, but its exit status could not be read.";
                if (exitCode.Value != 0) return "The game closed unexpectedly (0x" + exitCode.Value.ToString("X8") + "). See launcher.log.";
                return seconds < 12 ? "The game closed early after RTX startup." : "Your session has ended. Welcome back.";
            }
            if (exited) return "RTX startup unconfirmed. If you moved the game, reinstall it in a new folder.";
            if (seconds >= 90) return "Still waiting for RTX startup confirmation. The game may still be loading.";
            return State == "initialising" ? "Initialising the RTX bridge…" : "Starting Black & White and checking the RTX bridge…";
        }
    }
}
