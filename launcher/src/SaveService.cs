using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Security.Cryptography;

namespace ReturnToEden
{
    internal sealed class RestorePlan : IDisposable
    {
        internal readonly string Folder, StageBoundary;
        internal readonly string[] Files;
        internal readonly ProfileState Profiles;
        internal readonly Dictionary<string, string> Digests;
        // Set by Preflight: creature files that the current profiles name but this installation does not have.
        internal string[] AbsentHere = new string[0];
        internal RestorePlan(string folder, string boundary, string[] files, ProfileState profiles = null, Dictionary<string, string> digests = null)
        { Folder = folder; StageBoundary = boundary; Files = files; Profiles = profiles; Digests = digests; }
        internal string CoverageNotice { get { return Profiles == null ?
            "This older backup contains files only. It cannot recreate profile metadata or creature data on a new user or PC." :
            Profiles.MissingSaveMetadata(Files) ? "Some saved profile folders have no registered metadata in this backup. Those profiles may need their original metadata." : ""; } }
        // Shown before the player confirms, because the safety copy cannot be complete in this case.
        internal string AbsentNotice { get {
            if (AbsentHere.Length == 0) return "";
            bool supplied = !AbsentHere.Except(Profiles.CreatureFiles, StringComparer.OrdinalIgnoreCase).Any();
            return (supplied ? "Your creature is not in this copy of the game yet. This backup will bring it in." :
                "One of your profiles has a creature that is not in this copy of the game or in this backup. That profile will stay as it is.") +
                Environment.NewLine + "The safety copy made first will not include it, so Restore Backup cannot use that copy later. " +
                "If you have played since making this backup, choose Cancel and make a new one where you last played.";
        } }
        public void Dispose()
        {
            if (!Directory.Exists(Folder)) return;
            string full = Path.GetFullPath(Folder);
            if (!full.StartsWith(Path.GetFullPath(StageBoundary).TrimEnd('\\') + "\\", StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("Restore staging is outside its expected folder.");
            LauncherPaths.RejectLink(full);
            foreach (string file in SaveService.FilesUnder(full)) LauncherPaths.RejectLink(file);
            Directory.Delete(full, true); // Only this newly created, validated staging folder.
        }
    }

    internal sealed class RestoreResult
    {
        internal string CurrentBackup;
        internal int RestoredFiles;
        internal int RestoredProfiles, RestoredCreatures;
        internal string[] AbsentHere = new string[0];
        internal string SafetyNotice { get { return AbsentHere.Length == 0 ? "" :
            "The safety copy holds your earlier worlds and profile, but not the creature, because it was not in this copy of the game. " +
            "Keep it. Restore Backup cannot use it."; } }
    }

    internal static class SaveService
    {
        const int MaximumEntries = 20000;
        const long MaximumBytes = 2L * 1024 * 1024 * 1024;
        internal static IEnumerable<string> FilesUnder(string root)
        {
            if (!Directory.Exists(root)) yield break;
            LauncherPaths.RejectLink(root);
            Stack<string> folders = new Stack<string>(); folders.Push(root);
            while (folders.Count > 0) {
                string folder = folders.Pop();
                LauncherPaths.RejectLink(folder);
                foreach (string item in Directory.GetFileSystemEntries(folder)) {
                    LauncherPaths.RejectLink(item);
                    if (Directory.Exists(item)) folders.Push(item);
                    else yield return item;
                }
            }
        }
        static string Relative(string root, string full)
        {
            string boundary = Path.GetFullPath(root).TrimEnd('\\') + "\\";
            if (!Path.GetFullPath(full).StartsWith(boundary, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("A save file is outside the saves folder.");
            return full.Substring(boundary.Length).Replace('\\', '/');
        }
        internal static string Backup(string saves, string backups, Func<bool> gameRunning, bool allowEmpty)
        { return Backup(saves, backups, null, null, gameRunning, allowEmpty); }
        internal static string Backup(LauncherPaths paths, IProfileStore profiles, Func<bool> gameRunning, bool allowEmpty)
        { return Backup(paths.Saves, paths.Backups, paths.Game, profiles, gameRunning, allowEmpty); }
        static string CreatureRoot(string game)
        { return LauncherPaths.Child(game, @"Scripts\CreatureMind"); }
        internal static string Digest(string file)
        {
            LauncherPaths.RejectLink(file);
            using (FileStream input = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.Read))
            using (SHA256 hash = SHA256.Create()) return Convert.ToBase64String(hash.ComputeHash(input));
        }
        internal static string Backup(string saves, string backups, string game, IProfileStore profiles, Func<bool> gameRunning, bool allowEmpty)
        {
            if (gameRunning()) throw new InvalidOperationException("Please exit Black & White before backing up or restoring saves.");
            LauncherPaths.RejectLink(saves); LauncherPaths.RejectLink(backups);
            string[] files = FilesUnder(saves).ToArray();
            string[] relativeFiles = files.Select(f => Relative(saves, f)).ToArray();
            if (relativeFiles.Any(ProfileState.IsReserved)) throw new InvalidDataException("A save path conflicts with the reserved backup metadata namespace.");
            ProfileState state = profiles == null ? null : ProfileState.Capture(profiles, relativeFiles);
            Dictionary<string, string> creatures = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            if (state != null) {
                string root = CreatureRoot(game); LauncherPaths.RejectLink(root);
                foreach (string name in state.ReferencedCreatures()) {
                    string path = LauncherPaths.Child(root, name); LauncherPaths.RejectLink(path);
                    if (Directory.Exists(path)) throw new InvalidDataException("A creature file conflicts with a directory.");
                    if (!File.Exists(path)) continue;
                    if (new FileInfo(path).Length > ProfileState.MaximumCreatureBytes) throw new InvalidDataException("A referenced creature file is too large.");
                    creatures.Add(name, path); state.CreatureFiles.Add(name);
                }
            }
            byte[] metadata = state == null ? null : state.Serialize(relativeFiles);
            if (files.Length == 0 && !allowEmpty && (state == null || state.Profiles.Count == 0)) throw new InvalidOperationException("There are no saves or registered selected profiles to back up yet.");
            if (files.Length + creatures.Count + (metadata == null ? 0 : 1) > MaximumEntries ||
                files.Concat(creatures.Values).Sum(p => new FileInfo(p).Length) + (metadata == null ? 0 : metadata.Length) > MaximumBytes)
                throw new InvalidDataException("The saves folder is too large for a backup.");
            Directory.CreateDirectory(backups);
            string output = LauncherPaths.Child(backups, "Black and White " + DateTime.Now.ToString("yyyy-MM-dd HH-mm-ss-fff") +
                " " + Guid.NewGuid().ToString("N").Substring(0, 6) + ".zip");
            string temporary = output + ".tmp";
            try {
                using (FileStream stream = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                using (ZipArchive archive = new ZipArchive(stream, ZipArchiveMode.Create)) {
                    foreach (string file in files) {
                        LauncherPaths.RejectLink(file);
                        ZipArchiveEntry entry = archive.CreateEntry(Relative(saves, file), CompressionLevel.Optimal);
                        DateTime modified = File.GetLastWriteTime(file);
                        if (modified.Year >= 1980 && modified.Year <= 2107) entry.LastWriteTime = modified;
                        using (FileStream input = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.Read))
                        using (Stream destination = entry.Open()) input.CopyTo(destination);
                    }
                    if (metadata != null) {
                        using (Stream destination = archive.CreateEntry(ProfileState.Manifest, CompressionLevel.Optimal).Open()) destination.Write(metadata, 0, metadata.Length);
                        foreach (KeyValuePair<string, string> creature in creatures) {
                            LauncherPaths.RejectLink(creature.Value);
                            using (FileStream input = new FileStream(creature.Value, FileMode.Open, FileAccess.Read, FileShare.Read))
                            using (Stream destination = archive.CreateEntry(ProfileState.Creatures + creature.Key, CompressionLevel.Optimal).Open()) input.CopyTo(destination);
                        }
                    }
                }
                if (gameRunning()) throw new InvalidOperationException("The game started during the backup. Exit it and try again.");
                File.Move(temporary, output);
                return output;
            } finally { if (File.Exists(temporary)) File.Delete(temporary); }
        }

        internal static string ValidateName(string name)
        {
            if (String.IsNullOrWhiteSpace(name) || name.IndexOf('\0') >= 0 || name.StartsWith("/") || name.StartsWith("\\"))
                throw new InvalidDataException("The backup contains an invalid path.");
            string normalized = name.Replace('\\', '/').TrimEnd('/');
            string[] parts = normalized.Split('/');
            foreach (string part in parts) {
                if (part.Length == 0 || part == "." || part == ".." || part.EndsWith(".") || part.EndsWith(" ") ||
                    part.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0)
                    throw new InvalidDataException("The backup contains an unsafe path: " + name);
                string device = part.Split('.')[0].ToUpperInvariant();
                if (new[] { "CON", "PRN", "AUX", "NUL", "CLOCK$", "CONIN$", "CONOUT$" }.Contains(device) ||
                    (device.Length == 4 && (device.StartsWith("COM") || device.StartsWith("LPT")) &&
                    ((device[3] >= '0' && device[3] <= '9') || "¹²³".IndexOf(device[3]) >= 0)))
                    throw new InvalidDataException("The backup contains a reserved filename: " + name);
            }
            return String.Join("/", parts);
        }

        internal static RestorePlan Stage(string zip, string staging, Func<bool> gameRunning)
        {
            if (gameRunning()) throw new InvalidOperationException("Please exit Black & White before restoring saves.");
            LauncherPaths.RejectLink(zip); LauncherPaths.RejectLink(staging);
            Directory.CreateDirectory(staging);
            string folder = LauncherPaths.Child(staging, "restore-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(folder);
            RestorePlan plan = new RestorePlan(folder, staging, new string[0]);
            try {
                Dictionary<string, bool> names = new Dictionary<string, bool>(StringComparer.OrdinalIgnoreCase);
                List<string> files = new List<string>();
                using (FileStream input = File.OpenRead(zip)) {
                Dictionary<string, uint> crcs = ZipIntegrity.ExpectedCrc(input);
                using (ZipArchive archive = new ZipArchive(input, ZipArchiveMode.Read, false, System.Text.Encoding.GetEncoding(437))) {
                    if (archive.Entries.Count > MaximumEntries) throw new InvalidDataException("The backup contains too many files.");
                    long total = 0;
                    foreach (ZipArchiveEntry entry in archive.Entries) {
                        string relative = ValidateName(entry.FullName);
                        bool directory = entry.FullName.EndsWith("/") || entry.FullName.EndsWith("\\");
                        if ((((entry.ExternalAttributes >> 16) & 0xf000) == 0xa000) ||
                            (entry.ExternalAttributes & (int)FileAttributes.ReparsePoint) != 0)
                            throw new InvalidDataException("Linked entries are not supported in save backups.");
                        if (names.ContainsKey(relative)) throw new InvalidDataException("The backup contains duplicate filenames.");
                        names.Add(relative, directory);
                        checked { total += entry.Length; }
                        if (entry.Length < 0 || total > MaximumBytes) throw new InvalidDataException("The backup is too large.");
                        if (ProfileState.IsReserved(relative)) {
                            if (directory || (relative != ProfileState.Manifest && !relative.StartsWith(ProfileState.Creatures, StringComparison.Ordinal)))
                                throw new InvalidDataException("The backup uses an unsupported metadata namespace.");
                            if (relative == ProfileState.Manifest) {
                                if (entry.Length > ProfileState.MaximumManifest) throw new InvalidDataException("The profile manifest is too large.");
                            } else {
                                string name = relative.Substring(ProfileState.Creatures.Length);
                                ProfileState.CreatureName(name.StartsWith("Physique", StringComparison.Ordinal) ? name.Substring(8) : name);
                                if (entry.Length > ProfileState.MaximumCreatureBytes) throw new InvalidDataException("A creature entry is too large.");
                            }
                        }
                        LauncherPaths.Child(folder, relative.Replace('/', '\\'));
                    }
                    foreach (KeyValuePair<string, bool> item in names) {
                        string ancestor = item.Key;
                        while (ancestor.Contains("/")) {
                            ancestor = ancestor.Substring(0, ancestor.LastIndexOf('/'));
                            if (names.ContainsKey(ancestor) && !names[ancestor])
                                throw new InvalidDataException("The backup contains conflicting file and folder names.");
                        }
                    }
                    byte[] buffer = new byte[81920];
                    foreach (ZipArchiveEntry entry in archive.Entries) {
                        string relative = ValidateName(entry.FullName);
                        string path = LauncherPaths.Child(folder, relative.Replace('/', '\\'));
                        if (names[relative]) { Directory.CreateDirectory(path); continue; }
                        Directory.CreateDirectory(Path.GetDirectoryName(path));
                        long written = 0; uint crc = UInt32.MaxValue;
                        using (Stream source = entry.Open())
                        using (FileStream destination = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.None)) {
                            int count;
                            while ((count = source.Read(buffer, 0, buffer.Length)) != 0) {
                                written += count;
                                if (written > entry.Length || written > MaximumBytes)
                                    throw new InvalidDataException("A backup entry expands beyond its declared size.");
                                crc = ZipIntegrity.Accumulate(crc, buffer, count);
                                destination.Write(buffer, 0, count);
                            }
                        }
                        if (written != entry.Length) throw new InvalidDataException("A backup entry is incomplete.");
                        if (!crcs.ContainsKey(entry.FullName) || (crc ^ UInt32.MaxValue) != crcs[entry.FullName])
                            throw new InvalidDataException("A backup file failed its integrity check. Your current saves are unchanged.");
                        files.Add(relative);
                    }
                }
                }
                string[] saves = files.Where(f => !ProfileState.IsReserved(f)).ToArray();
                string[] creatureEntries = files.Where(f => f.StartsWith(ProfileState.Creatures, StringComparison.Ordinal)).ToArray();
                ProfileState profiles = null;
                if (files.Contains(ProfileState.Manifest, StringComparer.Ordinal)) {
                    profiles = ProfileState.Parse(LauncherPaths.Child(folder, ProfileState.Manifest.Replace('/', '\\')), saves);
                    if (!new HashSet<string>(creatureEntries.Select(f => f.Substring(ProfileState.Creatures.Length)), StringComparer.OrdinalIgnoreCase)
                        .SetEquals(profiles.CreatureFiles)) throw new InvalidDataException("The backup's creature payload does not match its profile manifest.");
                } else if (creatureEntries.Length != 0) throw new InvalidDataException("Creature data requires a validated profile manifest.");
                Dictionary<string, string> digests = files.ToDictionary(f => f, f => Digest(LauncherPaths.Child(folder, f.Replace('/', '\\'))), StringComparer.OrdinalIgnoreCase);
                if (gameRunning()) throw new InvalidOperationException("The game started while checking the backup. Exit it and try again.");
                return new RestorePlan(folder, staging, saves, profiles, digests);
            } catch { plan.Dispose(); throw; }
        }

        // Worlds and profiles belong to the Windows account, but creature files belong to one installation.
        // List the ones a profile names that are missing from the state and do not exist in this installation.
        // RejectLink refuses paths whose attributes cannot be read, so an unreadable file never counts as absent.
        static string[] NotInstalled(ProfileState state, string game)
        {
            string root = CreatureRoot(game); LauncherPaths.RejectLink(root);
            return state.ReferencedCreatures().Except(state.CreatureFiles, StringComparer.OrdinalIgnoreCase).Where(name => {
                string path = LauncherPaths.Child(root, name); LauncherPaths.RejectLink(path);
                return !File.Exists(path) && !Directory.Exists(path);
            }).OrderBy(name => name, StringComparer.Ordinal).ToArray();
        }
        // Stage remains available for inspecting older and incomplete backups.
        // Decide whether the archive can restore its own profile state independently.
        internal static string CoverageProblem(RestorePlan plan)
        { return CopyProblem(plan, new string[0]); }
        // A safety copy may also lack files that this installation never had. Any other gap is a problem.
        static string CopyProblem(RestorePlan plan, string[] absentHere)
        {
            ProfileState state = plan.Profiles;
            if (state == null) return ""; // Legacy files-only restore never merges profile data.
            if (state.MissingSaveMetadata(plan.Files))
                return "A saved world has no matching offline profile in this backup.";
            if (state.Current != null && ProfileState.WideString(state.Current.Bytes, 48).Length > 0 &&
                ProfileState.SelectedKey(state.Profiles.Select(p => p.Key), state.Current) == null)
                return "The selected profile is missing from this backup.";
            HashSet<string> expected = state.ReferencedCreatures(); expected.ExceptWith(absentHere);
            if (!expected.SetEquals(state.CreatureFiles))
                return "A creature's mind or physique is missing from this backup.";
            foreach (string name in state.CreatureFiles) {
                string path = LauncherPaths.Child(plan.Folder, (ProfileState.Creatures + name).Replace('/', '\\'));
                LauncherPaths.RejectLink(path);
                if (new FileInfo(path).Length == 0) return "A creature file in this backup is empty.";
            }
            return "";
        }

        internal static int Conflicts(RestorePlan plan, string saves)
        {
            LauncherPaths.RejectLink(saves);
            int conflicts = 0;
            foreach (string relative in plan.Files) {
                string target = LauncherPaths.Child(saves, relative.Replace('/', '\\'));
                if (Directory.Exists(target)) throw new InvalidDataException("A save folder conflicts with a file in this backup: " + relative);
                string ancestor = target;
                while (!ancestor.Equals(Path.GetFullPath(saves), StringComparison.OrdinalIgnoreCase)) {
                    LauncherPaths.RejectLink(ancestor);
                    ancestor = Path.GetDirectoryName(ancestor);
                    if (File.Exists(ancestor)) throw new InvalidDataException("A save file conflicts with a folder in this backup: " + relative);
                }
                if (File.Exists(target)) conflicts++;
            }
            return conflicts;
        }

        internal static RestoreResult Restore(RestorePlan plan, string saves, string backups, Func<bool> gameRunning)
        { return Restore(plan, saves, backups, null, null, gameRunning); }
        internal static RestoreResult Restore(RestorePlan plan, LauncherPaths paths, IProfileStore profiles, Func<bool> gameRunning)
        { return Restore(plan, paths.Saves, paths.Backups, paths.Game, profiles, gameRunning); }
        internal static void Preflight(RestorePlan plan, LauncherPaths paths, IProfileStore profiles)
        { Preflight(plan, paths.Saves, paths.Game, profiles); }
        static void Preflight(RestorePlan plan, string saves, string game, IProfileStore profiles)
        {
            Conflicts(plan, saves);
            if (plan.Digests != null) foreach (KeyValuePair<string, string> file in plan.Digests)
                if (Digest(LauncherPaths.Child(plan.Folder, file.Key.Replace('/', '\\'))) != file.Value)
                    throw new InvalidDataException("The backup file changed while it was being checked, so nothing was restored. Choose the backup again.");
            if (plan.Profiles == null) return;
            if (profiles == null || game == null) throw new InvalidDataException("This backup requires offline profile and creature restoration support.");
            plan.Profiles.Validate(plan.Files);
            string issue = CoverageProblem(plan);
            if (issue.Length != 0) {
                string[] missing = plan.Profiles.ReferencedCreatures().Except(plan.Profiles.CreatureFiles, StringComparer.OrdinalIgnoreCase)
                    .OrderBy(name => name, StringComparer.Ordinal).ToArray();
                throw new InvalidDataException("This backup is incomplete and cannot be restored. Nothing was changed. " + issue +
                    (missing.Length == 0 ? "" : " Missing: " + String.Join(", ", missing) + ".") +
                    Environment.NewLine + Environment.NewLine + FreshBackup);
            }
            string[] currentFiles = FilesUnder(saves).Select(f => Relative(saves, f)).ToArray();
            ProfileState current = ProfileState.Capture(profiles, currentFiles);
            HashSet<string> covered = new HashSet<string>(current.Profiles.Select(p => p.Key), StringComparer.OrdinalIgnoreCase);
            string[] existing = profiles.Keys();
            foreach (ProfileData incoming in plan.Profiles.Profiles) {
                if (existing.Contains(incoming.Key, StringComparer.OrdinalIgnoreCase) && !covered.Contains(incoming.Key))
                    throw new InvalidDataException("You already have a profile from this backup, but it has no saved worlds and is not selected, so the launcher cannot copy it first. " +
                        "Nothing was changed. Select that profile in the game, exit, then try again.");
                // Merge retains absent registry values. Never inherit a different world's creature.
                if (!incoming.Values.Any(v => v.Name == "file") &&
                    current.Profiles.Any(p => String.Equals(p.Key, incoming.Key, StringComparison.OrdinalIgnoreCase) &&
                        p.Values.Any(v => v.Name == "file")))
                    throw new InvalidDataException("This backup was made before your profile had a creature. Restoring it would mix the two, so nothing was changed. " +
                        "It can still be restored on a separate Windows account.");
            }
            string root = CreatureRoot(game); LauncherPaths.RejectLink(root);
            HashSet<string> currentCreatures = current.ReferencedCreatures();
            foreach (string name in plan.Profiles.CreatureFiles) {
                string target = LauncherPaths.Child(root, name); LauncherPaths.RejectLink(target);
                if (Directory.Exists(target)) throw new InvalidDataException("A creature file conflicts with a current directory.");
                if (File.Exists(target) && !currentCreatures.Contains(name))
                    throw new InvalidDataException("This copy of the game already has a creature file named " + name + " that your current profile does not use, so it would not be in the safety copy. " +
                        "Nothing was changed. Move that file somewhere safe, then try again.");
            }
            HashSet<string> changed = new HashSet<string>(plan.Profiles.Profiles.Select(p => p.Key), StringComparer.OrdinalIgnoreCase);
            foreach (string key in existing.Where(k => !changed.Contains(k))) {
                ProfileData other = profiles.Read(key);
                if (other == null) continue;
                ProfileState unrelated = new ProfileState(); unrelated.Profiles.Add(other);
                if (unrelated.ReferencedCreatures().Intersect(plan.Profiles.CreatureFiles, StringComparer.OrdinalIgnoreCase).Any())
                    throw new InvalidDataException("Another profile on this Windows account uses the same creature file as this backup. Nothing was changed, to protect that profile.");
            }
            // Replacing the profile would drop the only link to a creature that this launcher cannot copy.
            string[] absent = NotInstalled(current, game);
            foreach (ProfileData mine in current.Profiles) {
                string creature = ProfileState.CreatureOf(mine);
                ProfileData incoming = plan.Profiles.Profiles.FirstOrDefault(p => String.Equals(p.Key, mine.Key, StringComparison.OrdinalIgnoreCase));
                if (creature == null || incoming == null || String.Equals(creature, ProfileState.CreatureOf(incoming), StringComparison.OrdinalIgnoreCase)) continue;
                if (absent.Contains(creature, StringComparer.OrdinalIgnoreCase) || absent.Contains("Physique" + creature, StringComparer.OrdinalIgnoreCase))
                    throw new InvalidDataException("Your profile now has a different creature from the one in this backup, and that creature (" +
                        creature + ") is not complete in this copy of the game. Restoring would lose track of it, so nothing was changed." +
                        Environment.NewLine + Environment.NewLine + FreshBackup);
            }
            plan.AbsentHere = absent;
        }
        const string FreshBackup = "Open the copy of the game where you last played, choose Back Up Saves, then restore that new backup here.";
        // Compare with the reopened safety ZIP, not timestamps or the incoming backup.
        static bool CheckTarget(RestorePlan safety, string relative, string target)
        {
            LauncherPaths.RejectLink(target);
            string expected;
            bool existed = safety.Digests.TryGetValue(relative, out expected);
            if (Directory.Exists(target) || File.Exists(target) != existed || (existed && Digest(target) != expected))
                throw new IOException("Your saves or creature changed while the launcher was restoring. Close the game, let any file syncing finish, then make a new backup before trying again.");
            return existed;
        }
        static void CheckProfiles(RestorePlan safety, ProfileState incoming, IProfileStore profiles)
        {
            ProfileState live = ProfileState.Capture(profiles, safety.Files);
            live.CreatureFiles.AddRange(safety.Profiles.CreatureFiles);
            if (!live.Serialize(safety.Files).SequenceEqual(safety.Profiles.Serialize(safety.Files)) ||
                incoming.Profiles.Any(p => !live.Profiles.Any(q => String.Equals(p.Key, q.Key, StringComparison.OrdinalIgnoreCase))
                    && profiles.Read(p.Key) != null))
                throw new IOException("Your profile changed while the launcher was restoring. Close the game and make a new backup before trying again.");
        }
        static void CopyStaged(RestorePlan plan, RestorePlan safety, string relative, string target)
        {
            string source = LauncherPaths.Child(plan.Folder, relative.Replace('/', '\\'));
            LauncherPaths.RejectLink(source); LauncherPaths.RejectLink(target);
            Directory.CreateDirectory(Path.GetDirectoryName(target));
            string temporary = target + "." + Guid.NewGuid().ToString("N") + ".restore-tmp";
            try {
                File.Copy(source, temporary, false);
                if (plan.Digests != null && Digest(temporary) != plan.Digests[relative]) throw new InvalidDataException("A staged backup file changed during restore.");
                if (CheckTarget(safety, relative, target)) File.Replace(temporary, target, null);
                else File.Move(temporary, target);
            } finally { if (File.Exists(temporary)) File.Delete(temporary); }
        }
        internal static RestoreResult Restore(RestorePlan plan, string saves, string backups, string game, IProfileStore profiles, Func<bool> gameRunning)
        {
            if (gameRunning()) throw new InvalidOperationException("Please exit Black & White before restoring saves.");
            Preflight(plan, saves, game, profiles);
            // Always preserve a timestamped snapshot, even when the current saves are empty.
            string current = Backup(saves, backups, game, profiles, gameRunning, true);
            // Reopen the actual ZIP before touching any current save or profile.
            using (RestorePlan safety = Stage(current, plan.StageBoundary, gameRunning)) {
                // A new installation has no copy of the creature to protect. The archive still shows that it is absent.
                // A file that was here at the first check and has gone since is a change, not a gap.
                string[] absent = plan.Profiles == null ? new string[0] :
                    NotInstalled(safety.Profiles, game).Intersect(plan.AbsentHere, StringComparer.OrdinalIgnoreCase).ToArray();
                string issue = CopyProblem(safety, absent);
                if (issue.Length != 0 && (plan.Profiles != null || Conflicts(plan, saves) != 0))
                    throw new InvalidDataException("Nothing was changed. The launcher copies your current progress before restoring, and that copy is incomplete. " +
                        issue.Replace("this backup", "that copy") + " Check the copy of the game where you last played." +
                        Environment.NewLine + Environment.NewLine + "The incomplete copy is here:" + Environment.NewLine + current);
                Preflight(plan, saves, game, profiles);
                // Fail before writing even the first file if any destination has changed.
                foreach (string relative in plan.Files)
                    CheckTarget(safety, relative, LauncherPaths.Child(saves, relative.Replace('/', '\\')));
                if (plan.Profiles != null) {
                    foreach (string name in plan.Profiles.CreatureFiles.Union(absent, StringComparer.OrdinalIgnoreCase))
                        CheckTarget(safety, ProfileState.Creatures + name, LauncherPaths.Child(CreatureRoot(game), name));
                    CheckProfiles(safety, plan.Profiles, profiles);
                }
                RestoreResult result = new RestoreResult { CurrentBackup = current, AbsentHere = absent };
                try {
                    foreach (string relative in plan.Files) {
                        if (gameRunning()) throw new InvalidOperationException("The game started during restore.");
                        string target = LauncherPaths.Child(saves, relative.Replace('/', '\\'));
                        CopyStaged(plan, safety, relative, target); result.RestoredFiles++;
                    }
                    if (plan.Profiles != null) {
                        foreach (string name in plan.Profiles.CreatureFiles) {
                            if (gameRunning()) throw new InvalidOperationException("The game started during restore.");
                            CopyStaged(plan, safety, ProfileState.Creatures + name, LauncherPaths.Child(CreatureRoot(game), name)); result.RestoredCreatures++;
                        }
                        CheckProfiles(safety, plan.Profiles, profiles);
                        profiles.Merge(plan.Profiles, () => { if (gameRunning()) throw new InvalidOperationException("The game started during profile restore."); }, safety.Profiles);
                        result.RestoredProfiles = plan.Profiles.Profiles.Count;
                    }
                    // Files absent from the selected backup are intentionally retained.
                    return result;
                } catch (Exception error) {
                    throw new IOException("The restore stopped before it finished. " + error.Message + Environment.NewLine + Environment.NewLine +
                        "Before playing, run Restore Backup again. Your earlier progress is saved here:" + Environment.NewLine + current +
                        (result.AbsentHere.Length == 0 ? "" : Environment.NewLine + Environment.NewLine + result.SafetyNotice), error);
                }
            }
        }
    }
}
