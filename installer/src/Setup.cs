using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using System.Windows.Forms;
using Microsoft.Win32;

namespace RemasterSetup
{
/* PINNED_LISTS */
    internal sealed class ManifestEntry
    {
        internal string RelativePath;
        internal long Bytes;
        internal string Sha256;
    }

    internal sealed class PayloadManifest
    {
        internal string PackageName;
        internal string LauncherRelPath;
        internal long ZipBytes;
        internal string ZipSha256;
        internal bool Dedupe;
        internal string Archive = "zip";
        internal readonly List<ManifestEntry> Tools = new List<ManifestEntry>();
        internal readonly Dictionary<string, ManifestEntry> Files = new Dictionary<string, ManifestEntry>(StringComparer.OrdinalIgnoreCase);

        internal static bool IsDigest(string value)
        {
            return value != null && Regex.IsMatch(value, "\\A[a-f0-9]{64}\\z", RegexOptions.CultureInvariant);
        }

        internal static string NormalizeRelativePath(string rel)
        {
            if (string.IsNullOrWhiteSpace(rel))
            {
                throw new InvalidDataException("Empty relative path in manifest.");
            }
            string norm = rel.Replace('\\', '/');
            if (norm.StartsWith("/", StringComparison.Ordinal) || norm.EndsWith("/", StringComparison.Ordinal) || norm.IndexOf(':') >= 0)
            {
                throw new InvalidDataException("Unsafe absolute path in manifest: " + rel);
            }
            string[] parts = norm.Split('/');
            foreach (string part in parts)
            {
                if (part.Length == 0 || part == "." || part == "..")
                {
                    throw new InvalidDataException("Unsafe path traversal in manifest: " + rel);
                }
            }
            return norm;
        }

        internal static PayloadManifest Load(string path)
        {
            PayloadManifest m = new PayloadManifest();
            using (StreamReader reader = new StreamReader(path, new UTF8Encoding(false, true)))
            {
                string header = reader.ReadLine();
                if (header != "BWGIFT2")
                {
                    throw new InvalidDataException("Invalid manifest header (expected BWGIFT2).");
                }
                string line;
                while ((line = reader.ReadLine()) != null)
                {
                    if (line.Length == 0)
                    {
                        continue;
                    }
                    string[] parts = line.Split('\t');
                    if (parts[0] == "PACKAGE" && parts.Length == 2)
                    {
                        m.PackageName = parts[1];
                    }
                    else if (parts[0] == "LAUNCHER" && parts.Length == 2)
                    {
                        m.LauncherRelPath = NormalizeRelativePath(parts[1]);
                    }
                    else if (parts[0] == "ZIP" && parts.Length == 3)
                    {
                        m.ZipBytes = long.Parse(parts[1], CultureInfo.InvariantCulture);
                        m.ZipSha256 = parts[2].ToLowerInvariant();
                    }
                    else if (parts[0] == "ARCHIVE" && parts.Length == 2 && (parts[1] == "zip" || parts[1] == "7z" || parts[1] == "folder"))
                    {
                        m.Archive = parts[1];
                    }
                    else if (parts[0] == "TOOL" && parts.Length == 4)
                    {
                        // A helper shipped next to Setup (7z.exe / 7z.dll for an LZMA2 payload), checked before use.
                        string toolSha = parts[2].ToLowerInvariant();
                        if (!IsDigest(toolSha) || parts[3].IndexOfAny(new[] { '/', '\\', ':' }) >= 0)
                        {
                            throw new InvalidDataException("Invalid TOOL record: " + parts[3]);
                        }
                        m.Tools.Add(new ManifestEntry { RelativePath = parts[3], Bytes = long.Parse(parts[1], CultureInfo.InvariantCulture), Sha256 = toolSha });
                    }
                    else if (parts[0] == "DEDUPE" && parts.Length == 2)
                    {
                        // payload.zip holds each distinct file once; Setup recreates the other paths from a verified copy.
                        m.Dedupe = true;
                    }
                    else if (parts[0] == "FILE" && parts.Length == 4)
                    {
                        long bytes = long.Parse(parts[1], CultureInfo.InvariantCulture);
                        string sha = parts[2].ToLowerInvariant();
                        string rel = NormalizeRelativePath(parts[3]);
                        if (bytes < 0 || !IsDigest(sha))
                        {
                            throw new InvalidDataException("Invalid FILE record for: " + rel);
                        }
                        if (m.Files.ContainsKey(rel))
                        {
                            throw new InvalidDataException("Duplicate FILE record in manifest: " + rel);
                        }
                        m.Files.Add(rel, new ManifestEntry { RelativePath = rel, Bytes = bytes, Sha256 = sha });
                    }
                    else
                    {
                        throw new InvalidDataException("Unexpected manifest line: " + parts[0]);
                    }
                }
            }
            if (string.IsNullOrWhiteSpace(m.PackageName) || string.IsNullOrWhiteSpace(m.LauncherRelPath) ||
                (m.Archive != "folder" && (m.ZipBytes <= 0 || !IsDigest(m.ZipSha256))) || m.Files.Count == 0 || !m.Files.ContainsKey(m.LauncherRelPath))
            {
                throw new InvalidDataException("Incomplete BWGIFT2 manifest.");
            }
            return m;
        }
    }

    // A packaged Black & White install whose original files must come from the player's own copy.
    internal sealed class GameFilesException : Exception
    {
        internal GameFilesException(string message) : base(message) { }
    }

    internal sealed class RequiredFile
    {
        internal string Rel;
        internal bool Exact;
        internal bool Optional;
        internal long Bytes;
        internal string Sha256;
    }

    internal sealed class PatchBase
    {
        internal long Bytes;
        internal string Sha256;
        internal string Origin;
        internal readonly List<KeyValuePair<long, byte[]>> Ranges = new List<KeyValuePair<long, byte[]>>();
    }

    internal sealed class FilePatch
    {
        internal string Rel;
        internal long TargetBytes;
        internal string TargetSha256;
        internal readonly List<PatchBase> Bases = new List<PatchBase>();
    }

    // required-game-files (BWREQ1), written by Build-EnhancedPackage.py --player-game-files:
    //   FILE exact|present|optional <bytes> <sha256> <path in game folder>     copied from the player's folder
    //   PATCH <path> <target bytes> <target sha256>                    then one or more:
    //   BASE <bytes> <sha256> <origin>                                 a player file this patch applies to
    //   RANGE <offset> <hex bytes>                                     bytes written over that base
    // The player's folder is only ever read.
    internal sealed class GameRequirements
    {
        internal const string FileName = "required-game-files";
        internal string Product;
        internal readonly List<RequiredFile> Files = new List<RequiredFile>();
        internal readonly List<FilePatch> Patches = new List<FilePatch>();

        internal IEnumerable<string> AllPaths()
        {
            return Files.Select(f => f.Rel).Concat(Patches.Select(p => p.Rel));
        }

        internal static GameRequirements Load(string path)
        {
            GameRequirements r = new GameRequirements();
            HashSet<string> seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            FilePatch patch = null;
            PatchBase pbase = null;
            using (StreamReader reader = new StreamReader(path, new UTF8Encoding(false, true)))
            {
                if (reader.ReadLine() != "BWREQ1")
                {
                    throw new InvalidDataException("Invalid required-game-files header (expected BWREQ1).");
                }
                string line;
                while ((line = reader.ReadLine()) != null)
                {
                    if (line.Length == 0)
                    {
                        continue;
                    }
                    string[] p = line.Split('\t');
                    if (p[0] == "PRODUCT" && p.Length == 2)
                    {
                        r.Product = p[1];
                    }
                    else if (p[0] == "FILE" && p.Length == 5 && (p[1] == "exact" || p[1] == "present" || p[1] == "optional"))
                    {
                        RequiredFile f = new RequiredFile
                        {
                            Exact = p[1] == "exact",
                            Optional = p[1] == "optional",
                            Bytes = long.Parse(p[2], CultureInfo.InvariantCulture),
                            Sha256 = p[3].ToLowerInvariant(),
                            Rel = PayloadManifest.NormalizeRelativePath(p[4])
                        };
                        if (f.Bytes < 0 || !PayloadManifest.IsDigest(f.Sha256) || !seen.Add(f.Rel))
                        {
                            throw new InvalidDataException("Invalid or duplicate FILE record in required-game-files: " + p[4]);
                        }
                        r.Files.Add(f);
                    }
                    else if (p[0] == "PATCH" && p.Length == 4)
                    {
                        patch = new FilePatch
                        {
                            Rel = PayloadManifest.NormalizeRelativePath(p[1]),
                            TargetBytes = long.Parse(p[2], CultureInfo.InvariantCulture),
                            TargetSha256 = p[3].ToLowerInvariant()
                        };
                        if (patch.TargetBytes < 0 || !PayloadManifest.IsDigest(patch.TargetSha256) || !seen.Add(patch.Rel))
                        {
                            throw new InvalidDataException("Invalid or duplicate PATCH record in required-game-files: " + p[1]);
                        }
                        r.Patches.Add(patch);
                        pbase = null;
                    }
                    else if (p[0] == "BASE" && p.Length == 4 && patch != null)
                    {
                        pbase = new PatchBase
                        {
                            Bytes = long.Parse(p[1], CultureInfo.InvariantCulture),
                            Sha256 = p[2].ToLowerInvariant(),
                            Origin = p[3]
                        };
                        if (pbase.Bytes != patch.TargetBytes || !PayloadManifest.IsDigest(pbase.Sha256))
                        {
                            throw new InvalidDataException("Invalid BASE record for " + patch.Rel + " (byte patches need equal lengths).");
                        }
                        patch.Bases.Add(pbase);
                    }
                    else if (p[0] == "RANGE" && p.Length == 3 && pbase != null)
                    {
                        long offset = long.Parse(p[1], CultureInfo.InvariantCulture);
                        string hex = p[2];
                        if (hex.Length == 0 || hex.Length % 2 != 0 || !Regex.IsMatch(hex, "\\A[0-9a-fA-F]+\\z", RegexOptions.CultureInvariant))
                        {
                            throw new InvalidDataException("Invalid RANGE bytes for " + patch.Rel);
                        }
                        byte[] data = new byte[hex.Length / 2];
                        for (int i = 0; i < data.Length; i++)
                        {
                            data[i] = byte.Parse(hex.Substring(i * 2, 2), NumberStyles.HexNumber, CultureInfo.InvariantCulture);
                        }
                        if (offset < 0 || offset + data.Length > pbase.Bytes)
                        {
                            throw new InvalidDataException("RANGE outside the file for " + patch.Rel);
                        }
                        pbase.Ranges.Add(new KeyValuePair<long, byte[]>(offset, data));
                    }
                    else
                    {
                        throw new InvalidDataException("Unexpected required-game-files line: " + p[0]);
                    }
                }
            }
            if (string.IsNullOrWhiteSpace(r.Product) || (r.Files.Count == 0 && r.Patches.Count == 0) || r.Patches.Any(x => x.Bases.Count == 0))
            {
                throw new InvalidDataException("Incomplete required-game-files.");
            }
            return r;
        }

        // A folder the user picked may be the game folder itself or one level above it (the Classic edition keeps it in game\).
        internal static string NormalizeGameDir(string dir)
        {
            if (string.IsNullOrWhiteSpace(dir))
            {
                return null;
            }
            string full = Path.GetFullPath(dir.Trim()).TrimEnd('\\', '/');
            if (File.Exists(Path.Combine(full, "runblack.exe")))
            {
                return full;
            }
            string sub = Path.Combine(full, "game");
            if (File.Exists(Path.Combine(sub, "runblack.exe")))
            {
                return sub;
            }
            return full;
        }

        // Candidate Black & White folders, most likely first. Only folders holding runblack.exe are returned.
        internal static List<string> DetectGameFolders()
        {
            List<string> candidates = new List<string>();
            const string key = @"Software\Lionhead Studios Ltd\Black & White";
            foreach (RegistryHive hive in new[] { RegistryHive.LocalMachine, RegistryHive.CurrentUser })
            {
                foreach (RegistryView view in new[] { RegistryView.Registry32, RegistryView.Registry64 })
                {
                    try
                    {
                        using (RegistryKey root = RegistryKey.OpenBaseKey(hive, view))
                        using (RegistryKey k = root.OpenSubKey(key, false))
                        {
                            string gameDir = k == null ? null : k.GetValue("GameDir") as string;
                            if (!string.IsNullOrWhiteSpace(gameDir))
                            {
                                candidates.Add(gameDir);
                            }
                        }
                    }
                    catch (Exception) { }
                }
            }
            foreach (string pf in new[] { Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86), Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles) })
            {
                if (!string.IsNullOrEmpty(pf))
                {
                    candidates.Add(Path.Combine(pf, "Lionhead Studios Ltd", "Black & White"));
                    candidates.Add(Path.Combine(pf, "EA GAMES", "Black & White"));
                    candidates.Add(Path.Combine(pf, "Black & White"));
                }
            }
            candidates.Add(@"C:\Games\Black & White");
            List<string> found = new List<string>();
            foreach (string c in candidates)
            {
                try
                {
                    string n = NormalizeGameDir(c);
                    if (n != null && File.Exists(Path.Combine(n, "runblack.exe")) && !found.Contains(n, StringComparer.OrdinalIgnoreCase))
                    {
                        found.Add(n);
                    }
                }
                catch (Exception) { }
            }
            return found;
        }

        // Every problem with the player's folder, as lines for the user. Empty when the folder can be used.
        internal List<string> Check(string gameDir)
        {
            return Examine(gameDir, null, null);
        }

        // The same check, with progress and one report entry per file: what is needed and what was found.
        internal List<string> Examine(string gameDir, Action<int, int, string> onProgress, List<string> report)
        {
            List<string> problems = new List<string>();
            int total = Files.Count + Patches.Count, done = 0;
            Action<string> step = rel =>
            {
                done++;
                if (onProgress != null && (done == total || done % 25 == 0)) onProgress(done, total, "Checking " + rel);
            };
            foreach (RequiredFile f in Files)
            {
                string p = Path.Combine(gameDir, f.Rel.Replace('/', '\\'));
                bool there = File.Exists(p);
                long size = there ? new FileInfo(p).Length : 0;
                string sha = there && f.Exact && (size == f.Bytes || report != null) ? InstallerCore.ComputeSha256(p) : null;
                string problem = !there ? (f.Optional ? null : "missing")
                    : f.Exact && (size != f.Bytes || sha != f.Sha256) ? "different version" : null;
                if (problem != null) problems.Add(problem + ": " + f.Rel);
                if (report != null) report.Add(Entry(problem, f.Rel, f.Optional ? "not needed to play" : f.Exact ? null : "any version is fine",
                    there, size, sha, new[] { new KeyValuePair<long, string>(f.Bytes, f.Sha256) }));
                step(f.Rel);
            }
            foreach (FilePatch fp in Patches)
            {
                string p = Path.Combine(gameDir, fp.Rel.Replace('/', '\\'));
                bool there = File.Exists(p);
                string sha = there ? InstallerCore.ComputeSha256(p) : null;
                string problem = !there ? "missing"
                    : sha != fp.TargetSha256 && !fp.Bases.Any(b => b.Sha256 == sha) ? "not a supported version" : null;
                if (problem != null) problems.Add(problem + ": " + fp.Rel);
                if (report != null) report.Add(Entry(problem, fp.Rel, null, there, there ? new FileInfo(p).Length : 0, sha,
                    fp.Bases.Select(b => new KeyValuePair<long, string>(b.Bytes, b.Sha256))));
                step(fp.Rel);
            }
            return problems;
        }

        private static string Entry(string problem, string rel, string note, bool there, long size, string sha,
            IEnumerable<KeyValuePair<long, string>> needed)
        {
            string line = (problem == null ? "ok" : problem.ToUpperInvariant()) + "\t" + rel + (note == null ? "" : "\t(" + note + ")");
            if (problem == null) return line;
            foreach (var n in needed) line += "\r\n\tneeded\t" + n.Key + " bytes\t" + n.Value;
            return line + (there ? "\r\n\tfound\t" + size + " bytes\t" + sha : "");
        }

        // True when this folder's game program is a version the patch knows. Quick: one file.
        internal bool KnowsProgram(string gameDir)
        {
            foreach (FilePatch fp in Patches)
            {
                string p = Path.Combine(gameDir, fp.Rel.Replace('/', '\\'));
                if (!File.Exists(p)) return false;
                string sha = InstallerCore.ComputeSha256(p);
                if (sha != fp.TargetSha256 && !fp.Bases.Any(b => b.Sha256 == sha)) return false;
            }
            return true;
        }

        internal string Explain(string gameDir, List<string> problems)
        {
            StringBuilder sb = new StringBuilder();
            sb.Append("The Black & White folder\n").Append(gameDir).Append("\nis not the version this Enhanced edition is built on:\n")
              .Append(Product).Append(".\n\n");
            foreach (string pr in problems.Take(10))
            {
                sb.Append("  ").Append(pr).Append('\n');
            }
            if (problems.Count > 10)
            {
                sb.Append("  ... and ").Append(problems.Count - 10).Append(" more.\n");
            }
            int audio = problems.Count(pr => pr.StartsWith("missing: Audio/", StringComparison.OrdinalIgnoreCase));
            if (audio > 0)
            {
                sb.Append("\nThe original installer leaves the music on the disc. Copy the Audio folder from your Black & White disc into that folder (choose Yes if Windows asks to merge).\n");
            }
            sb.Append(audio == problems.Count ? "\nThen run Setup again."
                : "\nInstall the official patches 1.1 and 1.2 and then the unofficial patch 1.42 into that folder, or choose another folder, and run Setup again.");
            sb.Append(" Nothing was installed and your Black & White folder was not changed.");
            return sb.ToString();
        }

        private static string CopyVerified(string src, string dst, byte[] buffer)
        {
            using (FileStream input = new FileStream(src, FileMode.Open, FileAccess.Read, FileShare.Read))
            using (FileStream output = new FileStream(dst, FileMode.Create, FileAccess.Write, FileShare.None))
            using (SHA256 sha = SHA256.Create())
            {
                int read;
                while ((read = input.Read(buffer, 0, buffer.Length)) > 0)
                {
                    output.Write(buffer, 0, read);
                    sha.TransformBlock(buffer, 0, read, null, 0);
                }
                sha.TransformFinalBlock(new byte[0], 0, 0);
                return BitConverter.ToString(sha.Hash).Replace("-", "").ToLowerInvariant();
            }
        }

        private static string Sha(byte[] data)
        {
            using (SHA256 sha = SHA256.Create())
            {
                return BitConverter.ToString(sha.ComputeHash(data)).Replace("-", "").ToLowerInvariant();
            }
        }

        // Copies the original files into <target>\game and writes the patched ones. Returns the install-relative paths written.
        internal List<string> CopyInto(string gameDir, string fullTarget, Action<int, int, string> onProgress)
        {
            List<string> written = new List<string>();
            byte[] buffer = new byte[1024 * 1024];
            int total = Files.Count + Patches.Count;
            int done = 0;
            foreach (RequiredFile f in Files)
            {
                string src = Path.Combine(gameDir, f.Rel.Replace('/', '\\'));
                if (f.Optional && !File.Exists(src)) { done++; continue; }
                string rel = "game/" + f.Rel;
                string dst = Path.GetFullPath(Path.Combine(fullTarget, rel.Replace('/', '\\')));
                if (!dst.StartsWith(fullTarget + "\\", StringComparison.OrdinalIgnoreCase))
                {
                    throw new InvalidDataException("Copy path escaped target directory: " + rel);
                }
                Directory.CreateDirectory(Path.GetDirectoryName(dst));
                string sha = CopyVerified(src, dst, buffer);
                if (f.Exact && sha != f.Sha256)
                {
                    File.Delete(dst);
                    throw new GameFilesException("The Black & White file " + f.Rel + " changed while Setup was copying it. Close any program using the game and run Setup again.");
                }
                written.Add(rel);
                done++;
                if (onProgress != null && (done == total || done % 25 == 0))
                {
                    onProgress(done, total, rel);
                }
            }
            foreach (FilePatch fp in Patches)
            {
                string src = Path.Combine(gameDir, fp.Rel.Replace('/', '\\'));
                string rel = "game/" + fp.Rel;
                string dst = Path.GetFullPath(Path.Combine(fullTarget, rel.Replace('/', '\\')));
                if (!dst.StartsWith(fullTarget + "\\", StringComparison.OrdinalIgnoreCase))
                {
                    throw new InvalidDataException("Patch path escaped target directory: " + rel);
                }
                byte[] data = File.ReadAllBytes(src);
                string sha = Sha(data);
                if (sha != fp.TargetSha256)
                {
                    PatchBase b = fp.Bases.FirstOrDefault(x => x.Sha256 == sha && x.Bytes == data.LongLength);
                    if (b == null)
                    {
                        throw new GameFilesException("The Black & White file " + fp.Rel + " is not a supported version.");
                    }
                    foreach (KeyValuePair<long, byte[]> r in b.Ranges)
                    {
                        Buffer.BlockCopy(r.Value, 0, data, (int)r.Key, r.Value.Length);
                    }
                    if (Sha(data) != fp.TargetSha256)
                    {
                        throw new InvalidDataException("Patching " + fp.Rel + " from the " + b.Origin + " version did not give the expected file.");
                    }
                }
                Directory.CreateDirectory(Path.GetDirectoryName(dst));
                File.WriteAllBytes(dst, data);
                written.Add(rel);
                done++;
                if (onProgress != null && (done == total || done % 25 == 0))
                {
                    onProgress(done, total, rel);
                }
            }
            return written;
        }
    }

    // LZMA2 payload (payload.7z) extracted by the 7-Zip console shipped next to Setup (7z.exe + 7z.dll, GNU LGPL;
    // hashes in payload.manifest TOOL lines). The archive is listed and every name certified before anything is
    // written; after extraction every file is hashed against payload.manifest, exactly as the ZIP path does.
    internal static class SevenZip
    {
        // onPercent gets 7-Zip's own progress ("37"), for calls made with -bso0 -bsp1. Nothing is returned then.
        private static string Run(string exe, string args, out string stderr, Action<string> onPercent = null)
        {
            ProcessStartInfo psi = new ProcessStartInfo
            {
                FileName = exe,
                Arguments = args,
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                StandardOutputEncoding = new UTF8Encoding(false)
            };
            using (Process p = Process.Start(psi))
            {
                Task<string> err = p.StandardError.ReadToEndAsync();
                string output = onPercent == null ? p.StandardOutput.ReadToEnd() : "";
                if (onPercent != null)
                {
                    StringBuilder text = new StringBuilder();
                    char[] part = new char[256];
                    string last = null;
                    for (int n; (n = p.StandardOutput.Read(part, 0, part.Length)) > 0;)
                    {
                        text.Append(part, 0, n);
                        Match m = Regex.Match(text.ToString(), @"\r *([0-9]{1,3})%", RegexOptions.RightToLeft);
                        if (m.Success && m.Groups[1].Value != last) onPercent(last = m.Groups[1].Value);
                        if (text.Length > 1024) text.Remove(0, text.Length - 512);
                    }
                }
                p.WaitForExit();
                stderr = err.Result;
                if (p.ExitCode != 0)
                {
                    throw new InvalidDataException("7-Zip failed (exit " + p.ExitCode + "): " + stderr.Trim());
                }
                return output;
            }
        }

        internal static List<string> List(string exe, string archive)
        {
            string stderr;
            string output = Run(exe, "l -slt -ba -sccUTF-8 \"" + archive + "\"", out stderr);
            List<string> names = new List<string>();
            string path = null;
            bool folder = false;
            foreach (string raw in output.Split('\n'))
            {
                string line = raw.TrimEnd('\r');
                if (line.StartsWith("Path = ", StringComparison.Ordinal))
                {
                    if (path != null && !folder) names.Add(path);
                    path = line.Substring(7);
                    folder = false;
                }
                else if (line == "Folder = +" || (line.StartsWith("Attributes = ", StringComparison.Ordinal) && line.Substring(13).StartsWith("D", StringComparison.Ordinal)))
                {
                    folder = true;
                }
            }
            if (path != null && !folder) names.Add(path);
            return names;
        }

        internal static int Extract(string sourceDir, string archive, string fullTarget, PayloadManifest manifest,
                                    HashSet<string> extracted, Action<int, int, string> onProgress, int total)
        {
            string exe = Path.Combine(sourceDir, "7z.exe");
            if (!File.Exists(exe) || !File.Exists(Path.Combine(sourceDir, "7z.dll")))
            {
                throw new FileNotFoundException("7z.exe and 7z.dll must be next to Setup for payload.7z.", exe);
            }
            List<string> names = new List<string>();
            foreach (string name in List(exe, archive))
            {
                string norm = PayloadManifest.NormalizeRelativePath(name);
                if (!manifest.Files.ContainsKey(norm))
                {
                    throw new InvalidDataException("Unexpected file in payload.7z not certified by manifest: " + norm);
                }
                string dest = Path.GetFullPath(Path.Combine(fullTarget, norm.Replace('/', '\\')));
                if (!dest.StartsWith(fullTarget + "\\", StringComparison.OrdinalIgnoreCase))
                {
                    throw new InvalidDataException("Extraction path escaped target directory: " + norm);
                }
                if (names.Contains(norm, StringComparer.OrdinalIgnoreCase) || extracted.Contains(norm))
                {
                    throw new InvalidDataException("Duplicate entry in payload.7z: " + norm);
                }
                names.Add(norm);
            }
            if (onProgress != null) onProgress(0, total, "Unpacking payload.7z ...");
            string stderr;
            Run(exe, "x -y -aoa -sccUTF-8 -bso0 -bsp1 -mmt=on -o\"" + fullTarget + "\" \"" + archive + "\"", out stderr,
                percent => { if (onProgress != null) onProgress(0, total, "Unpacking payload.7z, " + percent + "% ..."); });

            int verified = 0;
            string failure = null;
            object gate = new object();
            Parallel.ForEach(names, new ParallelOptions { MaxDegreeOfParallelism = Math.Max(1, Math.Min(8, Environment.ProcessorCount / 2)) }, norm =>
            {
                ManifestEntry expected = manifest.Files[norm];
                string dest = Path.Combine(fullTarget, norm.Replace('/', '\\'));
                bool ok = File.Exists(dest) && new FileInfo(dest).Length == expected.Bytes && InstallerCore.ComputeSha256(dest) == expected.Sha256;
                lock (gate)
                {
                    if (!ok)
                    {
                        if (File.Exists(dest)) File.Delete(dest);
                        if (failure == null) failure = norm;
                        return;
                    }
                    extracted.Add(norm);
                    verified++;
                    if (onProgress != null && (verified % 25 == 0 || verified == names.Count))
                    {
                        onProgress(verified, total, norm);
                    }
                }
            });
            if (failure != null)
            {
                throw new InvalidDataException("SHA-256 or size verification failed for: " + failure);
            }
            return verified;
        }
    }

    // The download for owners of the game: one ZIP the player extracts, so the remaster's files lie in a folder beside
    // Setup. payload.manifest certifies each one. They are only read; files it does not name are ignored.
    internal static class LooseFiles
    {
        internal const string Folder = "Files";
        internal const string Extract = "Extract the whole ZIP (right-click it and choose Extract All), then start Setup from the extracted folder.";

        // Few enough readers for a hard disk, where the download and the new game may share one drive.
        private static readonly ParallelOptions Readers = new ParallelOptions { MaxDegreeOfParallelism = Math.Max(1, Math.Min(4, Environment.ProcessorCount / 2)) };

        private static string PathOf(string sourceDir, string rel)
        {
            return Path.Combine(sourceDir, Folder + "\\" + rel.Replace('/', '\\'));
        }

        // Every certified file that is absent or has another size and, when all bytes are read, other contents.
        internal static List<string> Problems(string sourceDir, PayloadManifest manifest, bool readAll, Action<int, int, string> onProgress)
        {
            var bad = new List<string>();
            int done = 0, total = manifest.Files.Count;
            object gate = new object();
            Parallel.ForEach(manifest.Files.Values.ToArray(), Readers, file =>
            {
                bool good = false;
                try
                {
                    FileInfo info = new FileInfo(PathOf(sourceDir, file.RelativePath));
                    good = info.Exists && info.Length == file.Bytes && (!readAll || InstallerCore.ComputeSha256(info.FullName) == file.Sha256);
                }
                catch (IOException) { } // Includes a path that is too long.
                catch (UnauthorizedAccessException) { }
                lock (gate)
                {
                    if (!good) bad.Add(file.RelativePath);
                    done++;
                    if (onProgress != null && (done % 100 == 0 || done == total))
                        onProgress(done, total, "Checking the download, " + (int)(done * 100L / total) + "%");
                }
            });
            bad.Sort(StringComparer.OrdinalIgnoreCase);
            return bad;
        }

        internal static string Explain(string sourceDir, PayloadManifest manifest, List<string> bad)
        {
            if (bad.Count == 0) return null;
            bool tooLong = bad.Any(rel => PathOf(sourceDir, rel).Length >= 260);
            return bad.Count.ToString("N0", CultureInfo.CurrentCulture) + " of " + manifest.Files.Count.ToString("N0", CultureInfo.CurrentCulture) +
                " files of the download are missing or damaged in the " + Folder + " folder beside Setup, for example " + bad[0] + ".\n" +
                (tooLong ? "Windows cannot use such long folder names. Extract the ZIP to a short folder, such as C:\\Remaster, and start Setup there."
                         : Extract + " If that does not help, download it again.");
        }

        internal static int Copy(string sourceDir, string fullTarget, PayloadManifest manifest, HashSet<string> extracted,
                                 Action<int, int, string> onProgress)
        {
            int done = 0, total = manifest.Files.Count;
            Exception failure = null;
            object gate = new object();
            Parallel.ForEach(manifest.Files.Values.OrderBy(f => f.RelativePath, StringComparer.OrdinalIgnoreCase), Readers,
                () => new byte[1024 * 1024], (file, state, buffer) =>
            {
                try
                {
                    string dest = Path.GetFullPath(Path.Combine(fullTarget, file.RelativePath.Replace('/', '\\')));
                    if (!dest.StartsWith(fullTarget + "\\", StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("Copy path escaped target directory: " + file.RelativePath);
                    Directory.CreateDirectory(Path.GetDirectoryName(dest));
                    long written = 0;
                    string actual;
                    using (FileStream src = new FileStream(PathOf(sourceDir, file.RelativePath), FileMode.Open, FileAccess.Read, FileShare.Read))
                    using (FileStream dst = File.Create(dest))
                    using (SHA256 sha = SHA256.Create())
                    {
                        int read;
                        while ((read = src.Read(buffer, 0, buffer.Length)) > 0)
                        {
                            dst.Write(buffer, 0, read);
                            sha.TransformBlock(buffer, 0, read, null, 0);
                            written += read;
                        }
                        sha.TransformFinalBlock(new byte[0], 0, 0);
                        actual = BitConverter.ToString(sha.Hash).Replace("-", "").ToLowerInvariant();
                    }
                    if (written != file.Bytes || actual != file.Sha256)
                    {
                        File.Delete(dest);
                        throw new InvalidDataException("A file of the download is damaged: " + file.RelativePath + ".\n" + Extract);
                    }
                    lock (gate)
                    {
                        if (!extracted.Add(file.RelativePath)) throw new InvalidDataException("Duplicate file: " + file.RelativePath);
                        done++;
                        if (onProgress != null && (done % 25 == 0 || done == total)) onProgress(done, total, file.RelativePath);
                    }
                }
                catch (Exception e)
                {
                    lock (gate) { if (failure == null) failure = e; }
                    state.Stop();
                }
                return buffer;
            }, buffer => { });
            if (failure != null) throw new InvalidDataException(failure.Message, failure);
            return done;
        }
    }

    internal static class InstallerCore
    {
        internal const string ProductTitle = "Black & White RTX Remaster";
        internal const string UninstallerName = "Uninstall Black & White Enhanced.exe";


        internal static string ComputeSha256(string path)
        {
            using (FileStream fs = File.OpenRead(path))
            using (SHA256 sha = SHA256.Create())
            {
                return BitConverter.ToString(sha.ComputeHash(fs)).Replace("-", "").ToLowerInvariant();
            }
        }

        // For the large downloads: the same digest, reporting whole percentages as it reads.
        internal static string ComputeSha256(string path, Action<int> onPercent)
        {
            using (FileStream fs = File.OpenRead(path))
            using (SHA256 sha = SHA256.Create())
            {
                byte[] buffer = new byte[4 * 1024 * 1024];
                long length = fs.Length, done = 0;
                int read, last = -1;
                while ((read = fs.Read(buffer, 0, buffer.Length)) > 0)
                {
                    sha.TransformBlock(buffer, 0, read, null, 0);
                    done += read;
                    int percent = (int)(done * 100 / length);
                    if (percent != last && onPercent != null) onPercent(last = percent);
                }
                sha.TransformFinalBlock(new byte[0], 0, 0);
                return BitConverter.ToString(sha.Hash).Replace("-", "").ToLowerInvariant();
            }
        }

        [System.Runtime.InteropServices.DllImport("kernel32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode, SetLastError = true)]
        private static extern bool GetDiskFreeSpaceEx(string folder, out ulong available, out ulong total, out ulong free);

        internal static long AvailableBytes(string path)
        {
            DirectoryInfo parent = new DirectoryInfo(Path.GetFullPath(path));
            while (parent != null && !parent.Exists) parent = parent.Parent;
            if (parent == null) throw new IOException("Cannot find the installation drive.");
            ulong available, total, free;
            if (!GetDiskFreeSpaceEx(parent.FullName.TrimEnd('\\') + "\\", out available, out total, out free))
                throw new IOException("Cannot check free space at " + parent.FullName,
                    new System.ComponentModel.Win32Exception(System.Runtime.InteropServices.Marshal.GetLastWin32Error()));
            return (long)Math.Min(available, (ulong)long.MaxValue);
        }

        internal static long RequiredBytes(PayloadManifest manifest, GameRequirements req, string gameDir,
            string uninstaller, long extraBytes)
        {
            if (extraBytes < 0) throw new InvalidDataException("Invalid migration size.");
            checked
            {
                // Charge each final path, including recreated duplicates. Allow for file allocation,
                // directory entries, the uninstall inventory and its temporary update.
                long bytes = extraBytes + 16L * 1024 * 1024;
                foreach (ManifestEntry file in manifest.Files.Values) bytes += file.Bytes + 8192L;
                if (File.Exists(uninstaller)) bytes += new FileInfo(uninstaller).Length + 8192L;
                if (req != null)
                {
                    foreach (RequiredFile file in req.Files)
                        if (!file.Optional || File.Exists(Path.Combine(gameDir, file.Rel)))
                            bytes += new FileInfo(Path.Combine(gameDir, file.Rel)).Length + 8192L;
                    foreach (FilePatch patch in req.Patches) bytes += patch.TargetBytes + 8192L;
                }
                return bytes;
            }
        }

        internal static void CheckSpace(long needed, long available, string task)
        {
            if (available < needed)
                throw new IOException("Insufficient free space for " + task + ". Allow at least " +
                    Math.Ceiling(needed / 1000000.0).ToString("N0", CultureInfo.CurrentCulture) + " MB.");
        }

        private static void CheckDestination(string path)
        {
            if (path.Length <= 2 || Directory.GetParent(path) == null || File.Exists(path) ||
                (Directory.Exists(path) && Directory.EnumerateFileSystemEntries(path).Any()))
                throw new IOException("Choose a new or empty folder for RTX Enhanced. Keep Classic and existing installations separate.");
            for (DirectoryInfo d = new DirectoryInfo(path); d != null; d = d.Parent)
                if (d.Exists && (d.Attributes & FileAttributes.ReparsePoint) != 0)
                    throw new IOException("Choose a direct installation path without linked folders.");
        }

        private const string Marker = "INCOMPLETE.txt";

        // Folders the current installation has started and not finished. Setup never deletes them itself.
        private static string unfinishedStage, unfinishedTarget;

        // Added to every failure message. Empty when Setup stopped before writing, or after finishing the copy.
        internal static string LeftoverNote()
        {
            string note = "";
            if (unfinishedStage != null && File.Exists(Path.Combine(unfinishedStage, Marker)))
            {
                long bytes = 0;
                try { bytes = new DirectoryInfo(unfinishedStage).EnumerateFiles("*", SearchOption.AllDirectories).Sum(f => f.Length); }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
                note = "\n\nSetup left an unfinished copy here" + (bytes < 1024 * 1024 ? "" : " (" +
                    (bytes / 1073741824.0).ToString("N1", CultureInfo.CurrentCulture) + " GB)") + ":\n" + unfinishedStage +
                    "\nIt will not run and nothing needs it. You can delete that folder.";
            }
            if (unfinishedTarget != null && File.Exists(Path.Combine(unfinishedTarget, Marker)))
                note += "\n\nSetup had also started to fill the folder you chose:\n" + unfinishedTarget +
                    "\nIf nothing of your own is in it you can delete its contents, or choose another folder.";
            return note;
        }

        private static string BeginStage(string destination)
        {
            string stage = Path.Combine(Directory.GetParent(destination).FullName,
                "BW-partial-" + Guid.NewGuid().ToString("N").Substring(0, 16));
            if (Directory.Exists(stage) || File.Exists(stage)) throw new IOException("Staging folder in use.");
            Directory.CreateDirectory(stage);
            unfinishedStage = stage;
            using (var marker = OpenWarning(stage)) { WriteWarning(marker); }
            return stage;
        }

        private static StreamWriter OpenWarning(string folder)
        {
            return new StreamWriter(new FileStream(Path.Combine(folder, Marker), FileMode.CreateNew, FileAccess.Write, FileShare.Read));
        }

        private static void WriteWarning(StreamWriter marker)
        {
            marker.WriteLine("Incomplete installation. Do not launch anything in this folder.");
            marker.WriteLine("Wait for Setup and 7-Zip to exit. Retry Setup in a fresh destination.");
            marker.WriteLine("You can then delete a folder named BW-partial-... Check any other folder for personal files first.");
            marker.Flush();
        }

        // How long the last step waits for another program to let go of the new files. Tests shorten it.
        internal static int BusyWait = 120000;

        // A virus scanner or the search index can hold files that were just written. That passes, and a full
        // install should not be lost to it. A destination someone else has created is never waited for.
        private static void WhenFree(string destination, Action waiting, Action step)
        {
            var clock = System.Diagnostics.Stopwatch.StartNew();
            while (true)
            {
                try { step(); return; }
                catch (Exception error)
                {
                    int code = error.HResult & 0xffff; // 5 access denied, 32 and 33 in use
                    if (!(error is UnauthorizedAccessException || error is IOException) || (code != 5 && code != 32 && code != 33) ||
                        Directory.Exists(destination) || File.Exists(destination)) throw;
                    if (clock.ElapsedMilliseconds >= BusyWait)
                        throw new IOException("Everything was copied, but another program is still using the new files, so Setup could not finish. " +
                            "This is often the virus scanner. Wait a few minutes, close any window showing the folder, then run Setup again.\n\n" +
                            error.Message, error.HResult);
                }
                if (waiting != null) waiting();
                System.Threading.Thread.Sleep(250);
            }
        }

        private static void Publish(string stage, string destination, bool existing, string launcher, Action waiting)
        {
            CheckDestination(destination);
            if (!existing)
            {
                // A directory created by someone else during extraction must win the race.
                WhenFree(destination, waiting, () => Directory.Move(stage, destination));
                WhenFree(null, waiting, () => File.Delete(Path.Combine(destination, Marker)));
                return;
            }
            // Keep an existing empty directory and its ACLs. Never replace a conflicting entry.
            if (!Directory.Exists(destination)) throw new IOException("Installation folder disappeared.");
            string play = Path.Combine(stage, launcher);
            // Keep both halves visibly incomplete until the last move succeeds.
            // CreateNew refuses a late conflict. A failed move leaves both warnings in place.
            using (var warning = OpenWarning(destination))
            {
                unfinishedTarget = destination;
                WriteWarning(warning);
                foreach (string item in Directory.GetFileSystemEntries(stage))
                {
                    if (String.Equals(item, play, StringComparison.OrdinalIgnoreCase) ||
                        Path.GetFileName(item) == Marker) continue;
                    string dest = Path.Combine(destination, Path.GetFileName(item));
                    if (Directory.Exists(item)) WhenFree(dest, waiting, () => Directory.Move(item, dest));
                    else WhenFree(dest, waiting, () => File.Move(item, dest));
                }
                string playDest = Path.Combine(destination, launcher);
                WhenFree(playDest, waiting, () => File.Move(play, playDest));
            }
            WhenFree(null, waiting, () => File.Delete(Path.Combine(destination, Marker)));
            WhenFree(null, waiting, () => File.Delete(Path.Combine(stage, Marker)));
            WhenFree(null, waiting, () => Directory.Delete(stage, false));
        }

        internal static void CreateShortcut(string shortcutPath, string targetPath, string workingDir, string description)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(shortcutPath));
            Type shellType = Type.GetTypeFromProgID("WScript.Shell");
            if (shellType == null)
            {
                throw new InvalidOperationException("WScript.Shell COM object is unavailable.");
            }
            object shell = Activator.CreateInstance(shellType);
            object shortcut = shellType.InvokeMember("CreateShortcut", System.Reflection.BindingFlags.InvokeMethod, null, shell, new object[] { shortcutPath });
            Type scType = shortcut.GetType();
            scType.InvokeMember("TargetPath", System.Reflection.BindingFlags.SetProperty, null, shortcut, new object[] { targetPath });
            scType.InvokeMember("WorkingDirectory", System.Reflection.BindingFlags.SetProperty, null, shortcut, new object[] { workingDir });
            scType.InvokeMember("Description", System.Reflection.BindingFlags.SetProperty, null, shortcut, new object[] { description });
            scType.InvokeMember("Save", System.Reflection.BindingFlags.InvokeMethod, null, shortcut, null);
        }

        internal const string ReportName = "file-check.txt";

        // Beside Setup, or in the temporary folder if that cannot be written. Null when neither works.
        private static string SaveReport(string sourceDir, string gameDir, string product, string download, List<string> problems, IEnumerable<string> files)
        {
            string home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            string shown = home.Length > 3 && gameDir.StartsWith(home + "\\", StringComparison.OrdinalIgnoreCase)
                ? "(your Windows user folder)" + gameDir.Substring(home.Length) : gameDir;
            var lines = new List<string>
            {
                ProductTitle + ": file check, " + DateTime.Now.ToString("yyyy-MM-dd HH:mm", CultureInfo.InvariantCulture),
                "Game folder: " + shown,
                "Needed: " + product
            };
            if (download != null) lines.Add("Download: " + download.Replace("\n", " "));
            lines.Add("Game files: " + (problems.Count == 0 ? "all right" : problems.Count + " to put right"));
            lines.Add("");
            lines.AddRange(files.Where(f => !f.StartsWith("ok\t", StringComparison.Ordinal)));
            lines.AddRange(files.Where(f => f.StartsWith("ok\t", StringComparison.Ordinal)));
            foreach (string dir in new[] { sourceDir, Path.GetTempPath() })
            {
                try
                {
                    string path = Path.Combine(dir, ReportName);
                    File.WriteAllLines(path, lines, new UTF8Encoding(true));
                    return path;
                }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
            }
            return null;
        }

        // Checks what an installation would read: the download and the player's own game. Installs nothing and
        // writes only the report. True when Setup can go ahead.
        internal static bool CheckFiles(string sourceDir, string gameDir, Action<int, int, string> onProgress, out string message)
        {
            PinnedLists.Check(sourceDir);
            GameRequirements req = GameRequirements.Load(Path.Combine(sourceDir, GameRequirements.FileName));
            gameDir = GameRequirements.NormalizeGameDir(gameDir);
            if (gameDir == null || !File.Exists(Path.Combine(gameDir, "runblack.exe")))
            {
                message = "Choose the Black & White folder that contains runblack.exe first.";
                return false;
            }
            PayloadManifest manifest = PayloadManifest.Load(Path.Combine(sourceDir, "payload.manifest"));
            List<string> bad = manifest.Archive == "folder" ? LooseFiles.Problems(sourceDir, manifest, true, onProgress) : new List<string>();
            string download = LooseFiles.Explain(sourceDir, manifest, bad);
            var files = new List<string>();
            List<string> problems = req.Examine(gameDir, onProgress, files);
            string saved = SaveReport(sourceDir, gameDir, req.Product, download ?? "complete and undamaged", problems,
                bad.Select(rel => "missing or damaged in the download\t" + rel).Concat(files));
            string where = saved == null ? "" : "\n\nThe full list is in:\n" + saved;
            message = (download == null ? "The download is complete and undamaged." : "The download is not ready:\n" + download) + "\n\n" +
                (problems.Count == 0
                    ? "Your Black & White files are the right ones (" + files.Count.ToString("N0", CultureInfo.CurrentCulture) + " checked)." +
                      (download == null ? " You can install." : "") + "\n\nNothing was installed or changed."
                    : req.Explain(gameDir, problems)) + where;
            return download == null && problems.Count == 0;
        }

        internal static bool NeedsGameFolder(string sourceDir)
        {
            return File.Exists(Path.Combine(sourceDir, GameRequirements.FileName));
        }

        internal static void Install(
            string sourceDir,
            string targetDir,
            bool createDesktopShortcut,
            bool createStartMenuShortcut,
            bool registerUninstall,
            string desktopDirOverride,
            string startMenuDirOverride,
            Action<int, int, string> onProgress)
        {
            Install(sourceDir, targetDir, null, createDesktopShortcut, createStartMenuShortcut, registerUninstall, desktopDirOverride, startMenuDirOverride, onProgress);
        }

        internal static void Install(
            string sourceDir,
            string targetDir,
            string gameDir,
            bool createDesktopShortcut,
            bool createStartMenuShortcut,
            bool registerUninstall,
            string desktopDirOverride,
            string startMenuDirOverride,
            Action<int, int, string> onProgress,
            Action<string> beforePublish = null, long extraBytes = 0)
        {
            PinnedLists.Check(sourceDir);
            unfinishedStage = unfinishedTarget = null;
            string manifestPath = Path.Combine(sourceDir, "payload.manifest");
            string uninstallerSrc = Path.Combine(sourceDir, UninstallerName);

            if (!File.Exists(manifestPath)) throw new FileNotFoundException("Missing payload.manifest next to Setup.", manifestPath);
            PayloadManifest manifest = PayloadManifest.Load(manifestPath);
            string archiveName = manifest.Archive == "7z" ? "payload.7z" : "payload.zip";
            string zipPath = Path.Combine(sourceDir, archiveName);
            if (manifest.Archive == "folder")
            {
                // Sizes only, which takes a moment. Copy compares every byte.
                string problem = LooseFiles.Explain(sourceDir, manifest, LooseFiles.Problems(sourceDir, manifest, false, onProgress));
                if (problem != null) throw new InvalidDataException(problem);
            }
            else
            {
                if (!File.Exists(zipPath)) throw new FileNotFoundException("Missing " + archiveName + " next to Setup.", zipPath);
                FileInfo zipInfo = new FileInfo(zipPath);
                if (zipInfo.Length != manifest.ZipBytes)
                {
                    throw new InvalidDataException(archiveName + " size mismatch (expected " + manifest.ZipBytes + ", got " + zipInfo.Length + ").");
                }
            }
            foreach (ManifestEntry tool in manifest.Tools)
            {
                string tp = Path.Combine(sourceDir, tool.RelativePath);
                if (!File.Exists(tp) || new FileInfo(tp).Length != tool.Bytes || ComputeSha256(tp) != tool.Sha256)
                {
                    throw new InvalidDataException("Setup helper missing or changed: " + tool.RelativePath);
                }
            }

            if (String.IsNullOrWhiteSpace(targetDir)) throw new IOException("Choose an installation folder.");
            string fullTarget = Path.GetFullPath(targetDir).TrimEnd('\\', '/');

            // Original game files come from the player's own install: check all of them before writing anything.
            GameRequirements req = null;
            string reqPath = Path.Combine(sourceDir, GameRequirements.FileName);
            if (File.Exists(reqPath))
            {
                req = GameRequirements.Load(reqPath);
                foreach (string rel in req.AllPaths())
                {
                    if (manifest.Files.ContainsKey("game/" + rel))
                    {
                        throw new InvalidDataException("payload.zip and required-game-files both provide game/" + rel);
                    }
                }
                gameDir = GameRequirements.NormalizeGameDir(gameDir);
                if (gameDir == null)
                {
                    throw new GameFilesException("Setup needs your own Black & White installation. Choose the folder that contains runblack.exe (usually C:\\Program Files (x86)\\Lionhead Studios Ltd\\Black & White).");
                }
                if (!File.Exists(Path.Combine(gameDir, "runblack.exe")))
                {
                    throw new GameFilesException("No Black & White installation was found in\n" + gameDir + "\n(runblack.exe is missing). Choose the folder that contains runblack.exe.");
                }
                if (string.Equals(gameDir, fullTarget, StringComparison.OrdinalIgnoreCase) ||
                    gameDir.StartsWith(fullTarget + "\\", StringComparison.OrdinalIgnoreCase) ||
                    fullTarget.StartsWith(gameDir + "\\", StringComparison.OrdinalIgnoreCase))
                {
                    throw new GameFilesException("Install the Enhanced edition into a folder of its own, outside your Black & White folder:\n" + gameDir);
                }
                var files = new List<string>();
                List<string> problems = req.Examine(gameDir, onProgress, files);
                if (problems.Count > 0)
                {
                    string saved = SaveReport(sourceDir, gameDir, req.Product, null, problems, files);
                    throw new GameFilesException(req.Explain(gameDir, problems) + (saved == null ? "" : "\n\nThe full list is in:\n" + saved));
                }
            }

            // Never overlay Classic, a previous Enhanced build, or a user's unrelated files.
            CheckDestination(fullTarget);
            if (manifest.Files.ContainsKey(Marker) || manifest.Files.ContainsKey("install-manifest.txt") ||
                manifest.Files.ContainsKey(UninstallerName) || manifest.LauncherRelPath.Contains("/"))
                throw new InvalidDataException("Invalid launcher or reserved installation path.");
            string destination = fullTarget;
            bool existingTarget = Directory.Exists(destination);
            CheckSpace(RequiredBytes(manifest, req, gameDir, uninstallerSrc, extraBytes),
                AvailableBytes(Directory.GetParent(destination).FullName), "the installed game");
            fullTarget = BeginStage(destination);

            HashSet<string> extracted = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            if (req != null)
            {
                foreach (string rel in req.CopyInto(gameDir, fullTarget, onProgress))
                {
                    extracted.Add(rel);
                }
            }
            int copiedFromGame = extracted.Count;
            byte[] buffer = new byte[1024 * 1024];
            int total = manifest.Files.Count;
            int done = 0;

            if (manifest.Archive == "7z")
            {
                done += SevenZip.Extract(sourceDir, zipPath, fullTarget, manifest, extracted, onProgress, total);
            }
            else if (manifest.Archive == "folder")
            {
                done += LooseFiles.Copy(sourceDir, fullTarget, manifest, extracted, onProgress);
            }
            else
            using (FileStream zipStream = File.OpenRead(zipPath))
            using (ZipArchive archive = new ZipArchive(zipStream, ZipArchiveMode.Read, false))
            {
                foreach (ZipArchiveEntry entry in archive.Entries)
                {
                    if (entry.FullName.EndsWith("/", StringComparison.Ordinal))
                    {
                        continue;
                    }
                    string norm = PayloadManifest.NormalizeRelativePath(entry.FullName);
                    ManifestEntry expected;
                    if (!manifest.Files.TryGetValue(norm, out expected))
                    {
                        throw new InvalidDataException("Unexpected file in payload.zip not certified by manifest: " + norm);
                    }
                    if (!extracted.Add(norm))
                    {
                        throw new InvalidDataException("Duplicate entry in payload.zip: " + norm);
                    }

                    string destPath = Path.GetFullPath(Path.Combine(fullTarget, norm.Replace('/', '\\')));
                    if (!destPath.StartsWith(fullTarget + "\\", StringComparison.OrdinalIgnoreCase))
                    {
                        throw new InvalidDataException("Extraction path escaped target directory: " + norm);
                    }
                    Directory.CreateDirectory(Path.GetDirectoryName(destPath));

                    long written = 0;
                    string actualSha;
                    using (Stream src = entry.Open())
                    using (FileStream dst = File.Create(destPath))
                    using (SHA256 sha = SHA256.Create())
                    {
                        int read;
                        while ((read = src.Read(buffer, 0, buffer.Length)) > 0)
                        {
                            dst.Write(buffer, 0, read);
                            sha.TransformBlock(buffer, 0, read, null, 0);
                            written += read;
                        }
                        sha.TransformFinalBlock(new byte[0], 0, 0);
                        actualSha = BitConverter.ToString(sha.Hash).Replace("-", "").ToLowerInvariant();
                    }

                    if (written != expected.Bytes || !string.Equals(actualSha, expected.Sha256, StringComparison.Ordinal))
                    {
                        File.Delete(destPath);
                        throw new InvalidDataException("SHA-256 or size verification failed for: " + norm);
                    }

                    done++;
                    if (onProgress != null && (done == total || done % 25 == 0))
                    {
                        onProgress(done, total, norm);
                    }
                }
            }

            if (manifest.Dedupe)
            {
                // Each distinct file was stored once; every other path with the same bytes is copied from the
                // extracted (already verified) file and verified again.
                Dictionary<string, string> bySha = new Dictionary<string, string>(StringComparer.Ordinal);
                foreach (string rel in extracted)
                {
                    ManifestEntry e;
                    if (manifest.Files.TryGetValue(rel, out e) && !bySha.ContainsKey(e.Sha256))
                    {
                        bySha.Add(e.Sha256, rel);
                    }
                }
                foreach (ManifestEntry e in manifest.Files.Values.OrderBy(x => x.RelativePath, StringComparer.OrdinalIgnoreCase))
                {
                    if (extracted.Contains(e.RelativePath))
                    {
                        continue;
                    }
                    string srcRel;
                    if (!bySha.TryGetValue(e.Sha256, out srcRel))
                    {
                        throw new InvalidDataException("payload.zip has no file with the contents of: " + e.RelativePath);
                    }
                    string srcPath = Path.Combine(fullTarget, srcRel.Replace('/', '\\'));
                    string destPath = Path.GetFullPath(Path.Combine(fullTarget, e.RelativePath.Replace('/', '\\')));
                    if (!destPath.StartsWith(fullTarget + "\\", StringComparison.OrdinalIgnoreCase))
                    {
                        throw new InvalidDataException("Copy path escaped target directory: " + e.RelativePath);
                    }
                    Directory.CreateDirectory(Path.GetDirectoryName(destPath));
                    long written = 0;
                    string actualSha;
                    using (FileStream src = new FileStream(srcPath, FileMode.Open, FileAccess.Read, FileShare.Read))
                    using (FileStream dst = File.Create(destPath))
                    using (SHA256 sha = SHA256.Create())
                    {
                        int read;
                        while ((read = src.Read(buffer, 0, buffer.Length)) > 0)
                        {
                            dst.Write(buffer, 0, read);
                            sha.TransformBlock(buffer, 0, read, null, 0);
                            written += read;
                        }
                        sha.TransformFinalBlock(new byte[0], 0, 0);
                        actualSha = BitConverter.ToString(sha.Hash).Replace("-", "").ToLowerInvariant();
                    }
                    if (written != e.Bytes || !string.Equals(actualSha, e.Sha256, StringComparison.Ordinal))
                    {
                        File.Delete(destPath);
                        throw new InvalidDataException("SHA-256 or size verification failed for copy: " + e.RelativePath);
                    }
                    extracted.Add(e.RelativePath);
                    done++;
                    if (onProgress != null && (done == total || done % 25 == 0))
                    {
                        onProgress(done, total, e.RelativePath);
                    }
                }
            }

            if (extracted.Count - copiedFromGame != manifest.Files.Count)
            {
                throw new InvalidDataException("payload.zip is missing " + (manifest.Files.Count - (extracted.Count - copiedFromGame)) + " manifest files.");
            }

            string release = null;
            ManifestEntry releaseEntry;
            if (manifest.Files.TryGetValue("remaster-version.txt", out releaseEntry))
            {
                if (releaseEntry.Bytes < 5 || releaseEntry.Bytes > 20) throw new InvalidDataException("Invalid package version length.");
                release = Encoding.ASCII.GetString(File.ReadAllBytes(Path.Combine(fullTarget, "remaster-version.txt")));
                if (!Regex.IsMatch(release, @"\A(?:0|[1-9][0-9]?)\.(?:0|[1-9][0-9]?)\.(?:0|[1-9][0-9]?)(?:-(?:test|rc)\.[1-9][0-9]{0,2})?\z", RegexOptions.CultureInvariant))
                    throw new InvalidDataException("Invalid package version.");
            }

            List<string> installManifestLines = new List<string>();
            installManifestLines.Add("# Installed by " + ProductTitle);
            var owner = new InstallOwnership(destination);
            if (registerUninstall || createDesktopShortcut || createStartMenuShortcut)
                installManifestLines.Add(owner.Header);
            foreach (string rel in extracted.OrderBy(x => x, StringComparer.OrdinalIgnoreCase))
            {
                installManifestLines.Add("FILE\t" + rel);
            }

            string installedUninstaller = Path.Combine(fullTarget, UninstallerName);
            if (File.Exists(uninstallerSrc))
            {
                File.Copy(uninstallerSrc, installedUninstaller, true);
                installManifestLines.Add("FILE\t" + UninstallerName);
            }

            File.WriteAllLines(Path.Combine(fullTarget, "install-manifest.txt"), installManifestLines, new UTF8Encoding(false));
            if (beforePublish != null) beforePublish(fullTarget);
            Publish(fullTarget, destination, existingTarget, manifest.LauncherRelPath, () => {
                if (onProgress != null) onProgress(1, 1, "Waiting for another program, such as the virus scanner, to finish with the files ...");
            });
            fullTarget = destination;
            installedUninstaller = Path.Combine(fullTarget, UninstallerName);
            string launcherFull = Path.Combine(fullTarget, manifest.LauncherRelPath.Replace('/', '\\'));
            if (createDesktopShortcut)
                PublishShortcut(owner, InstallOwnership.Desktop,
                    desktopDirOverride ?? Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory),
                    launcherFull, installManifestLines);
            if (createStartMenuShortcut)
            {
                string programs = Environment.GetFolderPath(Environment.SpecialFolder.Programs);
                PublishShortcut(owner, InstallOwnership.Menu,
                    startMenuDirOverride ?? (String.IsNullOrEmpty(programs) ? null : Path.Combine(programs, "Black & White RTX Enhanced")),
                    launcherFull, installManifestLines);
            }
            if (registerUninstall && File.Exists(installedUninstaller)) owner.Register(ProductTitle, release);
        }

        private static void PublishShortcut(InstallOwnership owner, string role, string directory, string launcher, List<string> lines)
        {
            string path = owner.Link(role, directory);
            string temp = Path.Combine(directory, Guid.NewGuid().ToString("N") + ".lnk");
            string inventory = Path.Combine(owner.Folder, "install-manifest.txt");
            string update = inventory + "." + Guid.NewGuid().ToString("N");
            try
            {
                CreateShortcut(temp, launcher, owner.Folder, ProductTitle);
                lines.Add("SHORTCUT\t" + role + "\t" + InstallOwnership.Fingerprint(temp));
                File.WriteAllLines(update, lines, new UTF8Encoding(false));
                File.Replace(update, inventory, null);
                File.Move(temp, path); // Never replace a pre-existing desktop or menu item.
            }
            finally
            {
                if (File.Exists(temp)) File.Delete(temp);
                if (File.Exists(update)) File.Delete(update);
            }
        }

        private static string Hex(byte[] data)
        {
            return BitConverter.ToString(data).Replace("-", "").ToLowerInvariant();
        }

        private static string ShaOf(byte[] data)
        {
            using (SHA256 sha = SHA256.Create())
            {
                return Hex(sha.ComputeHash(data));
            }
        }

        // Every file under dir with its hash and write time, to prove the player's folder is never changed.
        private static string Snapshot(string dir)
        {
            StringBuilder sb = new StringBuilder();
            foreach (string f in Directory.GetFiles(dir, "*", SearchOption.AllDirectories).OrderBy(x => x, StringComparer.OrdinalIgnoreCase))
            {
                sb.Append(f).Append('|').Append(ComputeSha256(f)).Append('|').Append(File.GetLastWriteTimeUtc(f).Ticks).Append('\n');
            }
            return sb.ToString();
        }

        private static void ExpectGameFilesFailure(string pkgDir, string target, string gameDir, string what)
        {
            bool rejected = false;
            try
            {
                Install(pkgDir, target, gameDir, false, false, false, null, null, null);
            }
            catch (GameFilesException)
            {
                rejected = true;
            }
            if (!rejected) throw new Exception(what + " was not rejected.");
            if (Directory.Exists(target) && Directory.EnumerateFileSystemEntries(target).Any())
            {
                throw new Exception(what + ": Setup wrote into the install folder before rejecting.");
            }
        }

        // Fake small game folder: an exe patched from either of two known versions, an exact data file and a speech file
        // whose bytes may differ. Uses the payload from the main self-test.
        private static void RunGameFilesSelfTest(string root, string payloadPkgDir, List<string> log)
        {
            string pkgDir = Path.Combine(root, "pkg-player");
            Directory.CreateDirectory(pkgDir);
            foreach (string n in new[] { "payload.zip", "payload.manifest", UninstallerName })
            {
                File.Copy(Path.Combine(payloadPkgDir, n), Path.Combine(pkgDir, n), true);
            }

            byte[] fanExe = new byte[4096];
            for (int i = 0; i < fanExe.Length; i++) fanExe[i] = (byte)(i * 7 + 3);
            byte[] classicExe = (byte[])fanExe.Clone();
            classicExe[100] ^= 0x55;
            byte[] targetExe = (byte[])fanExe.Clone();
            targetExe[10] = 0xEB; targetExe[11] = 0x90; targetExe[3000] = 0x01;
            byte[] data = Encoding.UTF8.GetBytes("LAND 1 SCRIPT\r\n");
            byte[] speech = Encoding.UTF8.GetBytes("RIP SPEECH BANK");

            List<string> req = new List<string>
            {
                "BWREQ1",
                "PRODUCT\tSelf-test Black & White",
                "FILE\texact\t" + data.Length + "\t" + ShaOf(data) + "\tScripts/Land1.txt",
                "FILE\tpresent\t" + speech.Length + "\t" + ShaOf(speech) + "\tAudio/Dialogue/speech.sad",
                "PATCH\trunblack.exe\t" + targetExe.Length + "\t" + ShaOf(targetExe),
                "BASE\t" + fanExe.Length + "\t" + ShaOf(fanExe) + "\tfan142",
                "RANGE\t10\t" + Hex(new byte[] { 0xEB, 0x90 }),
                "RANGE\t3000\t01",
                "BASE\t" + classicExe.Length + "\t" + ShaOf(classicExe) + "\tclassic",
                "RANGE\t10\t" + Hex(new byte[] { 0xEB, 0x90 }),
                "RANGE\t100\t" + Hex(new byte[] { fanExe[100] }),
                "RANGE\t3000\t01",
            };
            File.WriteAllLines(Path.Combine(pkgDir, GameRequirements.FileName), req, new UTF8Encoding(false));

            Func<string, byte[], byte[], string> makeGame = (name, exe, speechBytes) =>
            {
                string g = Path.Combine(root, name, "Black & White");
                Directory.CreateDirectory(Path.Combine(g, "Scripts"));
                Directory.CreateDirectory(Path.Combine(g, "Audio", "Dialogue"));
                if (exe != null) File.WriteAllBytes(Path.Combine(g, "runblack.exe"), exe);
                File.WriteAllBytes(Path.Combine(g, "Scripts", "Land1.txt"), data);
                File.WriteAllBytes(Path.Combine(g, "Audio", "Dialogue", "speech.sad"), speechBytes);
                return g;
            };

            // An icon the player lacks and a readme of another edition must not stop a good copy.
            req.Insert(2, "FILE\toptional\t9\t" + ShaOf(Encoding.UTF8.GetBytes("RIP ICON.")) + "\tblack.ico");
            req.Insert(3, "FILE\toptional\t9\t" + ShaOf(Encoding.UTF8.GetBytes("RIP TEXT.")) + "\treadme.txt");
            File.WriteAllLines(Path.Combine(pkgDir, GameRequirements.FileName), req, new UTF8Encoding(false));

            // 5. Happy path from the fan 1.42 exe, with a speech bank that differs from the RIP's (policy present).
            byte[] cdSpeech = Encoding.UTF8.GetBytes("CD SPEECH BANK, LONGER");
            string game = makeGame("player-fan142", fanExe, cdSpeech);
            string before = Snapshot(game);
            PayloadManifest playerManifest = PayloadManifest.Load(Path.Combine(pkgDir, "payload.manifest"));
            string uninstall = Path.Combine(pkgDir, UninstallerName);
            long payloadOnly = RequiredBytes(playerManifest, null, null, uninstall, 0);
            long withGame = RequiredBytes(playerManifest, GameRequirements.Load(Path.Combine(pkgDir, GameRequirements.FileName)),
                game, uninstall, 0);
            if (withGame - payloadOnly != cdSpeech.Length + data.Length + targetExe.Length + 3L * 8192)
                throw new Exception("Owned files omitted or wrong size charged.");
            log.Add("PASS disk estimate counts actual speech bank, original data and final patched executable");
            // The check on its own: right files, then one missing and one changed, listed in full, nothing else written.
            string said;
            if (!CheckFiles(pkgDir, game, null, out said) || !said.Contains("are the right ones"))
                throw new Exception("File check refused a good game: " + said);
            string script = Path.Combine(game, "Scripts", "Land1.txt"), bank = Path.Combine(game, "Audio", "Dialogue", "speech.sad");
            File.WriteAllText(script, "ANOTHER EDITION");
            File.Delete(bank);
            string listed = Path.Combine(pkgDir, ReportName);
            if (CheckFiles(pkgDir, game, null, out said) || !said.Contains("different version: Scripts/Land1.txt") ||
                !said.Contains("missing: Audio/Dialogue/speech.sad") || !File.ReadAllText(listed).Contains(ShaOf(data)) ||
                !File.ReadAllText(listed).Contains(ComputeSha256(script)))
                throw new Exception("File check missed a wrong file: " + said);
            if (!said.Contains("Copy the Audio folder") || !said.Contains("official patches"))
                throw new Exception("File check gave incomplete advice: " + said);
            File.WriteAllBytes(script, data);
            if (CheckFiles(pkgDir, game, null, out said) || !said.Contains("Copy the Audio folder") || said.Contains("official patches"))
                throw new Exception("File check gave the wrong advice for missing music: " + said);
            File.WriteAllBytes(bank, cdSpeech);
            before = Snapshot(game);
            log.Add("PASS file check names missing and different files with their checksums, ignores readmes and icons, installs nothing");
            string installDir = Path.Combine(root, "install-player");
            Install(pkgDir, installDir, game, false, false, false, null, null, null);
            if (ComputeSha256(Path.Combine(installDir, "game", "runblack.exe")) != ShaOf(targetExe) ||
                !File.ReadAllBytes(Path.Combine(installDir, "game", "Scripts", "Land1.txt")).SequenceEqual(data) ||
                !File.ReadAllBytes(Path.Combine(installDir, "game", "Audio", "Dialogue", "speech.sad")).SequenceEqual(cdSpeech) ||
                !File.Exists(Path.Combine(installDir, "game", "rtx.conf")))
            {
                throw new Exception("Player-folder install produced wrong files.");
            }
            if (Snapshot(game) != before) throw new Exception("Setup changed the player's game folder.");
            string[] im = File.ReadAllLines(Path.Combine(installDir, "install-manifest.txt"));
            if (!im.Contains("FILE\tgame/runblack.exe") || !im.Contains("FILE\tgame/Scripts/Land1.txt") || !im.Contains("FILE\tgame/rtx.conf"))
            {
                throw new Exception("install-manifest.txt does not list the copied game files.");
            }
            log.Add("PASS player folder: copy, exact/present policies, exe patched from fan 1.42, player folder unchanged");

            // 6. The Classic edition's exe is a second accepted base; the folder may be picked one level up (Classic keeps game\).
            string classicGame = makeGame("player-classic", classicExe, speech);
            string classicPick = Path.GetDirectoryName(classicGame);
            Directory.Move(classicGame, Path.Combine(classicPick, "game"));
            Install(pkgDir, Path.Combine(root, "install-classic"), classicPick, false, false, false, null, null, null);
            if (ComputeSha256(Path.Combine(root, "install-classic", "game", "runblack.exe")) != ShaOf(targetExe))
            {
                throw new Exception("Patch from the Classic exe gave the wrong file.");
            }
            log.Add("PASS player folder: exe patched from the Classic exe, parent folder accepted");

            // 7. Wrong exe version, missing exact file, changed exact file, missing exe, overlapping folders: all refused before writing.
            byte[] otherExe = (byte[])fanExe.Clone();
            otherExe[2000] ^= 0xFF;
            ExpectGameFilesFailure(pkgDir, Path.Combine(root, "install-wrong-exe"), makeGame("player-wrong-exe", otherExe, speech), "Unknown runblack.exe");
            string noData = makeGame("player-no-data", fanExe, speech);
            File.Delete(Path.Combine(noData, "Scripts", "Land1.txt"));
            ExpectGameFilesFailure(pkgDir, Path.Combine(root, "install-no-data"), noData, "Missing exact file");
            string badData = makeGame("player-bad-data", fanExe, speech);
            File.WriteAllText(Path.Combine(badData, "Scripts", "Land1.txt"), "edited");
            ExpectGameFilesFailure(pkgDir, Path.Combine(root, "install-bad-data"), badData, "Changed exact file");
            ExpectGameFilesFailure(pkgDir, Path.Combine(root, "install-no-exe"), makeGame("player-no-exe", null, speech), "Folder without runblack.exe");
            ExpectGameFilesFailure(pkgDir, Path.Combine(root, "install-no-folder"), null, "No folder chosen");
            ExpectGameFilesFailure(pkgDir, Path.Combine(game, "Enhanced"), game, "Install folder inside the game folder");
            if (Snapshot(game) != before) throw new Exception("A refused install changed the player's game folder.");
            log.Add("PASS player folder: wrong exe, missing/changed file, no exe, no folder and nested target refused before writing");

            // 8. Uninstall removes the copied game files too and leaves the player's folder alone.
            ProcessStartInfo psi = new ProcessStartInfo
            {
                FileName = Path.Combine(installDir, UninstallerName),
                Arguments = "--silent --no-registry --dir \"" + installDir + "\"",
                UseShellExecute = false,
                CreateNoWindow = true
            };
            using (Process proc = Process.Start(psi))
            {
                proc.WaitForExit();
                if (proc.ExitCode != 0) throw new Exception("Uninstaller exited with code " + proc.ExitCode);
            }
            // The running uninstaller cannot delete itself; everything else must be gone.
            string[] left = Directory.Exists(installDir)
                ? Directory.GetFiles(installDir, "*", SearchOption.AllDirectories).Where(f => !f.EndsWith(UninstallerName, StringComparison.OrdinalIgnoreCase)).ToArray()
                : new string[0];
            if (left.Length > 0)
            {
                throw new Exception("Uninstall left files: " + string.Join(", ", left));
            }
            if (Snapshot(game) != before) throw new Exception("Uninstall changed the player's game folder.");
            log.Add("PASS player folder: uninstall removed copied and patched files, player folder unchanged");
        }

        // Writes a package: zipEntries go into payload.zip (deflated), manifestFiles are the FILE records (path -> bytes).
        private static void WriteDedupePackage(string pkgDir, Dictionary<string, byte[]> zipEntries, Dictionary<string, byte[]> manifestFiles, bool dedupeLine)
        {
            Directory.CreateDirectory(pkgDir);
            string zipPath = Path.Combine(pkgDir, "payload.zip");
            using (FileStream fs = File.Create(zipPath))
            using (ZipArchive zip = new ZipArchive(fs, ZipArchiveMode.Create))
            {
                foreach (var kv in zipEntries)
                {
                    ZipArchiveEntry e = zip.CreateEntry(kv.Key, CompressionLevel.Optimal);
                    using (Stream s = e.Open())
                    {
                        s.Write(kv.Value, 0, kv.Value.Length);
                    }
                }
            }
            List<string> lines = new List<string>
            {
                "BWGIFT2",
                "PACKAGE\tBlack & White RTX Enhanced",
                "LAUNCHER\tPlay Black & White.exe",
                "ZIP\t" + new FileInfo(zipPath).Length.ToString(CultureInfo.InvariantCulture) + "\t" + ComputeSha256(zipPath)
            };
            if (dedupeLine)
            {
                lines.Add("DEDUPE\t" + zipEntries.Count.ToString(CultureInfo.InvariantCulture));
            }
            foreach (var kv in manifestFiles.OrderBy(k => k.Key, StringComparer.Ordinal))
            {
                lines.Add("FILE\t" + kv.Value.Length.ToString(CultureInfo.InvariantCulture) + "\t" + ShaOf(kv.Value) + "\t" + kv.Key);
            }
            File.WriteAllLines(Path.Combine(pkgDir, "payload.manifest"), lines, new UTF8Encoding(false));
            string uninst = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, UninstallerName);
            File.Copy(uninst, Path.Combine(pkgDir, UninstallerName), true);
        }

        private static void ExpectRejected(string pkgDir, string target, string what)
        {
            bool rejected = false;
            try
            {
                Install(pkgDir, target, false, false, false, null, null, null);
            }
            catch (InvalidDataException)
            {
                rejected = true;
            }
            if (!rejected) throw new Exception(what + " was not rejected.");
        }

        // The extracted download: installs from the Files folder, ignores extra files, and refuses missing, short or changed ones.
        private static void RunLooseFilesSelfTest(string root, List<string> log)
        {
            var files = new Dictionary<string, byte[]>
            {
                { "Play Black & White.exe", Encoding.UTF8.GetBytes("SYNTHETIC_LAUNCHER_STUB") },
                { "game/rtx-remix/mods/a/tex.dds", new byte[3000000] },
                { "game/empty.txt", new byte[0] },
            };
            for (int i = 0; i < 300; i++) files.Add("game/maps/" + i + ".dds", Encoding.UTF8.GetBytes("tile " + i));
            string pkg = Path.Combine(root, "pkg-folder"), listed = Path.Combine(pkg, "payload.manifest");
            WriteDedupePackage(pkg, new Dictionary<string, byte[]>(), files, false);
            File.Delete(Path.Combine(pkg, "payload.zip"));
            File.WriteAllLines(listed, File.ReadAllLines(listed).Select(l => l.StartsWith("ZIP\t") ? "ARCHIVE\tfolder" : l), new UTF8Encoding(false));
            foreach (var kv in files)
            {
                string path = Path.Combine(pkg, LooseFiles.Folder, kv.Key.Replace('/', '\\'));
                Directory.CreateDirectory(Path.GetDirectoryName(path));
                File.WriteAllBytes(path, kv.Value);
            }
            File.WriteAllText(Path.Combine(pkg, LooseFiles.Folder, "desktop.ini"), "not ours");
            string before = Snapshot(pkg), target = Path.Combine(root, "install-folder");
            Install(pkg, target, false, false, false, null, null, null);
            foreach (var kv in files)
                if (!File.ReadAllBytes(Path.Combine(target, kv.Key.Replace('/', '\\'))).SequenceEqual(kv.Value))
                    throw new Exception("Wrong contents after a folder install: " + kv.Key);
            if (File.Exists(Path.Combine(target, "desktop.ini")) || Snapshot(pkg) != before ||
                File.ReadAllLines(Path.Combine(target, "install-manifest.txt")).Count(l => l.StartsWith("FILE\t")) != files.Count + 1)
                throw new Exception("Folder install copied an unlisted file, changed the download or lost its inventory.");
            log.Add("PASS folder: every listed file copied and verified, unlisted file ignored, download unchanged");

            PayloadManifest manifest = PayloadManifest.Load(listed);
            string victim = Path.Combine(pkg, LooseFiles.Folder, "game", "maps", "7.dds");
            File.WriteAllText(victim, "tile X"); // The same length.
            string refused = Path.Combine(root, "install-folder-refused");
            ExpectRejected(pkg, refused, "Folder with a changed file");
            if (LooseFiles.Problems(pkg, manifest, false, null).Count != 0 ||
                !LooseFiles.Problems(pkg, manifest, true, null).SequenceEqual(new[] { "game/maps/7.dds" }))
                throw new Exception("The full check missed a changed file.");
            File.WriteAllText(victim, "tile 7 and more");
            int stages = Directory.GetDirectories(root, "BW-partial-*").Length;
            ExpectRejected(pkg, refused, "Folder with a longer file");
            File.Delete(victim);
            ExpectRejected(pkg, refused, "Folder with a missing file");
            if (!LooseFiles.Explain(pkg, manifest, LooseFiles.Problems(pkg, manifest, false, null)).Contains("game/maps/7.dds"))
                throw new Exception("A missing file was not named.");
            if (!LooseFiles.Explain(new string('x', 250), manifest, new List<string> { "game/maps/7.dds" }).Contains("such long folder names"))
                throw new Exception("No advice for a path that is too long.");
            if (Directory.Exists(refused) || Directory.GetDirectories(root, "BW-partial-*").Length != stages)
                throw new Exception("An incomplete download was not refused before writing.");
            log.Add("PASS folder: missing and wrong-sized files refused before writing, changed contents refused, each file named");
        }

        // Deflated entries plus duplicate paths stored once (DEDUPE): copies recreated and verified, tampering still caught.
        private static void RunDedupeSelfTest(string root, List<string> log)
        {
            byte[] launcher = Encoding.UTF8.GetBytes("SYNTHETIC_LAUNCHER_STUB");
            byte[] tex = new byte[200000];
            for (int i = 0; i < tex.Length; i++) tex[i] = (byte)((i / 16) % 251);
            byte[] small = Encoding.UTF8.GetBytes("same small file");
            Dictionary<string, byte[]> zipEntries = new Dictionary<string, byte[]>
            {
                { "Play Black & White.exe", launcher },
                { "game/rtx-remix/mods/a/tex.dds", tex },
                { "game/rtx-remix/mods/a/small.txt", small },
            };
            Dictionary<string, byte[]> files = new Dictionary<string, byte[]>(zipEntries)
            {
                { "game/rtx-remix/mods/b/tex.dds", tex },
                { "game/rtx-remix/mods/c/deeper/tex-copy.dds", tex },
                { "game/rtx-remix/mods/b/small.txt", small },
            };
            string pkg = Path.Combine(root, "pkg-dedupe");
            WriteDedupePackage(pkg, zipEntries, files, true);
            if (new FileInfo(Path.Combine(pkg, "payload.zip")).Length >= tex.Length)
            {
                throw new Exception("Fixture payload.zip is not deflated.");
            }
            string inst = Path.Combine(root, "install-dedupe");
            Install(pkg, inst, false, false, false, null, null, null);
            foreach (var kv in files)
            {
                string p = Path.Combine(inst, kv.Key.Replace('/', '\\'));
                if (!File.Exists(p) || !File.ReadAllBytes(p).SequenceEqual(kv.Value))
                {
                    throw new Exception("Deduplicated install wrong for: " + kv.Key);
                }
            }
            string[] im = File.ReadAllLines(Path.Combine(inst, "install-manifest.txt"));
            if (files.Keys.Any(k => !im.Contains("FILE\t" + k)))
            {
                throw new Exception("install-manifest.txt does not list every deduplicated path.");
            }
            log.Add("PASS dedupe: deflated entries extracted, 3 duplicate paths recreated from stored copies and verified");

            // Without the DEDUPE line a missing path is still an error.
            string pkgNoFlag = Path.Combine(root, "pkg-dedupe-noflag");
            WriteDedupePackage(pkgNoFlag, zipEntries, files, false);
            ExpectRejected(pkgNoFlag, Path.Combine(root, "install-dedupe-noflag"), "Missing paths without DEDUPE");

            // A duplicate whose recorded hash matches nothing in the zip.
            Dictionary<string, byte[]> badFiles = new Dictionary<string, byte[]>(files);
            badFiles["game/rtx-remix/mods/b/tex.dds"] = Encoding.UTF8.GetBytes("not in the zip");
            string pkgOrphan = Path.Combine(root, "pkg-dedupe-orphan");
            WriteDedupePackage(pkgOrphan, zipEntries, badFiles, true);
            ExpectRejected(pkgOrphan, Path.Combine(root, "install-dedupe-orphan"), "Duplicate with no stored contents");

            // Tampered hash of a deflated stored entry.
            string pkgSha = Path.Combine(root, "pkg-dedupe-sha");
            WriteDedupePackage(pkgSha, zipEntries, files, true);
            string mPath = Path.Combine(pkgSha, "payload.manifest");
            string[] ml = File.ReadAllLines(mPath);
            string texSha = ShaOf(tex);
            int changed = 0;
            for (int i = 0; i < ml.Length; i++)
            {
                if (ml[i].EndsWith("\tgame/rtx-remix/mods/a/tex.dds", StringComparison.Ordinal))
                {
                    ml[i] = ml[i].Replace(texSha, new string('0', 64));
                    changed++;
                }
            }
            if (changed != 1) throw new Exception("Fixture tamper did not apply.");
            File.WriteAllLines(mPath, ml, new UTF8Encoding(false));
            ExpectRejected(pkgSha, Path.Combine(root, "install-dedupe-sha"), "Tampered deflated entry hash");

            // Corrupted deflate bytes inside payload.zip (size still matches the manifest; the stream must not verify).
            string pkgCorrupt = Path.Combine(root, "pkg-dedupe-corrupt");
            WriteDedupePackage(pkgCorrupt, zipEntries, files, true);
            string cz = Path.Combine(pkgCorrupt, "payload.zip");
            byte[] zb = File.ReadAllBytes(cz);
            int at = -1;
            byte[] name = Encoding.UTF8.GetBytes("game/rtx-remix/mods/a/tex.dds");
            for (int i = 0; i + name.Length < zb.Length && at < 0; i++)
            {
                if (zb[i] == 0x50 && zb[i + 1] == 0x4b && zb[i + 2] == 0x03 && zb[i + 3] == 0x04)
                {
                    int nlen = zb[i + 26] | (zb[i + 27] << 8);
                    int xlen = zb[i + 28] | (zb[i + 29] << 8);
                    bool match = nlen == name.Length;
                    for (int j = 0; match && j < nlen; j++) match = zb[i + 30 + j] == name[j];
                    if (match) at = i + 30 + nlen + xlen + 20;
                }
            }
            if (at < 0) throw new Exception("Fixture corrupt offset not found.");
            for (int i = 0; i < 8; i++) zb[at + i] ^= 0x5A;
            File.WriteAllBytes(cz, zb);
            bool corruptRejected = false;
            try
            {
                Install(pkgCorrupt, Path.Combine(root, "install-dedupe-corrupt"), false, false, false, null, null, null);
            }
            catch (InvalidDataException)
            {
                corruptRejected = true;
            }
            catch (IOException)
            {
                corruptRejected = true;
            }
            if (!corruptRejected) throw new Exception("Corrupted deflate stream was not rejected.");
            log.Add("PASS dedupe: missing path without DEDUPE, orphan duplicate, tampered hash and corrupted deflate data all rejected");

            ProcessStartInfo psi = new ProcessStartInfo
            {
                FileName = Path.Combine(inst, UninstallerName),
                Arguments = "--silent --no-registry --dir \"" + inst + "\"",
                UseShellExecute = false,
                CreateNoWindow = true
            };
            using (Process proc = Process.Start(psi))
            {
                proc.WaitForExit();
                if (proc.ExitCode != 0) throw new Exception("Uninstaller exited with code " + proc.ExitCode);
            }
            string[] left = Directory.GetFiles(inst, "*", SearchOption.AllDirectories)
                .Where(f => !f.EndsWith(UninstallerName, StringComparison.OrdinalIgnoreCase)).ToArray();
            if (left.Length > 0) throw new Exception("Uninstall left deduplicated files: " + string.Join(", ", left));
            log.Add("PASS dedupe: uninstall removed every original and recreated path");
        }

        // payload.7z (LZMA2) through the shipped 7-Zip: dedupe, verify, tamper, uncertified entry, changed helper, uninstall.
        // Uses 7z.exe/7z.dll next to Setup, else a local 7-Zip install; skipped (and logged) when neither exists.
        private static void RunSevenZipSelfTest(string root, List<string> log)
        {
            string toolDir = AppDomain.CurrentDomain.BaseDirectory;
            if (!File.Exists(Path.Combine(toolDir, "7z.exe")))
            {
                toolDir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "7-Zip");
            }
            if (!File.Exists(Path.Combine(toolDir, "7z.exe")) || !File.Exists(Path.Combine(toolDir, "7z.dll")))
            {
                log.Add("SKIP 7z payload: no 7z.exe next to Setup or in Program Files\\7-Zip");
                return;
            }
            byte[] launcher = Encoding.UTF8.GetBytes("SYNTHETIC_LAUNCHER_STUB");
            byte[] tex = new byte[300000];
            for (int i = 0; i < tex.Length; i++) tex[i] = (byte)((i / 16) % 251);
            Dictionary<string, byte[]> stored = new Dictionary<string, byte[]>
            {
                { "Play Black & White.exe", launcher },
                { "game/rtx-remix/mods/a/tex.dds", tex },
            };
            Dictionary<string, byte[]> files = new Dictionary<string, byte[]>(stored)
            {
                { "game/rtx-remix/mods/b/tex copy.dds", tex },
            };

            Func<string, Dictionary<string, byte[]>, Dictionary<string, byte[]>, string> make = (name, inArchive, inManifest) =>
            {
                string pkg = Path.Combine(root, name);
                string src = Path.Combine(root, name + "-src");
                Directory.CreateDirectory(pkg);
                foreach (var kv in inArchive)
                {
                    string p = Path.Combine(src, kv.Key.Replace('/', '\\'));
                    Directory.CreateDirectory(Path.GetDirectoryName(p));
                    File.WriteAllBytes(p, kv.Value);
                }
                string list = Path.Combine(root, name + "-list.txt");
                File.WriteAllLines(list, inArchive.Keys.Select(k => k.Replace('/', '\\')), new UTF8Encoding(false));
                string archive = Path.Combine(pkg, "payload.7z");
                ProcessStartInfo psi = new ProcessStartInfo
                {
                    FileName = Path.Combine(toolDir, "7z.exe"),
                    Arguments = "a -t7z -m0=LZMA2 -mx=6 -scsUTF-8 -bso0 -bsp0 \"" + archive + "\" @\"" + list + "\"",
                    WorkingDirectory = src,
                    UseShellExecute = false,
                    CreateNoWindow = true
                };
                using (Process proc = Process.Start(psi))
                {
                    proc.WaitForExit();
                    if (proc.ExitCode != 0) throw new Exception("7z a failed in the fixture: " + proc.ExitCode);
                }
                List<string> lines = new List<string>
                {
                    "BWGIFT2",
                    "PACKAGE\tBlack & White RTX Enhanced",
                    "LAUNCHER\tPlay Black & White.exe",
                    "ZIP\t" + new FileInfo(archive).Length.ToString(CultureInfo.InvariantCulture) + "\t" + ComputeSha256(archive),
                    "ARCHIVE\t7z",
                };
                foreach (string t in new[] { "7z.exe", "7z.dll" })
                {
                    File.Copy(Path.Combine(toolDir, t), Path.Combine(pkg, t), true);
                    lines.Add("TOOL\t" + new FileInfo(Path.Combine(pkg, t)).Length.ToString(CultureInfo.InvariantCulture) + "\t" + ComputeSha256(Path.Combine(pkg, t)) + "\t" + t);
                }
                lines.Add("DEDUPE\t" + inArchive.Count.ToString(CultureInfo.InvariantCulture));
                foreach (var kv in inManifest.OrderBy(k => k.Key, StringComparer.Ordinal))
                {
                    lines.Add("FILE\t" + kv.Value.Length.ToString(CultureInfo.InvariantCulture) + "\t" + ShaOf(kv.Value) + "\t" + kv.Key);
                }
                File.WriteAllLines(Path.Combine(pkg, "payload.manifest"), lines, new UTF8Encoding(false));
                File.Copy(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, UninstallerName), Path.Combine(pkg, UninstallerName), true);
                return pkg;
            };

            string good = make("pkg-7z", stored, files);
            if (new FileInfo(Path.Combine(good, "payload.7z")).Length >= tex.Length) throw new Exception("Fixture payload.7z is not compressed.");
            string inst = Path.Combine(root, "install-7z");
            Install(good, inst, false, false, false, null, null, null);
            foreach (var kv in files)
            {
                string p = Path.Combine(inst, kv.Key.Replace('/', '\\'));
                if (!File.Exists(p) || !File.ReadAllBytes(p).SequenceEqual(kv.Value)) throw new Exception("7z install wrong for: " + kv.Key);
            }
            log.Add("PASS 7z: LZMA2 payload extracted by the shipped 7-Zip, verified, duplicate recreated");

            Dictionary<string, byte[]> tampered = new Dictionary<string, byte[]>(files);
            tampered["game/rtx-remix/mods/a/tex.dds"] = (byte[])tex.Clone();
            tampered["game/rtx-remix/mods/a/tex.dds"][5] ^= 1;
            ExpectRejected(make("pkg-7z-sha", stored, tampered), Path.Combine(root, "install-7z-sha"), "7z tampered hash");

            Dictionary<string, byte[]> extra = new Dictionary<string, byte[]>(stored) { { "game/evil.dll", launcher } };
            string extraTarget = Path.Combine(root, "install-7z-extra");
            ExpectRejected(make("pkg-7z-extra", extra, files), extraTarget, "7z uncertified entry");
            if (Directory.Exists(extraTarget) && Directory.GetFiles(extraTarget, "*", SearchOption.AllDirectories).Length > 0)
            {
                throw new Exception("7z uncertified entry: files were extracted before the archive was refused.");
            }

            string changedTool = make("pkg-7z-tool", stored, files);
            using (FileStream fs = new FileStream(Path.Combine(changedTool, "7z.dll"), FileMode.Append)) fs.WriteByte(0);
            ExpectRejected(changedTool, Path.Combine(root, "install-7z-tool"), "Changed 7z.dll");
            log.Add("PASS 7z: tampered hash, uncertified entry (refused before extracting) and changed 7z.dll rejected");

            ProcessStartInfo un = new ProcessStartInfo
            {
                FileName = Path.Combine(inst, UninstallerName),
                Arguments = "--silent --no-registry --dir \"" + inst + "\"",
                UseShellExecute = false,
                CreateNoWindow = true
            };
            using (Process proc = Process.Start(un))
            {
                proc.WaitForExit();
                if (proc.ExitCode != 0) throw new Exception("Uninstaller exited with code " + proc.ExitCode);
            }
            string[] left = Directory.GetFiles(inst, "*", SearchOption.AllDirectories)
                .Where(f => !f.EndsWith(UninstallerName, StringComparison.OrdinalIgnoreCase)).ToArray();
            if (left.Length > 0) throw new Exception("Uninstall left 7z files: " + string.Join(", ", left));
            log.Add("PASS 7z: uninstall removed every extracted and recreated path");
        }

        internal static int RunSelfTest(string tempRoot)
        {
            PinnedLists.Testing = true;
            string root = Path.GetFullPath(tempRoot);
            Directory.CreateDirectory(root);
            string reportPath = Path.Combine(root, "setup-self-test.txt");
            List<string> log = new List<string>();
            try
            {
                string pkgDir = Path.Combine(root, "pkg");
                string installDir = Path.Combine(root, "install");
                string desktopDir = Path.Combine(root, "desktop");
                string startMenuDir = Path.Combine(root, "startmenu");
                Directory.CreateDirectory(pkgDir);
                Directory.CreateDirectory(desktopDir);
                Directory.CreateDirectory(startMenuDir);

                // Copy real uninstaller next to synthetic payload if available.
                string realUninstaller = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, UninstallerName);
                if (!File.Exists(realUninstaller))
                {
                    throw new FileNotFoundException("Uninstaller EXE missing next to Setup.", realUninstaller);
                }
                File.Copy(realUninstaller, Path.Combine(pkgDir, UninstallerName), true);

                // Create synthetic mini payload.zip + BWGIFT2 payload.manifest.
                var syntheticFiles = new Dictionary<string, byte[]>
                {
                    { "Play Black & White.exe", Encoding.UTF8.GetBytes("SYNTHETIC_LAUNCHER_STUB") },
                    { "remaster-version.txt", Encoding.ASCII.GetBytes("1.2.3-test.42") },
                    { "START HERE.txt", Encoding.UTF8.GetBytes("Black & White RTX Enhanced Self-Test\r\n") },
                    { "game/rtx.conf", Encoding.UTF8.GetBytes("rtx.enableRaytracing = True\r\n") },
                };

                string zipPath = Path.Combine(pkgDir, "payload.zip");
                using (FileStream fs = File.Create(zipPath))
                using (ZipArchive zip = new ZipArchive(fs, ZipArchiveMode.Create))
                {
                    foreach (var kv in syntheticFiles)
                    {
                        ZipArchiveEntry e = zip.CreateEntry(kv.Key, CompressionLevel.Optimal);
                        using (Stream s = e.Open())
                        {
                            s.Write(kv.Value, 0, kv.Value.Length);
                        }
                    }
                }

                string zipSha = ComputeSha256(zipPath);
                long zipBytes = new FileInfo(zipPath).Length;
                List<string> mLines = new List<string>
                {
                    "BWGIFT2",
                    "PACKAGE\tBlack & White RTX Enhanced",
                    "LAUNCHER\tPlay Black & White.exe",
                    "ZIP\t" + zipBytes.ToString(CultureInfo.InvariantCulture) + "\t" + zipSha
                };
                foreach (var kv in syntheticFiles.OrderBy(k => k.Key, StringComparer.Ordinal))
                {
                    using (SHA256 sha = SHA256.Create())
                    {
                        string fsha = BitConverter.ToString(sha.ComputeHash(kv.Value)).Replace("-", "").ToLowerInvariant();
                        mLines.Add("FILE\t" + kv.Value.Length.ToString(CultureInfo.InvariantCulture) + "\t" + fsha + "\t" + kv.Key);
                    }
                }
                File.WriteAllLines(Path.Combine(pkgDir, "payload.manifest"), mLines, new UTF8Encoding(false));
                log.Add("PASS synthetic BWGIFT2 manifest + payload.zip created");

                PayloadManifest testManifest = PayloadManifest.Load(Path.Combine(pkgDir, "payload.manifest"));
                long needed = RequiredBytes(testManifest, null, null, realUninstaller, 0);
                bool insufficient = false;
                try { CheckSpace(needed, needed - 1, "test"); }
                catch (IOException error) { insufficient = error.Message.Contains("Insufficient free space"); }
                if (!insufficient) throw new Exception("Accepted a one-byte shortage.");
                CheckSpace(needed, needed, "test");
                CheckSpace(needed, needed + 1, "test");
                bool overflow = false;
                try { RequiredBytes(testManifest, null, null, realUninstaller, long.MaxValue); }
                catch (OverflowException) { overflow = true; }
                if (!overflow) throw new Exception("Unchecked disk budget.");
                string low = Path.Combine(root, "disk-low");
                bool touched = false;
                insufficient = false;
                int stages = Directory.GetDirectories(root, "BW-partial-*").Length;
                try {
                    Install(pkgDir, low, null, true, true, false, desktopDir, startMenuDir,
                        (n,t,p) => { touched = true; }, stage => { touched = true; }, long.MaxValue / 2);
                }
                catch (IOException error) { insufficient = error.Message.Contains("Insufficient free space"); }
                if (!insufficient || touched || Directory.Exists(low) || Directory.GetDirectories(root, "BW-partial-*").Length != stages)
                    throw new Exception("Low-space check wrote into the destination.");
                if (LeftoverNote() != "") throw new Exception("Reported an unfinished folder that does not exist.");
                log.Add("PASS exact space boundary, overflow and low migration space rejected before extraction");

                string race = Path.Combine(root, "new-target-race");
                bool collision = false;
                try {
                    Install(pkgDir, race, null, false, false, false, null, null, null, stage => {
                        Directory.CreateDirectory(race);
                        File.WriteAllText(Path.Combine(race, "existing.txt"), "keep");
                    });
                }
                catch (IOException) { collision = true; }
                if (!collision || File.ReadAllText(Path.Combine(race, "existing.txt")) != "keep" ||
                    Directory.GetFileSystemEntries(race).Length != 1) throw new Exception("Destination race overwrote data.");
                string empty = Path.Combine(root, "Empty QA \u03a9");
                Directory.CreateDirectory(empty);
                Install(pkgDir, empty, false, false, false, null, null, null);
                if (!File.Exists(Path.Combine(empty, testManifest.LauncherRelPath)) ||
                    !File.Exists(Path.Combine(empty, "install-manifest.txt")) || File.Exists(Path.Combine(empty, Marker)))
                    throw new Exception("Existing empty destination incomplete.");
                log.Add("PASS empty Unicode destination, competing file preserved before promotion");
                foreach (bool exists in new[] { false, true })
                {
                    // Another program holds a new file for a moment: Setup waits, says so and finishes.
                    string busy = Path.Combine(root, exists ? "busy-existing" : "busy-new");
                    if (exists) Directory.CreateDirectory(busy);
                    int waits = 0;
                    Install(pkgDir, busy, null, false, false, false, null, null,
                        (n, t, text) => { if (text.StartsWith("Waiting for another program")) waits++; }, stage => {
                            FileStream scanner = File.OpenRead(Path.Combine(stage, testManifest.LauncherRelPath));
                            new System.Threading.Timer(x => scanner.Dispose(), null, 1200, System.Threading.Timeout.Infinite);
                        });
                    if (waits < 2 || !File.Exists(Path.Combine(busy, testManifest.LauncherRelPath)) || File.Exists(Path.Combine(busy, Marker)) ||
                        !File.Exists(Path.Combine(busy, "install-manifest.txt")) || LeftoverNote() != "")
                        throw new Exception("A file held for a moment stopped the installation.");
                }
                log.Add("PASS files held for a moment by another program: waited, then finished in a new and an existing folder");
                BusyWait = 1500;
                string interrupted = Path.Combine(root, "locked-launcher");
                Directory.CreateDirectory(interrupted);
                string abandoned = null;
                FileStream held = null;
                bool stopped = false;
                try {
                    Install(pkgDir, interrupted, null, false, false, false, null, null, null, stage => {
                        abandoned = stage;
                        held = File.OpenRead(Path.Combine(stage, testManifest.LauncherRelPath));
                    });
                }
                catch (IOException error) { stopped = (error.HResult & 0xffff) == 32 && error.Message.Contains("virus scanner"); }
                finally { if (held != null) held.Dispose(); }
                if (!stopped || File.Exists(Path.Combine(interrupted, testManifest.LauncherRelPath)) ||
                    !File.Exists(Path.Combine(interrupted, "install-manifest.txt")) ||
                    !File.Exists(Path.Combine(abandoned, testManifest.LauncherRelPath)) ||
                    !File.ReadAllText(Path.Combine(interrupted, Marker)).Contains("Do not launch") ||
                    !File.ReadAllText(Path.Combine(abandoned, Marker)).Contains("Do not launch"))
                    throw new Exception("Partial publication left an unmarked folder.");
                if (!LeftoverNote().Contains(abandoned) || !LeftoverNote().Contains("can delete that folder") ||
                    !LeftoverNote().Contains(interrupted))
                    throw new Exception("The failure message does not name the unfinished folders.");
                log.Add("PASS locked launcher leaves both stage and existing destination marked incomplete");

                // 1. Happy-path install + verify.
                Install(pkgDir, installDir, true, true, false, desktopDir, startMenuDir, null);
                if (LeftoverNote() != "") throw new Exception("Reported a finished installation as unfinished.");
                foreach (var kv in syntheticFiles)
                {
                    string p = Path.Combine(installDir, kv.Key.Replace('/', '\\'));
                    if (!File.Exists(p) || !File.ReadAllBytes(p).SequenceEqual(kv.Value))
                    {
                        throw new Exception("Extracted file mismatch: " + kv.Key);
                    }
                }
                var installed = InstallOwnership.Read(installDir, File.ReadAllLines(Path.Combine(installDir, "install-manifest.txt")));
                if (installed == null || !File.Exists(installed.Link(InstallOwnership.Desktop, desktopDir)) ||
                    !File.Exists(installed.Link(InstallOwnership.Menu, startMenuDir)))
                {
                    throw new Exception("Expected shortcuts were not created.");
                }
                if (!File.ReadAllLines(Path.Combine(installDir, "install-manifest.txt")).Contains("FILE\tremaster-version.txt"))
                    throw new Exception("Missing installed package version in uninstaller inventory.");
                log.Add("PASS tagged package version installed and listed for removal");
                log.Add("PASS extract, per-file SHA-256 verify, and shortcut creation");

                // 2. Tampered file hash rejection.
                string badPkgDir = Path.Combine(root, "pkg-bad-sha");
                Directory.CreateDirectory(badPkgDir);
                File.Copy(zipPath, Path.Combine(badPkgDir, "payload.zip"), true);
                string[] badLines = mLines.Select(l => l.Contains("START HERE.txt") ? l.Replace(l.Split('\t')[2], new string('0', 64)) : l).ToArray();
                File.WriteAllLines(Path.Combine(badPkgDir, "payload.manifest"), badLines, new UTF8Encoding(false));
                bool shaRejected = false;
                try
                {
                    Install(badPkgDir, Path.Combine(root, "install-bad-sha"), false, false, false, null, null, null);
                }
                catch (InvalidDataException)
                {
                    shaRejected = true;
                }
                if (!shaRejected) throw new Exception("Tampered SHA-256 was not rejected.");
                log.Add("PASS tampered SHA-256 rejected");

                // 3. Path traversal rejection.
                string travDir = Path.Combine(root, "pkg-trav");
                Directory.CreateDirectory(travDir);
                string travZip = Path.Combine(travDir, "payload.zip");
                using (FileStream fs = File.Create(travZip))
                using (ZipArchive zip = new ZipArchive(fs, ZipArchiveMode.Create))
                {
                    ZipArchiveEntry e = zip.CreateEntry("../escape.txt");
                    using (StreamWriter w = new StreamWriter(e.Open())) w.Write("evil");
                }
                string travSha = ComputeSha256(travZip);
                long travBytes = new FileInfo(travZip).Length;
                File.WriteAllLines(Path.Combine(travDir, "payload.manifest"), new[]
                {
                    "BWGIFT2",
                    "PACKAGE\tBlack & White RTX Enhanced",
                    "LAUNCHER\tPlay Black & White.exe",
                    "ZIP\t" + travBytes.ToString(CultureInfo.InvariantCulture) + "\t" + travSha,
                    "FILE\t4\t" + new string('a', 64) + "\tPlay Black & White.exe"
                }, new UTF8Encoding(false));
                bool travRejected = false;
                try
                {
                    Install(travDir, Path.Combine(root, "install-trav"), false, false, false, null, null, null);
                }
                catch (InvalidDataException)
                {
                    travRejected = true;
                }
                if (!travRejected) throw new Exception("Path traversal ZIP entry was not rejected.");
                log.Add("PASS ZIP path traversal rejected");

                // 4. Uninstall round-trip (keeping an unrelated user file intact).
                string userKeep = Path.Combine(installDir, "user-note.txt");
                File.WriteAllText(userKeep, "keep me");
                ProcessStartInfo psi = new ProcessStartInfo
                {
                    FileName = Path.Combine(installDir, UninstallerName),
                    Arguments = "--silent --no-registry --fixture-shortcuts --dir \"" + installDir + "\"",
                    UseShellExecute = false,
                    CreateNoWindow = true
                };
                using (Process proc = Process.Start(psi))
                {
                    proc.WaitForExit();
                    if (proc.ExitCode != 0)
                    {
                        throw new Exception("Uninstaller exited with code " + proc.ExitCode);
                    }
                }
                if (File.Exists(Path.Combine(installDir, "Play Black & White.exe")) ||
                    File.Exists(Path.Combine(installDir, "remaster-version.txt")) ||
                    File.Exists(Path.Combine(installDir, "game", "rtx.conf")) ||
                    File.Exists(installed.Link(InstallOwnership.Desktop, desktopDir)) ||
                    File.Exists(installed.Link(InstallOwnership.Menu, startMenuDir)))
                {
                    throw new Exception("Uninstaller left installed files or shortcuts behind.");
                }
                if (!File.Exists(userKeep))
                {
                    throw new Exception("Uninstaller deleted unrelated user file.");
                }
                log.Add("PASS uninstall round-trip removed payload + shortcuts and preserved user files");

                // Repeat both orders with actual .lnk files, a simulated registration store
                // and no registry access. Leave every historical shared shortcut untouched.
                string oldLink = Path.Combine(desktopDir, "Black & White RTX Enhanced.lnk");
                File.WriteAllText(oldLink, "legacy item");
                foreach (bool reverse in new[] { false, true })
                {
                    var keys = new Dictionary<string,Dictionary<string,object>>();
                    var copies = new List<InstallOwnership>();
                    foreach (string leaf in new[] { "one", "two" })
                    {
                        string folder = Path.Combine(root, (reverse ? "reverse " : "forward ") + leaf);
                        Install(pkgDir, folder, true, true, false, desktopDir, startMenuDir, null);
                        string inventory = Path.Combine(folder, "install-manifest.txt");
                        string[] rows = File.ReadAllLines(inventory);
                        InstallOwnership copy = InstallOwnership.Read(folder, rows);
                        if (copy == null || rows.Count(r => r.StartsWith("SHORTCUT\t")) != 2 ||
                            InstallOwnership.Read(folder, rows.Concat(new[] { copy.Header }).ToArray()) != null ||
                            InstallOwnership.Read(folder, new[] { rows[0], "# Installation\tbad" }) != null)
                            throw new Exception("Invalid installation identifier handling.");
                        copies.Add(copy);
                        keys.Add(copy.Key, copy.Registration(ProductTitle, "1.2.3-test.42"));
                        File.AppendAllText(inventory, "SHORTCUT\t" + oldLink + Environment.NewLine);
                        Directory.CreateDirectory(Path.Combine(folder, "user folder", "keep empty"));
                        File.WriteAllText(Path.Combine(folder, "world.sav"), leaf);
                        if (!File.Exists(copy.Link(InstallOwnership.Desktop, desktopDir)) ||
                            !File.Exists(copy.Link(InstallOwnership.Menu, startMenuDir))) throw new Exception("Missing per-copy link.");
                    }
                    if (reverse) copies.Reverse();
                    InstallOwnership first = copies[0], second = copies[1];
                    var record = keys[first.Key];
                    if (first.Tag == second.Tag || !first.Matches(k => record[k]) || first.Matches(k => keys[second.Key][k]) ||
                        (string)record["DisplayVersion"] != "1.2.3-test.42" ||
                        (string)record["UninstallString"] != "\"" + Path.Combine(first.Folder, UninstallerName) + "\"")
                        throw new Exception("Uninstall records were not isolated.");
                    foreach (string field in new[] { "InstallLocation", "UninstallString", "InstallationId" })
                    {
                        object original = record[field];
                        record[field] = "different";
                        if (first.Matches(k => record[k])) throw new Exception("Accepted changed registration " + field);
                        record[field] = original;
                    }
                    string redirected = first.Link(InstallOwnership.Desktop, desktopDir);
                    CreateShortcut(redirected, Path.Combine(second.Folder, "Play Black & White.exe"), second.Folder, "Changed by the player");
                    string retained = ComputeSha256(redirected);
                    foreach (var copy in copies)
                    {
                        var run = new ProcessStartInfo {
                            FileName = Path.Combine(copy.Folder, UninstallerName),
                            Arguments = "--silent --no-registry --fixture-shortcuts --dir \"" + copy.Folder + "\"",
                            UseShellExecute = false, CreateNoWindow = true
                        };
                        using (var proc = Process.Start(run))
                        {
                            proc.WaitForExit();
                            if (proc.ExitCode != 0) throw new Exception("Side-by-side removal failed.");
                        }
                        if (!copy.Matches(k => keys[copy.Key][k]) || !keys.Remove(copy.Key) ||
                            File.Exists(copy.Link(InstallOwnership.Menu, startMenuDir)) ||
                            File.Exists(Path.Combine(copy.Folder, "Play Black & White.exe")) ||
                            !Directory.Exists(Path.Combine(copy.Folder, "user folder", "keep empty")) ||
                            File.ReadAllText(Path.Combine(copy.Folder, "world.sav")) != (copy.Folder.EndsWith("one") ? "one" : "two") ||
                            ComputeSha256(redirected) != retained || File.ReadAllText(oldLink) != "legacy item")
                            throw new Exception("Removal affected an unrelated item.");
                        if (copy == first && (!keys.ContainsKey(second.Key) ||
                            !File.Exists(second.Link(InstallOwnership.Menu, startMenuDir)) ||
                            !File.Exists(second.Link(InstallOwnership.Desktop, desktopDir)) ||
                            !File.Exists(Path.Combine(second.Folder, "Play Black & White.exe"))))
                            throw new Exception("Removal affected the second installation.");
                    }
                    if (keys.Count != 0 || File.Exists(second.Link(InstallOwnership.Desktop, desktopDir)))
                        throw new Exception("The other installation left an owned item.");
                    log.Add("PASS separate install IDs, simulated registration ownership, real shortcuts and user files, reverse=" + reverse);
                }

                RunGameFilesSelfTest(root, pkgDir, log);
                string occupied = Path.Combine(root, "occupied");
                Directory.CreateDirectory(occupied);
                string existing = Path.Combine(occupied, "user.txt");
                File.WriteAllText(existing, "keep me");
                bool rejectedOverlay = false;
                try { Install(pkgDir, occupied, false, false, false, null, null, null); }
                catch (IOException) { rejectedOverlay = true; }
                if (!rejectedOverlay || File.ReadAllText(existing) != "keep me" ||
                    Directory.EnumerateFileSystemEntries(occupied).Count() != 1)
                    throw new Exception("Non-empty target was not protected.");
                log.Add("PASS refused a non-empty install folder and preserved unrelated files");
                RunDedupeSelfTest(root, log);
                RunSevenZipSelfTest(root, log);
                RunLooseFilesSelfTest(root, log);

                File.WriteAllLines(reportPath, log, new UTF8Encoding(false));
                return 0;
            }
            catch (Exception ex)
            {
                log.Add("FAIL " + ex);
                File.WriteAllLines(reportPath, log, new UTF8Encoding(false));
                return 1;
            }
        }
    }

    // Explorer folder picker for both editable fields. As in CompactPatch,
    // only the COM methods with arguments are used. The installer still
    // validates the final paths, whether they came from Browse or the keyboard.
    internal static class InstallerFolders
    {
        [ComImport, Guid("DC1C5A9C-E88A-4DDE-A5A1-60F82A20AEF7")]
        private class FileOpenDialog { }
        [ComImport, Guid("42F85136-DB7E-439C-85F1-E4075D135FC8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IFileDialog
        {
            [PreserveSig] int Show(IntPtr owner);
            void SetFileTypes();
            void SetFileTypeIndex();
            void GetFileTypeIndex();
            void Advise();
            void Unadvise();
            void SetOptions(uint flags);
            void GetOptions(out uint flags);
            void SetDefaultFolder(IShellItem item);
            void SetFolder(IShellItem item);
            void GetFolder(out IShellItem item);
            void GetCurrentSelection();
            void SetFileName();
            void GetFileName();
            void SetTitle([MarshalAs(UnmanagedType.LPWStr)] string title);
            void SetOkButtonLabel([MarshalAs(UnmanagedType.LPWStr)] string title);
            void SetFileNameLabel();
            void GetResult(out IShellItem item);
        }
        [ComImport, Guid("43826D1E-E718-42EE-BC55-A1E261C37BFE"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IShellItem
        {
            void BindToHandler();
            void GetParent();
            void GetDisplayName(uint kind, out IntPtr name);
        }
        [DllImport("shell32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
        private static extern int SHCreateItemFromParsingName(string path, IntPtr bind, ref Guid iid, out IShellItem result);

        // Windows "Copy as path" wraps the path in quotes.
        internal static string Read(string input)
        {
            string path = input.Trim();
            return path.Length >= 2 && path[0] == '"' && path[path.Length - 1] == '"'
                ? path.Substring(1, path.Length - 2) : path;
        }

        // What is wrong with a typed install folder, or null. "Games" alone would land beside Setup.
        internal static string Problem(string path)
        {
            if (String.IsNullOrWhiteSpace(path)) return "Choose an install folder first. Type a full path or use Browse.";
            string root;
            try { root = Path.GetPathRoot(path); }
            catch (ArgumentException) { return "This folder name has characters Windows does not allow:\n" + path; }
            return root.Length < 3 ? "Give the full path of the install folder, for example D:\\Games\\Black & White RTX." : null;
        }

        // New destinations may have several path components yet to create.
        private static string StartFolder(string input)
        {
            string path = Read(input);
            try
            {
                if (Path.IsPathRooted(path))
                    for (var d = new DirectoryInfo(path); d != null; d = d.Parent)
                        if (d.Exists) return d.FullName;
            }
            catch (ArgumentException) { }
            catch (NotSupportedException) { }
            catch (IOException) { }
            return null;
        }

        internal static void Browse(Form owner, TextBox field, string title)
        {
            try
            {
                string selected = Pick(owner.Handle, StartFolder(field.Text), title);
                if (selected != null) field.Text = selected;
            }
            catch (Exception ex)
            {
                MessageBox.Show(owner, "Windows could not select a folder. Type or paste a full path instead.\n\n" +
                    ex.Message, title, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                field.Focus();
            }
        }

        private static string Pick(IntPtr owner, string start, string title)
        {
            var dialog = (IFileDialog)new FileOpenDialog();
            IShellItem initial = null, result = null;
            IntPtr value = IntPtr.Zero;
            try
            {
                uint options;
                dialog.GetOptions(out options);
                // PICKFOLDERS | FORCEFILESYSTEM | PATHMUSTEXIST | NOCHANGEDIR | DONTADDTORECENT
                dialog.SetOptions(options | 0x20u | 0x40u | 0x800u | 0x8u | 0x02000000u);
                dialog.SetTitle(title);
                dialog.SetOkButtonLabel("Select folder");
                Guid iid = typeof(IShellItem).GUID;
                if (start != null && SHCreateItemFromParsingName(start, IntPtr.Zero, ref iid, out initial) == 0)
                    dialog.SetFolder(initial);
                int hr = dialog.Show(owner);
                if (hr == unchecked((int)0x800704c7)) return null;
                Marshal.ThrowExceptionForHR(hr);
                dialog.GetResult(out result);
                result.GetDisplayName(0x80058000, out value); // SIGDN_FILESYSPATH
                return Marshal.PtrToStringUni(value);
            }
            finally
            {
                if (value != IntPtr.Zero) Marshal.FreeCoTaskMem(value);
                if (result != null) Marshal.ReleaseComObject(result);
                if (initial != null) Marshal.ReleaseComObject(initial);
                Marshal.ReleaseComObject(dialog);
            }
        }
    }

    internal sealed class SetupForm : Form
    {
        private readonly TextBox _pathBox;
        private readonly CheckBox _desktopCheck;
        private readonly CheckBox _startMenuCheck;
        private readonly ProgressBar _progress;
        private readonly Label _status;
        private readonly Button _installBtn;
        private readonly Button _browseBtn;

        private bool _installing;

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            base.OnFormClosing(e);
            if (_installing && e.CloseReason == CloseReason.UserClosing)
            {
                e.Cancel = true;
                _status.Text = "Installation is still running. Wait for verification to finish.";
            }
        }

        internal SetupForm()
        {
            Text = InstallerCore.ProductTitle + " — Setup";
            ClientSize = new Size(560, 260);
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;

            Label title = new Label
            {
                UseMnemonic = false,
                Text = "Install Black & White RTX Remaster",
                Font = new Font(SystemFonts.MessageBoxFont.FontFamily, 10.5f, FontStyle.Bold),
                Location = new Point(16, 14),
                Size = new Size(528, 24)
            };
            Label dirLabel = new Label
            {
                Text = "Install folder (new or empty). Type or paste a full path, or browse.",
                Location = new Point(16, 52),
                Size = new Size(528, 20)
            };
            _pathBox = new TextBox
            {
                AccessibleName = "Install folder",
                TabIndex = 1,
                Text = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs", "BlackAndWhiteRTXEnhanced"),
                Location = new Point(16, 74),
                Size = new Size(440, 24)
            };
            _browseBtn = new Button
            {
                Text = "&Browse...",
                AccessibleName = "Browse for install folder",
                TabIndex = 2,
                Location = new Point(464, 73),
                Size = new Size(80, 25)
            };
            _browseBtn.Click += (s, e) => InstallerFolders.Browse(this, _pathBox, "Select a new or empty install folder");
            _desktopCheck = new CheckBox
            {
                TabIndex = 5,
                Text = "Create Desktop shortcut",
                Checked = true,
                Location = new Point(16, 110),
                Size = new Size(220, 22)
            };
            _startMenuCheck = new CheckBox
            {
                TabIndex = 6,
                Text = "Create Start Menu shortcut",
                Checked = true,
                Location = new Point(250, 110),
                Size = new Size(240, 22)
            };
            _progress = new ProgressBar
            {
                Location = new Point(16, 148),
                Size = new Size(528, 22),
                Minimum = 0,
                Maximum = 100
            };
            _status = new Label
            {
                UseMnemonic = false,
                Text = "Ready to install. Verifies every file with SHA-256.",
                Location = new Point(16, 178),
                Size = new Size(528, 22)
            };
            _installBtn = new Button
            {
                TabIndex = 7,
                Text = "Install",
                Location = new Point(444, 212),
                Size = new Size(100, 30)
            };
            _installBtn.Click += OnInstallClick;

            Controls.AddRange(new Control[] { title, dirLabel, _pathBox, _browseBtn, _desktopCheck, _startMenuCheck, _progress, _status, _installBtn });

            if (InstallerCore.NeedsGameFolder(AppDomain.CurrentDomain.BaseDirectory))
            {
                const int shift = 56;
                foreach (Control c in new Control[] { _desktopCheck, _startMenuCheck, _progress, _status, _installBtn })
                {
                    c.Top += shift;
                }
                ClientSize = new Size(ClientSize.Width, ClientSize.Height + shift);
                List<string> found = GameRequirements.DetectGameFolders();
                if (found.Count > 1)
                {
                    // Offer a copy whose game program is a supported version before any other.
                    try
                    {
                        GameRequirements known = GameRequirements.Load(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, GameRequirements.FileName));
                        found = found.OrderBy(f => known.KnowsProgram(f) ? 0 : 1).ToList();
                    }
                    catch (Exception) { }
                }
                _checkBtn = new Button
                {
                    TabIndex = 7,
                    Text = "&Check my files",
                    AccessibleName = "Check the download and the original game without installing",
                    Location = new Point(16, 212 + shift),
                    Size = new Size(130, 30)
                };
                _checkBtn.Click += OnCheckClick;
                Controls.Add(_checkBtn);
                _installBtn.TabIndex = 8;
                Label gameLabel = new Label
                {
                    UseMnemonic = false,
                    Text = found.Count > 0 ? "Your Black & White folder (found automatically; its files are copied, never changed):"
                                           : "Your Black & White folder (the one containing runblack.exe):",
                    Location = new Point(16, 106),
                    Size = new Size(528, 20)
                };
                _gameBox = new TextBox
                {
                    AccessibleName = "Original game folder",
                    TabIndex = 3,
                    Text = found.Count > 0 ? found[0] : "",
                    Location = new Point(16, 128),
                    Size = new Size(440, 24)
                };
                _gameBrowseBtn = new Button
                {
                    Text = "B&rowse...",
                    AccessibleName = "Browse for original game folder",
                    TabIndex = 4,
                    Location = new Point(464, 127),
                    Size = new Size(80, 25)
                };
                const string originalTitle = "Select the Black & White folder containing runblack.exe";
                _gameBrowseBtn.Click += (s, e) => InstallerFolders.Browse(this, _gameBox, originalTitle);
                Controls.AddRange(new Control[] { gameLabel, _gameBox, _gameBrowseBtn });
                _status.Text = "Ready. Setup checks the files first, then verifies each one as it installs.";
            }
        }

        private TextBox _gameBox;
        private Button _gameBrowseBtn;
        private Button _checkBtn = null; // Only in the Setup for owners of the game.

        private void ShowProgress(int done, int total, string rel)
        {
            int pct = total > 0 ? (int)((done * 100L) / total) : 100;
            BeginInvoke((Action)(() =>
            {
                _progress.Value = Math.Min(100, Math.Max(0, pct));
                _status.Text = rel.StartsWith("Checking ", StringComparison.Ordinal) ? rel
                    : string.Format(CultureInfo.InvariantCulture, "Installing ({0}/{1}): {2}", done, total, rel);
            }));
        }

        private async void OnCheckClick(object sender, EventArgs e)
        {
            string gameDir = InstallerFolders.Read(_gameBox.Text), message = null;
            foreach (Control c in Controls) if (c is Button || c is TextBox || c is CheckBox) c.Enabled = false;
            _status.Text = "Checking the download and your Black & White files ...";
            _progress.Value = 0;
            bool good = false;
            try
            {
                good = await Task.Run(() => InstallerCore.CheckFiles(AppDomain.CurrentDomain.BaseDirectory, gameDir, ShowProgress, out message));
            }
            catch (Exception ex) { message = "The check could not finish:\n" + ex.Message; }
            if (IsDisposed) return;
            _progress.Value = good ? 100 : 0;
            _status.Text = good ? "Every needed file is right. Ready to install." : "Some files need attention before you install.";
            MessageBox.Show(this, message, InstallerCore.ProductTitle, MessageBoxButtons.OK, good ? MessageBoxIcon.Information : MessageBoxIcon.Warning);
            ReenableInputs();
        }

        private async void OnInstallClick(object sender, EventArgs e)
        {
            string problem = InstallerFolders.Problem(InstallerFolders.Read(_pathBox.Text));
            if (problem != null)
            {
                MessageBox.Show(this, problem, InstallerCore.ProductTitle, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                _pathBox.Focus();
                return;
            }
            _installing = true;
            _status.Text = "Starting ...";
            _progress.Value = 0;
            _desktopCheck.Enabled = _startMenuCheck.Enabled = false;
            _installBtn.Enabled = false;
            _browseBtn.Enabled = false;
            _pathBox.Enabled = false;
            string dest = InstallerFolders.Read(_pathBox.Text);
            bool desktop = _desktopCheck.Checked;
            bool startMenu = _startMenuCheck.Checked;
            string sourceDir = AppDomain.CurrentDomain.BaseDirectory;
            string gameDir = _gameBox != null ? InstallerFolders.Read(_gameBox.Text) : null;
            if (_gameBox != null)
            {
                _gameBox.Enabled = false;
                _gameBrowseBtn.Enabled = false;
                if (_checkBtn != null) _checkBtn.Enabled = false;
                _status.Text = "Checking your Black & White files ...";
            }

            try
            {
                await Task.Run(() => InstallerCore.Install(
                    sourceDir, dest, gameDir, desktop, startMenu, true, null, null, ShowProgress));
                _progress.Value = 100;
                _installing = false;
                _status.Text = "Installation complete!";
                bool spare = Directory.Exists(Path.Combine(sourceDir, LooseFiles.Folder)) && !dest.StartsWith(sourceDir, StringComparison.OrdinalIgnoreCase);
                MessageBox.Show("Installation complete! Launch via Play Black & White.exe." +
                    (spare ? "\n\nTo free disk space you can now delete the download and the folder you extracted it to." : ""), InstallerCore.ProductTitle, MessageBoxButtons.OK, MessageBoxIcon.Information);
                Close();
            }
            catch (GameFilesException ex)
            {
                _status.Text = "Your Black & White folder cannot be used yet.";
                MessageBox.Show(ex.Message + InstallerCore.LeftoverNote(), InstallerCore.ProductTitle, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                ReenableInputs();
            }
            catch (Exception ex)
            {
                _status.Text = "Installation failed.";
                MessageBox.Show("Installation failed:\n" + ex.Message + InstallerCore.LeftoverNote() +
                    "\n\nWhen the cause is fixed, run Setup again with a new or empty folder.",
                    InstallerCore.ProductTitle, MessageBoxButtons.OK, MessageBoxIcon.Error);
                ReenableInputs();
            }
        }

        private void ReenableInputs()
        {
            _installing = false;
            _desktopCheck.Enabled = _startMenuCheck.Enabled = true;
            _installBtn.Enabled = true;
            _browseBtn.Enabled = true;
            _pathBox.Enabled = true;
            if (_gameBox != null)
            {
                _gameBox.Enabled = true;
                _gameBrowseBtn.Enabled = true;
                if (_checkBtn != null) _checkBtn.Enabled = true;
            }
        }
    }

    internal static class Program
    {
        [STAThread]
        internal static int Main(string[] args)
        {
            if (args.Length == 2 && string.Equals(args[0], "--self-test", StringComparison.OrdinalIgnoreCase))
            {
                return InstallerCore.RunSelfTest(args[1]);
            }
            // Setup.exe --check-files <Black & White folder>: the window's "Check my files". 0 when all is right.
            if (args.Length == 2 && args[0] == "--check-files")
            {
                string message;
                bool good;
                try { good = InstallerCore.CheckFiles(AppDomain.CurrentDomain.BaseDirectory, args[1], null, out message); }
                catch (Exception e) { Console.Error.WriteLine(e.Message); return 2; }
                Console.WriteLine(message);
                return good ? 0 : 1;
            }
            // Unattended install for tests: Setup.exe --install <target> [--game <Black & White folder>]
            // No shortcuts and no uninstall registration; exit code 0 on success, the elapsed time on stdout.
            if (args.Length >= 2 && string.Equals(args[0], "--install", StringComparison.OrdinalIgnoreCase))
            {
                string game = args.Length == 4 && string.Equals(args[2], "--game", StringComparison.OrdinalIgnoreCase) ? args[3] : null;
                try
                {
                    Stopwatch sw = Stopwatch.StartNew();
                    InstallerCore.Install(AppDomain.CurrentDomain.BaseDirectory, args[1], game, false, false, false, null, null, null);
                    Console.WriteLine("INSTALLED in " + sw.Elapsed.TotalSeconds.ToString("F1", CultureInfo.InvariantCulture) + " s");
                    return 0;
                }
                catch (Exception ex)
                {
                    Console.Error.WriteLine("INSTALL FAILED: " + ex.Message + InstallerCore.LeftoverNote());
                    return 1;
                }
            }
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            try { PinnedLists.Check(AppDomain.CurrentDomain.BaseDirectory); }
            catch (Exception e)
            {
                MessageBox.Show(e.Message, InstallerCore.ProductTitle, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return 1;
            }
            Application.Run(new SetupForm());
            return 0;
        }
    }
}
