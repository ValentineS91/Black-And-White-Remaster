using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using System.Xml.Linq;
using Microsoft.Win32;

namespace ReturnToEden
{
    internal static partial class LauncherSelfTest
    {
        static readonly List<string> Results = new List<string>();
        static void Check(bool condition, string name)
        { if (!condition) throw new Exception("FAILED: " + name); Results.Add("PASS " + name); }
        static void Reject(Action action, string name)
        {
            bool rejected = false;
            try { action(); } catch (InvalidDataException) { rejected = true; }
            Check(rejected, name);
        }
        static void CreateZip(string path, params string[] names)
        {
            using (FileStream file = File.Create(path))
            using (ZipArchive zip = new ZipArchive(file, ZipArchiveMode.Create))
                foreach (string name in names) {
                    ZipArchiveEntry entry = zip.CreateEntry(name);
                    using (StreamWriter writer = new StreamWriter(entry.Open())) writer.Write("test");
                }
        }
        static string ReadEntry(string zip, string name)
        {
            using (FileStream file = File.OpenRead(zip))
            using (ZipArchive archive = new ZipArchive(file, ZipArchiveMode.Read))
            using (StreamReader reader = new StreamReader(archive.GetEntry(name).Open())) return reader.ReadToEnd();
        }
        sealed class FixtureProfiles : IProfileStore
        {
            internal readonly Dictionary<string, ProfileData> Data = new Dictionary<string, ProfileData>(StringComparer.OrdinalIgnoreCase);
            internal ProfileValue Current;
            internal int Writes;
            internal bool FailWrites;
            internal static ProfileValue Copy(ProfileValue value)
            { return value == null ? null : new ProfileValue { Name = value.Name, Kind = value.Kind, Bytes = (byte[])value.Bytes.Clone() }; }
            public string[] Keys() { return Data.Keys.ToArray(); }
            public ProfileValue Selector() { return Copy(Current); }
            public ProfileData Read(string key)
            {
                ProfileData source;
                if (!Data.TryGetValue(key, out source)) return null;
                ProfileData result = new ProfileData { Key = source.Key };
                foreach (ProfileValue value in source.Values.Where(v => ProfileState.ValueNames.Contains(v.Name, StringComparer.Ordinal))) result.Values.Add(Copy(value));
                return result;
            }
            public void Merge(ProfileState state, Action beforeWrite, ProfileState safety)
            {
                foreach (ProfileData incoming in state.Profiles) {
                    beforeWrite(); if (FailWrites) throw new IOException("Synthetic registry write failure.");
                    ProfileData target;
                    if (!Data.TryGetValue(incoming.Key, out target)) { target = new ProfileData { Key = incoming.Key }; Data.Add(incoming.Key, target); }
                    foreach (ProfileValue value in incoming.Values) {
                        beforeWrite(); target.Values.RemoveAll(v => v.Name.Equals(value.Name, StringComparison.OrdinalIgnoreCase)); target.Values.Add(Copy(value)); Writes++;
                    }
                }
                beforeWrite(); Current = Copy(state.Current); Writes++;
            }
        }
        static ProfileValue Wide(string name, string value, RegistryValueKind kind)
        { return new ProfileValue { Name = name, Kind = kind, Bytes = Encoding.Unicode.GetBytes(value + "\0") }; }
        static ProfileData FixtureProfile(string key, string file)
        {
            ProfileData profile = new ProfileData { Key = key };
            profile.Values.Add(Wide("file", file, RegistryValueKind.String));
            profile.Values.Add(Wide("creature name", "Fixture", RegistryValueKind.Binary));
            profile.Values.Add(new ProfileValue { Name = "LoveBuckets", Kind = RegistryValueKind.Binary, Bytes = BitConverter.GetBytes(1.25) });
            foreach (string name in ProfileState.DWords) profile.Values.Add(new ProfileValue { Name = name, Kind = RegistryValueKind.DWord, Bytes = new byte[] { 255, 255, 255, 255 } });
            profile.Values.Add(Wide("login password", "fixture-secret-omitted", RegistryValueKind.Binary));
            profile.Values.Add(Wide("login name", "fixture-login-omitted", RegistryValueKind.Binary));
            return profile;
        }
        static void RewriteZip(string input, string output, Action<XElement> change, string omit = null, string extra = null)
        {
            using (FileStream source = File.OpenRead(input))
            using (ZipArchive original = new ZipArchive(source, ZipArchiveMode.Read))
            using (FileStream destination = File.Create(output))
            using (ZipArchive rewritten = new ZipArchive(destination, ZipArchiveMode.Create)) {
                foreach (ZipArchiveEntry entry in original.Entries) {
                    if (entry.FullName == omit) continue;
                    using (Stream target = rewritten.CreateEntry(entry.FullName).Open()) {
                        if (entry.FullName == ProfileState.Manifest && change != null) {
                            XElement xml; using (Stream stream = entry.Open()) xml = XElement.Load(stream);
                            change(xml); using (StreamWriter writer = new StreamWriter(target, new UTF8Encoding(false))) writer.Write(xml.ToString(SaveOptions.DisableFormatting));
                        } else using (Stream stream = entry.Open()) stream.CopyTo(target);
                    }
                }
                if (extra != null) using (StreamWriter writer = new StreamWriter(rewritten.CreateEntry(extra).Open())) writer.Write("fixture extra");
            }
        }
        enum Drift { World, Creature, Selector }
        static void RestoreDriftTest(string root, RestorePlan plan, Drift drift)
        {
            bool duringCreature = drift == Drift.Creature;
            LauncherPaths paths = new LauncherPaths(Path.Combine(root, "g"), Path.Combine(root, "l"), Path.Combine(root, "d"));
            FixtureProfiles profiles = new FixtureProfiles { Current = Wide("Profile", "q", RegistryValueKind.Binary) };
            profiles.Data.Add("_q", FixtureProfile("_q", "C1234.erc"));
            string world = LauncherPaths.Child(paths.Saves, @"Profiles\_q\world.sav");
            Directory.CreateDirectory(Path.GetDirectoryName(world));
            File.WriteAllText(world, "old world");
            string mind = LauncherPaths.Child(paths.Game, @"Scripts\CreatureMind");
            Directory.CreateDirectory(mind);
            foreach (string name in plan.Profiles.CreatureFiles) File.WriteAllText(Path.Combine(mind, name), "old creature");
            string first = plan.Profiles.CreatureFiles.First();
            bool changed = false, refused = false;
            try {
                SaveService.Restore(plan, paths, profiles, () => {
                    // Model a same-length cloud update after publication, or just before the first creature copy.
                    if (!changed && Directory.Exists(paths.Backups) && Directory.GetFiles(paths.Backups, "*.zip").Length == 1 &&
                        (!duringCreature || File.ReadAllText(world) == "fixture world")) {
                        if (duringCreature) File.WriteAllText(Path.Combine(mind, first), "new creature");
                        else if (drift == Drift.Selector) profiles.Current = null;
                        else File.WriteAllText(world, "new world");
                        changed = true;
                    }
                    return false;
                });
            } catch (InvalidDataException) { refused = !duringCreature; }
            catch (IOException error) { refused = !duringCreature || error.Message.Contains(paths.Backups); }
            Check(changed && refused && profiles.Writes == 0 &&
                (profiles.Current == null) == (drift == Drift.Selector) &&
                File.ReadAllText(world) == (duringCreature ? "fixture world" : drift == Drift.World ? "new world" : "old world") &&
                plan.Profiles.CreatureFiles.All(name => File.ReadAllText(Path.Combine(mind, name)) ==
                    (duringCreature && name == first ? "new creature" : "old creature")),
                duringCreature ? "late creature change survives partial restore before metadata writes" :
                    drift == Drift.Selector ? "changed profile selection stops restore before any writes" :
                    "world changed after safety ZIP publication survives without creature or metadata writes");
            string safety = Directory.GetFiles(paths.Backups, "*.zip").Single();
            Check(ReadEntry(safety, "Profiles/_q/world.sav") == "old world" &&
                plan.Profiles.CreatureFiles.All(name => ReadEntry(safety, ProfileState.Creatures + name) == "old creature") &&
                !SaveService.FilesUnder(root).Any(path => path.EndsWith(".restore-tmp") || path.EndsWith(".zip.tmp")),
                "interrupted restore preserves the original world and creature pair in the safety ZIP without temporary files");
        }
        static void ProfileTests(string root)
        {
            string profileStaging = Path.Combine(root, "ps");
            Check(ProfileState.DecodeKey("_q") == "q" && ProfileState.DecodeKey("_A00e9") == "Aé" &&
                ProfileState.DecodeKey("0051") == "Q" && ProfileState.DecodeKey("Zelda") == "Zelda", "native encoded and legacy profile names decode");
            Check(ProfileState.EncodeName("Qé_") == "_Q00e9005f" && ProfileState.SelectedKey(new[] { "_q" }, Wide("Profile", "Q", RegistryValueKind.Binary)) == "_q",
                "native canonical encoder resolves ASCII registry case alias");
            Check(ProfileState.SelectedKey(new[] { "00e9" }, Wide("Profile", "É", RegistryValueKind.Binary)) == null &&
                ProfileState.SelectedKey(new[] { "00e9", "00c9" }, Wide("Profile", "É", RegistryValueKind.Binary)) == "00c9",
                "distinct non-ASCII encoded profile names never alias through display-name case folding");
            Check(ProfileState.SelectedKey(new[] { "Zelda" }, Wide("Profile", "zelda", RegistryValueKind.Binary)) == "Zelda" &&
                ProfileState.SelectedKey(new[] { "Zelda", "_z_e_l_d_a" }, Wide("Profile", "zelda", RegistryValueKind.Binary)) == "_z_e_l_d_a",
                "legacy ASCII fallback resolves separately and canonical registered key takes precedence");
            Check(ProfileState.WideString(Wide("Profile", new string('q', 48), RegistryValueKind.Binary).Bytes, 48).Length == 48,
                "conservative selector UTF16 boundary accepts 48 code units");
            Reject(() => ProfileState.ValidateValue(Wide("Profile", new string('q', 49), RegistryValueKind.Binary), true), "oversized selector rejected at 49 code units");
            foreach (string key in new[] { "_", "0", "000g", "0000", "d800", "../_q", "_q\\other" })
                Reject(() => ProfileState.DecodeKey(key), "malformed native profile key rejected: " + key);
            LauncherPaths sourcePaths = new LauncherPaths(Path.Combine(root, "psrc"), Path.Combine(root, "pl"), Path.Combine(root, "pd"));
            string mindRoot = LauncherPaths.Child(sourcePaths.Game, @"Scripts\CreatureMind"); Directory.CreateDirectory(mindRoot);
            string save = LauncherPaths.Child(sourcePaths.Saves, @"Profiles\_q\world.sav"); Directory.CreateDirectory(Path.GetDirectoryName(save)); File.WriteAllText(save, "fixture world");
            File.WriteAllText(Path.Combine(mindRoot, "C1234.erc"), "fixture creature mind");
            File.WriteAllText(Path.Combine(mindRoot, "PhysiqueC1234.erc"), "fixture physique");
            File.WriteAllText(Path.Combine(mindRoot, "C999.erc"), "unreferenced fixture");
            File.WriteAllText(Path.Combine(mindRoot, "NemesisCreature"), "immutable template fixture");
            FixtureProfiles source = new FixtureProfiles { Current = Wide("Profile", "q", RegistryValueKind.Binary) };
            source.Data.Add("_q", FixtureProfile("_q", "C1234.erc")); source.Data.Add("_z", FixtureProfile("_z", "C999.erc"));
            string backup = SaveService.Backup(sourcePaths, source, () => false, false);
            using (RestorePlan plan = SaveService.Stage(backup, profileStaging, () => false)) {
                Check(plan.Profiles.Profiles.Count == 1 && plan.Profiles.Profiles[0].Key == "_q" && plan.Profiles.Profiles[0].Values.Count == 13,
                    "portable backup captures only represented profile and thirteen offline allowlisted values");
                Check(plan.Profiles.CreatureFiles.Count == 2 && plan.Files.Length == 1 && plan.CoverageNotice.Length == 0,
                    "referenced creature pair is separated from Documents save payload");
                string xml = ReadEntry(backup, ProfileState.Manifest);
                Check(!xml.Contains("login") && !xml.Contains("fixture-secret") && !xml.Contains("C999") && !xml.Contains("Nemesis"),
                    "credentials unreferenced creature state and templates omitted from manifest");
                LauncherPaths fresh = new LauncherPaths(Path.Combine(root, "pt"), Path.Combine(root, "ptl"), Path.Combine(root, "ptd"));
                FixtureProfiles target = new FixtureProfiles { Current = Wide("Profile", "x", RegistryValueKind.Binary) };
                target.Data.Add("_x", FixtureProfile("_x", "C5678.erc"));
                string otherSave = LauncherPaths.Child(fresh.Saves, @"Profiles\_x\world.sav"); Directory.CreateDirectory(Path.GetDirectoryName(otherSave)); File.WriteAllText(otherSave, "other profile fixture");
                string freshMind = LauncherPaths.Child(fresh.Game, @"Scripts\CreatureMind"); Directory.CreateDirectory(freshMind);
                File.WriteAllText(Path.Combine(freshMind, "C5678.erc"), "other creature"); File.WriteAllText(Path.Combine(freshMind, "PhysiqueC5678.erc"), "other physique");
                string keep = Path.Combine(fresh.Saves, "current-only.txt"); File.WriteAllText(keep, "retain");
                string warning = SaveMessages.RestorePrompt(backup, plan, SaveService.Conflicts(plan, fresh.Saves), true);
                Check(SaveMessages.RestoreDefault == System.Windows.Forms.MessageBoxDefaultButton.Button2 &&
                    warning.Contains(Path.GetFileName(backup)) && !warning.Contains(backup) &&
                    warning.Contains("Classic and Enhanced share") && warning.Contains("0 matching save files") &&
                    warning.Contains("Matching profile details and creature files may be overwritten") &&
                    warning.Contains("profile selected in the backup") && !warning.Contains("creature files are missing"),
                    "restore defaults to Cancel and discloses shared profile and creature changes even without save conflicts");
                RestoreResult restored = SaveService.Restore(plan, fresh, target, () => false);
                string success = SaveMessages.Restored(restored);
                Check(success.Contains("1 save file, 1 offline profile and 2 creature files") && success.Contains(restored.CurrentBackup),
                    "restore result separates save, profile and creature counts and identifies the safety archive");
                Check(restored.RestoredFiles == 1 && restored.RestoredProfiles == 1 && restored.RestoredCreatures == 2 &&
                    File.ReadAllText(LauncherPaths.Child(fresh.Saves, @"Profiles\_q\world.sav")) == "fixture world", "fresh target portable files metadata and creature pair restore");
                Check(target.Data["_q"].Values.Count == 13 && target.Data["_q"].Values.All(v => v.Kind == source.Data["_q"].Values.First(s => s.Name == v.Name).Kind &&
                    v.Bytes.SequenceEqual(source.Data["_q"].Values.First(s => s.Name == v.Name).Bytes)) && target.Current.Bytes.SequenceEqual(source.Current.Bytes),
                    "all offline value kinds raw bytes and independent selector round trip exactly");
                Check(File.ReadAllText(keep) == "retain" && File.ReadAllText(otherSave) == "other profile fixture" && target.Data["_x"].Values.Any(v => v.Name == "login password") &&
                    File.ReadAllText(Path.Combine(freshMind, "C5678.erc")) == "other creature", "unrelated profiles credentials creature data and current-only files remain");
                using (RestorePlan previous = SaveService.Stage(restored.CurrentBackup, profileStaging, () => false))
                    Check(previous.Profiles.Profiles.Single().Key == "_x" && ProfileState.WideString(previous.Profiles.Current.Bytes, 48) == "x" &&
                        previous.Profiles.CreatureFiles.Count == 2 && previous.Files.Contains("current-only.txt"), "mandatory safety backup preserves prior selector profile creature pair and files");
                File.WriteAllText(Path.Combine(freshMind, "C1234.erc"), "prior creature");
                target.Data["_q"].Values.First(v => v.Name == "stuff").Bytes = BitConverter.GetBytes(42);
                RestoreResult repeated = SaveService.Restore(plan, fresh, target, () => false);
                using (RestorePlan previous = SaveService.Stage(repeated.CurrentBackup, profileStaging, () => false))
                    Check(BitConverter.ToInt32(previous.Profiles.Profiles.First(p => p.Key == "_q").Values.First(v => v.Name == "stuff").Bytes, 0) == 42 &&
                        ReadEntry(repeated.CurrentBackup, ProfileState.Creatures + "C1234.erc") == "prior creature", "matching-profile overwrite safety backup preserves prior typed values and creature bytes");
                FixtureProfiles unselected = new FixtureProfiles { Current = Wide("Profile", "x", RegistryValueKind.Binary) };
                unselected.Data.Add("_q", FixtureProfile("_q", "C1234.erc")); unselected.Data.Add("_x", FixtureProfile("_x", "C88.erc"));
                LauncherPaths isolated = new LauncherPaths(Path.Combine(root, "ep"), Path.Combine(root, "el"), Path.Combine(root, "ed"));
                Reject(() => SaveService.Restore(plan, isolated, unselected, () => false), "uncovered existing target metadata refuses before safety backup or writes");
                Check(unselected.Writes == 0 && !Directory.Exists(isolated.Backups), "uncovered profile refusal leaves target untouched");
                FixtureProfiles empty = new FixtureProfiles(); string isolatedMind = LauncherPaths.Child(isolated.Game, @"Scripts\CreatureMind"); Directory.CreateDirectory(isolatedMind);
                File.WriteAllText(Path.Combine(isolatedMind, "C1234.erc"), "unbacked collision");
                Reject(() => SaveService.Restore(plan, isolated, empty, () => false), "unbacked creature filename collision refuses before writes");
                Check(empty.Writes == 0 && File.ReadAllText(Path.Combine(isolatedMind, "C1234.erc")) == "unbacked collision", "creature collision preserves existing bytes and registry fixture");
                FixtureProfiles shared = new FixtureProfiles { Current = Wide("Profile", "x", RegistryValueKind.Binary) };
                shared.Data.Add("_x", FixtureProfile("_x", "C1234.erc"));
                Reject(() => SaveService.Restore(plan, isolated, shared, () => false), "creature shared with unrelated profile refuses before writes");
                FixtureProfiles failing = new FixtureProfiles { FailWrites = true };
                LauncherPaths failPaths = new LauncherPaths(Path.Combine(root, "fp"), Path.Combine(root, "fl"), Path.Combine(root, "fd"));
                bool failurePreserved = false;
                try { SaveService.Restore(plan, failPaths, failing, () => false); }
                catch (IOException error) { failurePreserved = error.Message.Contains(failPaths.Backups) && Directory.GetFiles(failPaths.Backups, "*.zip").Length == 1; }
                Check(failurePreserved, "metadata write failure identifies preserved pre-restore safety backup");
                RestoreDriftTest(Path.Combine(root, "dw"), plan, Drift.World);
                RestoreDriftTest(Path.Combine(root, "dc"), plan, Drift.Creature);
                RestoreDriftTest(Path.Combine(root, "ds"), plan, Drift.Selector);
            }
            Action<XElement>[] malformed = {
                x => x.SetAttributeValue("version", "2"),
                x => x.Elements("profile").First().Add(new XElement("value", new XAttribute("name", "login password"), new XAttribute("kind", "Binary"), "AAA=")),
                x => x.Elements("profile").First().Elements("value").First(v => (string)v.Attribute("name") == "file").SetAttributeValue("kind", "Binary"),
                x => x.Elements("profile").First().Elements("value").First(v => (string)v.Attribute("name") == "stuff").Value = "AA==",
                x => x.Add(new XElement(x.Elements("profile").First())),
                x => x.Elements("profile").First().SetAttributeValue("key", "_z"),
                x => x.Elements("profile").First().Elements("value").First(v => (string)v.Attribute("name") == "file").Value = Convert.ToBase64String(Encoding.Unicode.GetBytes("../C1234.erc\0")),
                x => x.Element("selector").Value = Convert.ToBase64String(new byte[] { 0, 216, 0, 0 }),
                x => x.Elements("creature").First().SetAttributeValue("name", "C999.erc"),
                x => x.Add(new XElement("online", new XAttribute("server", "fixture"))),
                x => x.Elements("profile").First().Elements("value").First().Value = "not base64",
                x => x.Element("selector").Remove(),
                x => x.Add(new XElement(x.Element("selector"))),
                x => x.Element("selector").SetAttributeValue("kind", "String"),
                x => x.Element("selector").Value = "cQA=",
                x => x.Elements("profile").First().Add(new XElement(x.Elements("profile").First().Elements("value").First()))
            };
            string[] labels = { "unsupported version", "credential injection", "wrong value kind", "wrong DWORD byte count", "duplicate profile", "unbound profile key",
                "creature basename traversal", "unpaired selector UTF16", "unreferenced creature binding", "online configuration injection", "invalid base64",
                "missing selector state", "duplicate selector", "selector kind mismatch", "unterminated selector", "duplicate value name" };
            for (int i = 0; i < malformed.Length; i++) {
                string bad = Path.Combine(root, "profile-malformed-" + i + ".zip"); RewriteZip(backup, bad, malformed[i]);
                Reject(() => { using (SaveService.Stage(bad, profileStaging, () => false)) { } }, "profile manifest rejects " + labels[i]);
            }
            string missing = Path.Combine(root, "profile-missing-creature.zip"); RewriteZip(backup, missing, null, ProfileState.Creatures + "C1234.erc");
            Reject(() => { using (SaveService.Stage(missing, profileStaging, () => false)) { } }, "missing declared creature payload rejected");
            string extraCreature = Path.Combine(root, "profile-extra-creature.zip"); RewriteZip(backup, extraCreature, null, null, ProfileState.Creatures + "C999.erc");
            Reject(() => { using (SaveService.Stage(extraCreature, profileStaging, () => false)) { } }, "extra undeclared creature payload rejected");
            string metadataCrc = Path.Combine(root, "profile-corrupt-crc.zip"); byte[] zipBytes = File.ReadAllBytes(backup);
            bool crcChanged = false;
            for (int i = 0; i + 46 < zipBytes.Length; i++)
                if (zipBytes[i] == 0x50 && zipBytes[i + 1] == 0x4b && zipBytes[i + 2] == 1 && zipBytes[i + 3] == 2) {
                    int length = BitConverter.ToUInt16(zipBytes, i + 28);
                    if (i + 46 + length <= zipBytes.Length && Encoding.UTF8.GetString(zipBytes, i + 46, length) == ProfileState.Manifest) {
                        zipBytes[i + 16] ^= 0xff; crcChanged = true; break;
                    }
                }
            Check(crcChanged, "manifest CRC fixture targets actual metadata entry"); File.WriteAllBytes(metadataCrc, zipBytes);
            Reject(() => { using (SaveService.Stage(metadataCrc, profileStaging, () => false)) { } }, "profile manifest CRC fails before metadata restore");
            foreach (string content in new[] { "<!DOCTYPE ClassicProfileState [<!ENTITY x 'fixture'>]><ClassicProfileState version='1'>&x;</ClassicProfileState>", new string('x', ProfileState.MaximumManifest + 1) }) {
                string invalidXml = Path.Combine(root, "invalid-xml-" + Guid.NewGuid().ToString("N") + ".zip");
                using (FileStream output = File.Create(invalidXml))
                using (ZipArchive zip = new ZipArchive(output, ZipArchiveMode.Create))
                using (StreamWriter writer = new StreamWriter(zip.CreateEntry(ProfileState.Manifest).Open())) writer.Write(content);
                Reject(() => { using (SaveService.Stage(invalidXml, profileStaging, () => false)) { } }, content[0] == '<' ? "XML DTD and entity expansion rejected" : "oversized profile manifest rejected before extraction");
            }
            string unknownNamespace = Path.Combine(root, "future-metadata.zip"); CreateZip(unknownNamespace, "__ReturnToEden/v2/profile-state.xml");
            Reject(() => { using (SaveService.Stage(unknownNamespace, profileStaging, () => false)) { } }, "unsupported reserved metadata namespace rejected");
            string unresolved = Path.Combine(root, "profile-unresolved-selector.zip"); RewriteZip(backup, unresolved, x => x.Element("selector").Value = Convert.ToBase64String(Encoding.Unicode.GetBytes("z\0")));
            using (RestorePlan plan = SaveService.Stage(unresolved, profileStaging, () => false)) {
                FixtureProfiles empty = new FixtureProfiles();
                LauncherPaths target = new LauncherPaths(Path.Combine(root, "up"), Path.Combine(root, "ul"), Path.Combine(root, "ud"));
                Reject(() => SaveService.Restore(plan, target, empty, () => false), "unresolved selector rejected before current-state changes");
                Check(empty.Writes == 0 && !Directory.Exists(target.Backups), "unresolved selector refusal makes no target backup or mutations");
                empty.Data.Add("_z", FixtureProfile("_z", "C999.erc"));
                Reject(() => SaveService.Preflight(plan, target, empty), "selector cannot borrow a profile from the target account");
            }
            using (RestorePlan plan = SaveService.Stage(backup, profileStaging, () => false)) {
                File.WriteAllText(LauncherPaths.Child(plan.Folder, plan.Files[0].Replace('/', '\\')), "tampered fixture");
                Reject(() => SaveService.Restore(plan, sourcePaths, source, () => false), "changed staging bytes rejected before pre-restore backup");
            }
            FixtureProfiles selectedOnly = new FixtureProfiles { Current = Wide("Profile", "t", RegistryValueKind.Binary) };
            selectedOnly.Data.Add("_t", FixtureProfile("_t", "C77.erc"));
            LauncherPaths noSaves = new LauncherPaths(Path.Combine(root, "sp"), Path.Combine(root, "sl"), Path.Combine(root, "sd"));
            string selectedBackup = SaveService.Backup(noSaves, selectedOnly, () => false, false);
            using (RestorePlan plan = SaveService.Stage(selectedBackup, profileStaging, () => false))
                Check(plan.Files.Length == 0 && plan.Profiles.Profiles.Single().Key == "_t" && plan.Profiles.Current.Bytes.SequenceEqual(selectedOnly.Current.Bytes),
                    "selected registered profile without saved files is captured with exact selector");
            string cancelledFolder;
            int priorBackups = Directory.GetFiles(noSaves.Backups).Length;
            using (RestorePlan plan = SaveService.Stage(selectedBackup, profileStaging, () => false)) {
                cancelledFolder = plan.Folder;
                Reject(() => SaveService.Preflight(plan, noSaves, selectedOnly), "both referenced creature files absent blocks profile restore");
                string warning = SaveMessages.RestorePrompt(selectedBackup, plan, 0, true);
                Check(warning.Contains("0 save files") && warning.Contains("1 offline profile and 0 creature files") &&
                    warning.Contains("Matching profile details may be overwritten") && warning.Contains("creature files are missing"),
                    "profile-only restore warns of metadata changes and absent creature files");
                Check(SaveMessages.BackupCreated(selectedBackup, true).Contains("Only available creature files") &&
                    !SaveMessages.BackupCreated(selectedBackup, false).Contains("Classic"),
                    "Enhanced backup explains installation-specific coverage without changing the trial message");
                // Cancel exits the staged plan without calling Restore.
            }
            Check(!Directory.Exists(cancelledFolder) && selectedOnly.Writes == 0 && !Directory.Exists(noSaves.Saves) &&
                Directory.GetFiles(noSaves.Backups).Length == priorBackups,
                "cancel after profile-only preview disposes staging without writes to saves, profiles or backup history");
            string localMind = LauncherPaths.Child(noSaves.Game, @"Scripts\CreatureMind");
            Directory.CreateDirectory(localMind);
            string localBrain = Path.Combine(localMind, "C77.erc");
            string localBody = Path.Combine(localMind, "PhysiqueC77.erc");
            foreach (string lone in new[] { localBrain, localBody }) {
                File.WriteAllText(lone, "single");
                string partialZip = SaveService.Backup(noSaves, selectedOnly, () => false, false);
                using (RestorePlan partialPlan = SaveService.Stage(partialZip, profileStaging, () => false)) {
                    string problem = SaveService.CoverageProblem(partialPlan);
                    Check(partialPlan.Profiles.CreatureFiles.Count == 1 && problem.Contains("missing") &&
                        SaveMessages.BackupCreated(partialZip, true, problem).Contains("cannot restore"),
                        "preserve and flag a single creature file " + Path.GetFileName(lone));
                    int countBefore = Directory.GetFiles(sourcePaths.Backups).Length;
                    int writesBefore = source.Writes;
                    Reject(() => SaveService.Restore(partialPlan, sourcePaths, source, () => false), "partial pair refused before restore");
                    Check(Directory.GetFiles(sourcePaths.Backups).Length == countBefore && source.Writes == writesBefore &&
                        !File.Exists(Path.Combine(mindRoot, Path.GetFileName(lone))) && File.ReadAllText(save) == "fixture world",
                        "no files, profile writes or safety ZIP for incomplete input");
                }
                File.Delete(lone);
            }
            File.WriteAllText(localBrain, "current mind");
            File.WriteAllText(localBody, "");
            string emptyPart = SaveService.Backup(noSaves, selectedOnly, () => false, false);
            using (RestorePlan damaged = SaveService.Stage(emptyPart, profileStaging, () => false)) {
                Check(SaveService.CoverageProblem(damaged).Contains("empty"), "empty creature file reported");
                Reject(() => SaveService.Preflight(damaged, noSaves, selectedOnly), "empty creature file blocks restore");
            }
            using (RestorePlan valid = SaveService.Stage(backup, profileStaging, () => false)) {
                int countBefore = Directory.GetFiles(noSaves.Backups).Length;
                Reject(() => SaveService.Restore(valid, noSaves, selectedOnly, () => false), "incomplete safety copy stops restore");
                Check(Directory.GetFiles(noSaves.Backups).Length == countBefore + 1 && selectedOnly.Writes == 0 &&
                    !Directory.Exists(noSaves.Saves) && !File.Exists(Path.Combine(localMind, "C1234.erc")) &&
                    File.ReadAllText(localBrain) == "current mind" && new FileInfo(localBody).Length == 0,
                    "safety archive retained without overwriting world or creature");
            }
            string legacyConflict = Path.Combine(root, "legacy-conflict.zip");
            CreateZip(legacyConflict, "other.sav");
            Directory.CreateDirectory(noSaves.Saves);
            string localSave = Path.Combine(noSaves.Saves, "other.sav");
            File.WriteAllText(localSave, "original");
            using (RestorePlan filesOnly = SaveService.Stage(legacyConflict, profileStaging, () => false)) {
                Reject(() => SaveService.Restore(filesOnly, noSaves, selectedOnly, () => false),
                    "legacy overwrite requires a usable safety archive");
                Check(File.ReadAllText(localSave) == "original", "legacy overwrite refusal preserves existing save");
            }
            File.WriteAllText(localBody, "current physique");
            string second = LauncherPaths.Child(noSaves.Saves, @"Profiles\_k\second.sav");
            Directory.CreateDirectory(Path.GetDirectoryName(second));
            File.WriteAllText(second, "second world");
            FixtureProfiles mixed = new FixtureProfiles { Current = selectedOnly.Current };
            mixed.Data.Add("_t", FixtureProfile("_t", "C77.erc"));
            mixed.Data.Add("_k", FixtureProfile("_k", "C88.erc"));
            string bothWorlds = SaveService.Backup(noSaves, mixed, () => false, false);
            using (RestorePlan worlds = SaveService.Stage(bothWorlds, profileStaging, () => false)) {
                Check(worlds.Profiles.CreatureFiles.Count == 2 && worlds.Profiles.Profiles.Count == 2,
                    "one complete pair in a two-profile archive");
                Reject(() => SaveService.Preflight(worlds, noSaves, mixed), "one complete pair cannot mask a missing second pair");
            }
            File.Delete(second);
            FixtureProfiles early = new FixtureProfiles { Current = Wide("Profile", "t", RegistryValueKind.Binary) };
            early.Data.Add("_t", FixtureProfile("_t", "C77.erc"));
            early.Data["_t"].Values.RemoveAll(v => v.Name == "file");
            string beforeTraining = SaveService.Backup(noSaves, early, () => false, false);
            using (RestorePlan untrained = SaveService.Stage(beforeTraining, profileStaging, () => false)) {
                SaveService.Preflight(untrained, noSaves, early);
                Check(SaveService.CoverageProblem(untrained) == "", "untrained profile needs no creature pair");
                Reject(() => SaveService.Preflight(untrained, noSaves, selectedOnly), "untrained profile cannot inherit target creature");
            }
            string old = Path.Combine(root, "old-files-only.zip"); CreateZip(old, "Profiles/_q/old.sav");
            using (RestorePlan plan = SaveService.Stage(old, profileStaging, () => false)) {
                Check(plan.Profiles == null && plan.CoverageNotice.Contains("files only") && plan.CoverageNotice.Contains("new user or PC"), "old ZIP support clearly discloses profile and creature portability limitation");
                string warning = SaveMessages.RestorePrompt(old, plan, 0, true);
                Check(warning.Contains(plan.CoverageNotice) && !warning.Contains("will become active") &&
                    !warning.Contains("clears the selected profile") && !SaveMessages.RestorePrompt(old, plan, 0, false).Contains("Classic"),
                    "legacy file-only preview preserves coverage warning without promising profile changes or exposing trial saves");
                RestoreResult restored = SaveService.Restore(plan, noSaves, selectedOnly, () => false);
                using (RestorePlan safety = SaveService.Stage(restored.CurrentBackup, profileStaging, () => false))
                    Check(safety.Profiles.Profiles.Single().Key == "_t" && selectedOnly.Writes == 0 && ProfileState.WideString(selectedOnly.Current.Bytes, 48) == "t",
                        "old ZIP restore preserves target registry state and still makes a metadata-aware safety backup");
            }
            string incomplete = SaveService.Backup(sourcePaths, new FixtureProfiles(), () => false, false);
            using (RestorePlan plan = SaveService.Stage(incomplete, profileStaging, () => false))
                Check(plan.CoverageNotice.Contains("no registered metadata"), "missing source profile metadata is disclosed");
            using (RestorePlan plan = SaveService.Stage(incomplete, profileStaging, () => false)) {
                Reject(() => SaveService.Preflight(plan, sourcePaths, source), "missing registered world metadata blocks profile restore");
                string warning = SaveMessages.RestorePrompt(incomplete, plan, 1, true);
                Check(warning.Contains("1 matching save file will be replaced") && warning.Contains(plan.CoverageNotice) &&
                    warning.Contains("clears the selected profile. No profile is deleted."),
                    "explicit selector absence and incomplete metadata are disclosed before overwriting a save");
                Check(plan.Profiles.Current == null && ReadEntry(incomplete, ProfileState.Manifest).Contains("absent=\"true\""), "selector absence is explicitly recorded in a versioned backup");
                FixtureProfiles target = new FixtureProfiles { Current = Wide("Profile", "q", RegistryValueKind.Binary) };
                target.Merge(plan.Profiles, () => { }, null); Check(target.Current == null, "restoring explicit selector absence clears only the selector state");
            }
            ProfileValue flexibleBinary = new ProfileValue { Name = "LoveBuckets", Kind = RegistryValueKind.Binary, Bytes = new byte[12] };
            ProfileState.ValidateValue(flexibleBinary, false);
            Check(true, "offline Binary values are bounded without inferring an unproved fixed native size");
            Check(Directory.GetDirectories(profileStaging).Length == 0, "profile metadata fixtures leave no abandoned staging folders");
        }
        // One Windows account with two installations: worlds, profiles and the backup folder are shared, creature files are not.
        sealed class TwoInstalls
        {
            internal readonly LauncherPaths Old, New;
            readonly string staging; // Short, because test roots can already be long.
            internal readonly FixtureProfiles Store = new FixtureProfiles { Current = Wide("Profile", "q", RegistryValueKind.Binary) };
            internal TwoInstalls(string root)
            {
                staging = Path.Combine(root, "s");
                Old = new LauncherPaths(Path.Combine(root, "o"), Path.Combine(root, "l"), Path.Combine(root, "d"));
                New = new LauncherPaths(Path.Combine(root, "n"), Path.Combine(root, "l"), Path.Combine(root, "d"));
                Train("_q", "C1234.erc"); Creature(New, "NemesisCreature", "template");
            }
            internal void Train(string key, string creature)
            {
                Store.Data[key] = FixtureProfile(key, creature); World(key, "world " + key);
                Creature(Old, creature, "mind " + creature); Creature(Old, "Physique" + creature, "body " + creature);
            }
            internal static string Mind(LauncherPaths paths, string name) { return LauncherPaths.Child(paths.Game, @"Scripts\CreatureMind\" + name); }
            internal static void Creature(LauncherPaths paths, string name, string text)
            { Directory.CreateDirectory(Path.GetDirectoryName(Mind(paths, name))); File.WriteAllText(Mind(paths, name), text); }
            internal string WorldFile(string key) { return LauncherPaths.Child(Old.Saves, @"Profiles\" + key + @"\world.sav"); }
            internal void World(string key, string text) { Directory.CreateDirectory(Path.GetDirectoryName(WorldFile(key))); File.WriteAllText(WorldFile(key), text); }
            internal string Backup() { return SaveService.Backup(Old, Store, () => false, false); }
            internal RestorePlan Stage(string zip) { return SaveService.Stage(zip, staging, () => false); }
            internal bool Arrived(string creature)
            { return File.ReadAllText(Mind(New, creature)) == "mind " + creature && File.ReadAllText(Mind(New, "Physique" + creature)) == "body " + creature; }
            internal int Copies { get { return Directory.GetFiles(New.Backups, "*.zip").Length; } }
            internal string State()
            {
                return Store.Writes + "|" + String.Join("|", new[] { Old.Saves, Old.Game, New.Game }.SelectMany(SaveService.FilesUnder)
                    .OrderBy(path => path, StringComparer.Ordinal).Select(path => path + "=" + File.ReadAllText(path)));
            }
            // The refusal must name its reason, leave every file and profile alone, and clear its staging folder.
            internal void Refuses(string zip, string reason, int copies, string name, Func<bool> running = null, bool support = true)
            {
                string before = State(), message = ""; int had = Copies;
                using (RestorePlan plan = Stage(zip)) {
                    try { SaveService.Restore(plan, New.Saves, New.Backups, support ? New.Game : null, support ? Store : null, running ?? (() => false)); }
                    catch (IOException error) { message = error.Message; }
                    catch (InvalidDataException error) { message = error.Message; }
                }
                Check(message.Contains(reason) && (running != null || State() == before) && Copies == had + copies &&
                    Directory.GetDirectories(staging).Length == 0, "carry-over still refuses " + name);
            }
        }
        static void CarryOverTests(string root)
        {
            root = Path.Combine(root, "co");
            TwoInstalls two = new TwoInstalls(Path.Combine(root, "a"));
            string backup = two.Backup(); two.World("_q", "later world");
            string safetyZip;
            using (RestorePlan plan = two.Stage(backup)) {
                Check(plan.AbsentNotice.Length == 0, "no carry-over notice before the installation has been checked");
                SaveService.Preflight(plan, two.New, two.Store);
                string prompt = SaveMessages.RestorePrompt(backup, plan, 1, true);
                Check(plan.AbsentHere.SequenceEqual(new[] { "C1234.erc", "PhysiqueC1234.erc" }) && prompt.Contains("not in this copy of the game yet") &&
                    prompt.Contains("make a new one where you last played"), "prompt says the creature is absent here and the safety copy will lack it");
                RestoreResult result = SaveService.Restore(plan, two.New, two.Store, () => false);
                safetyZip = result.CurrentBackup;
                Check(two.Arrived("C1234.erc") && File.ReadAllText(two.WorldFile("_q")) == "world _q" && result.RestoredCreatures == 2 &&
                    ProfileState.CreatureOf(two.Store.Data["_q"]) == "C1234.erc" && ProfileState.WideString(two.Store.Current.Bytes, 48) == "q",
                    "backup from the older installation brings world, profile and creature into a new installation");
                Check(File.ReadAllText(TwoInstalls.Mind(two.Old, "C1234.erc")) == "mind C1234.erc" &&
                    File.ReadAllText(TwoInstalls.Mind(two.New, "NemesisCreature")) == "template", "older installation and shipped creature files are untouched");
                Check(SaveMessages.Restored(result).Contains("but not the creature") && SaveMessages.Restored(result).Contains(safetyZip),
                    "finish message says what the safety copy does not hold");
            }
            using (RestorePlan safety = two.Stage(safetyZip))
                Check(safety.Profiles.CreatureFiles.Count == 0 && ProfileState.CreatureOf(safety.Profiles.Profiles.Single()) == "C1234.erc" &&
                    SaveService.CoverageProblem(safety).Contains("missing") && ReadEntry(safetyZip, "Profiles/_q/world.sav") == "later world",
                    "safety copy keeps the earlier world and records the creature as absent");
            two.Refuses(safetyZip, "Missing: C1234.erc, PhysiqueC1234.erc", 0, "the safety copy as a backup once the creature is here");
            File.Delete(TwoInstalls.Mind(two.New, "C1234.erc")); File.Delete(TwoInstalls.Mind(two.New, "PhysiqueC1234.erc"));
            two.Refuses(safetyZip, "This backup is incomplete", 0, "the safety copy as a backup while the creature is absent");
            foreach (string half in new[] { "C1234.erc", "PhysiqueC1234.erc" }) {
                TwoInstalls.Creature(two.New, half, "partly copied");
                using (RestorePlan plan = two.Stage(backup)) {
                    RestoreResult result = SaveService.Restore(plan, two.New, two.Store, () => false);
                    Check(two.Arrived("C1234.erc") && result.AbsentHere.Length == 1 && ReadEntry(result.CurrentBackup, ProfileState.Creatures + half) == "partly copied",
                        "restore completes a half-copied pair and first saves " + half);
                }
                File.Delete(TwoInstalls.Mind(two.New, half == "C1234.erc" ? "PhysiqueC1234.erc" : "C1234.erc"));
                File.Delete(TwoInstalls.Mind(two.New, half));
            }
            using (RestorePlan plan = two.Stage(backup)) {
                SaveService.Restore(plan, two.New, two.Store, () => false);
                RestoreResult again = SaveService.Restore(plan, two.New, two.Store, () => false);
                using (RestorePlan safety = two.Stage(again.CurrentBackup))
                    Check(again.AbsentHere.Length == 0 && again.SafetyNotice.Length == 0 && plan.AbsentNotice.Length == 0 && SaveService.CoverageProblem(safety) == "",
                        "once the creature is here the next safety copy is complete and no notice appears");
            }

            // Stop after the world, after the first creature file, and at the profile write. Then run it again.
            for (int stop = 0; stop < 3; stop++) {
                TwoInstalls cut = new TwoInstalls(Path.Combine(root, "i" + stop)); string zip = cut.Backup(); cut.World("_q", "later world");
                string first = null, message = "";
                using (RestorePlan plan = cut.Stage(zip)) {
                    cut.Store.FailWrites = stop == 2;
                    try {
                        SaveService.Restore(plan, cut.New, cut.Store, () => stop == 0 ? File.ReadAllText(cut.WorldFile("_q")) == "world _q" :
                            stop == 1 && plan.Profiles.CreatureFiles.Any(name => File.Exists(TwoInstalls.Mind(cut.New, name))));
                    } catch (IOException error) { message = error.Message; }
                    cut.Store.FailWrites = false;
                    first = Directory.GetFiles(cut.New.Backups, "*.zip").Single(path => path != zip);
                    int arrived = plan.Profiles.CreatureFiles.Count(name => File.Exists(TwoInstalls.Mind(cut.New, name)));
                    Check(arrived == stop && cut.Store.Writes == 0 && message.Contains(first) && message.Contains("run Restore Backup again"),
                        "interruption " + stop + " leaves the profile alone and says to run the restore again");
                    SaveService.Restore(plan, cut.New, cut.Store, () => false);
                }
                Check(cut.Arrived("C1234.erc") && File.ReadAllText(cut.WorldFile("_q")) == "world _q" && ReadEntry(first, "Profiles/_q/world.sav") == "later world",
                    "running the restore again after interruption " + stop + " finishes and keeps the first safety copy");
            }

            TwoInstalls pair = new TwoInstalls(Path.Combine(root, "b")); pair.Train("_k", "C88.erc"); string both = pair.Backup();
            using (RestorePlan plan = pair.Stage(both)) {
                RestoreResult result = SaveService.Restore(plan, pair.New, pair.Store, () => false);
                Check(pair.Arrived("C1234.erc") && pair.Arrived("C88.erc") && result.AbsentHere.Length == 4, "two profiles bring both creature pairs across");
            }
            TwoInstalls later = new TwoInstalls(Path.Combine(root, "c")); string one = later.Backup(); later.Train("_k", "C88.erc");
            using (RestorePlan plan = later.Stage(one)) {
                RestoreResult result = SaveService.Restore(plan, later.New, later.Store, () => false);
                Check(later.Arrived("C1234.erc") && !File.Exists(TwoInstalls.Mind(later.New, "C88.erc")) && result.AbsentHere.Length == 4 &&
                    plan.AbsentNotice.Contains("That profile will stay as it is") && File.ReadAllText(later.WorldFile("_k")) == "world _k" &&
                    ProfileState.CreatureOf(later.Store.Data["_k"]) == "C88.erc", "a profile that is not in the backup keeps its world and creature link");
            }

            // A profile that has moved on to another creature must not lose its only link to it.
            TwoInstalls moved = new TwoInstalls(Path.Combine(root, "e")); string earlier = moved.Backup(); moved.Train("_q", "C9999.erc");
            moved.Refuses(earlier, "C9999.erc", 0, "a backup whose creature differs from an absent current one");
            foreach (string half in new[] { "PhysiqueC9999.erc", "C9999.erc" }) {
                TwoInstalls.Creature(moved.New, half, "one half");
                moved.Refuses(earlier, "C9999.erc", 0, "a backup whose creature differs when only " + half + " is here");
                File.Delete(TwoInstalls.Mind(moved.New, half));
            }
            TwoInstalls.Creature(moved.New, "C9999.erc", "other mind"); TwoInstalls.Creature(moved.New, "PhysiqueC9999.erc", "other body");
            using (RestorePlan plan = moved.Stage(earlier)) {
                RestoreResult result = SaveService.Restore(plan, moved.New, moved.Store, () => false);
                Check(moved.Arrived("C1234.erc") && ReadEntry(result.CurrentBackup, ProfileState.Creatures + "C9999.erc") == "other mind" && result.AbsentHere.Length == 0,
                    "a different creature that is wholly here is saved first and then replaced as before");
            }
            TwoInstalls swapped = new TwoInstalls(Path.Combine(root, "f")); swapped.Train("_k", "C88.erc"); string straight = swapped.Backup();
            swapped.Store.Data["_q"] = FixtureProfile("_q", "C88.erc"); swapped.Store.Data["_k"] = FixtureProfile("_k", "C1234.erc");
            swapped.Refuses(straight, "different creature", 0, "profiles that exchanged creatures");

            TwoInstalls bad = new TwoInstalls(Path.Combine(root, "g")); string good = bad.Backup();
            TwoInstalls.Creature(bad.New, "C1234.erc", "");
            bad.Refuses(good, "empty", 1, "an empty creature file here even when its partner is absent");
            File.Delete(TwoInstalls.Mind(bad.New, "C1234.erc"));
            Directory.CreateDirectory(TwoInstalls.Mind(bad.New, "PhysiqueC1234.erc"));
            bad.Refuses(good, "conflicts", 0, "a folder in place of a creature file");
            Directory.Delete(TwoInstalls.Mind(bad.New, "PhysiqueC1234.erc"));
            bad.Refuses(good, "requires offline profile", 0, "a restore without profile support", null, false);
            foreach (string name in new[] { "C1234.erc", "PhysiqueC1234.erc" }) {
                string text = File.ReadAllText(TwoInstalls.Mind(bad.Old, name));
                File.WriteAllText(TwoInstalls.Mind(bad.Old, name), ""); string empty = bad.Backup();
                bad.Refuses(empty, "empty", 0, "an incoming backup with an empty " + name);
                File.Delete(TwoInstalls.Mind(bad.Old, name)); string half = bad.Backup();
                bad.Refuses(half, "Missing: " + name, 0, "an incoming backup without " + name);
                TwoInstalls.Creature(bad.Old, name, text);
            }
            bad.Store.Data.Add("_z", FixtureProfile("_z", "C1234.erc"));
            bad.Refuses(good, "Another profile", 0, "a creature file that an unrelated profile also uses");
            bad.Store.Data.Remove("_z");
            bad.World("_m", "unregistered world");
            bad.Refuses(good, "no matching offline profile", 1, "a current world with no registered profile");
            Directory.Delete(Path.GetDirectoryName(bad.WorldFile("_m")), true);
            bad.Store.Current = Wide("Profile", "gone", RegistryValueKind.Binary);
            bad.Refuses(good, "selected profile is missing", 1, "a current selection with no registered profile");
            bad.Store.Current = Wide("Profile", "q", RegistryValueKind.Binary);
            string filesOnly = Path.Combine(root, "files-only.zip"); CreateZip(filesOnly, "Profiles/_q/world.sav");
            bad.Refuses(filesOnly, "incomplete", 1, "a files-only backup that would replace a world here");
            using (RestorePlan plan = bad.Stage(good)) {
                string before = bad.State();
                File.WriteAllText(LauncherPaths.Child(plan.Folder, (ProfileState.Creatures + "C1234.erc").Replace('/', '\\')), "tampered");
                Reject(() => SaveService.Restore(plan, bad.New, bad.Store, () => false), "carry-over still refuses a creature file damaged after staging");
                Check(bad.State() == before, "damaged staging changes nothing in the new installation");
            }
            bad.World("_q", "current world");
            foreach (bool late in new[] { false, true }) {
                // Arrive just after the safety copy is written, or between the world and the creature.
                int start = bad.Copies; string arriving = TwoInstalls.Mind(bad.New, "C1234.erc");
                bad.Refuses(good, late ? "changed while the launcher was restoring" : "that copy is incomplete", 1,
                    "a creature file that appears " + (late ? "between the world and the creature" : "after the safety copy"), () => {
                    if (!File.Exists(arriving) && (late ? File.ReadAllText(bad.WorldFile("_q")) == "world _q" : bad.Copies > start))
                        TwoInstalls.Creature(bad.New, "C1234.erc", "just arrived");
                    return false;
                });
                Check(File.ReadAllText(arriving) == "just arrived" && !File.Exists(TwoInstalls.Mind(bad.New, "PhysiqueC1234.erc")) &&
                    File.ReadAllText(bad.WorldFile("_q")) == (late ? "world _q" : "current world") && bad.Store.Writes == 0,
                    "the file that appeared is kept and the profile is not written");
                if (!late) File.Delete(arriving);
            }
            TwoInstalls.Creature(bad.New, "PhysiqueC1234.erc", "body here"); int calls = 0;
            bad.Refuses(good, "incomplete", 1, "a creature file that disappears during the restore", () => {
                if (++calls == 2) File.Delete(TwoInstalls.Mind(bad.New, "PhysiqueC1234.erc"));
                return false;
            });
            Check(File.ReadAllText(TwoInstalls.Mind(bad.New, "C1234.erc")) == "just arrived" && bad.Store.Writes == 0, "a disappearing file stops the restore before any write");
        }
        internal static int Run(string directory)
        {
            string root = Path.GetFullPath(directory);
            if (Directory.Exists(root) || File.Exists(root)) return 65;
            Directory.CreateDirectory(root);
            string report = Path.Combine(root, "launcher-self-test.txt");
            try {
                LauncherPaths paths = new LauncherPaths(Path.Combine(root, "package"), Path.Combine(root, "local"), Path.Combine(root, "documents"));
                Directory.CreateDirectory(paths.Game);
                File.WriteAllText(paths.Exe, "Fixture only. Never execute this file.");
                File.WriteAllText(paths.Wrapper, "[Compatibility]\r\nDd7to9 = 1\r\n[d3d9]\r\nShowFPSCounter = 1\r\nCustomSetting = keep\r\n[Next]\r\nValue = retain\r\n");
                paths.ValidatePackage();
                Check(paths.Exe == Path.GetFullPath(Path.Combine(root, "package/game/runblack.exe")), "fixed package executable path");
                string download = Path.Combine(root, "download"), files = Path.Combine(download, "Files");
                Directory.CreateDirectory(Path.Combine(files, "game"));
                Check(LauncherPaths.NotInstalled(files) == null, "a folder without a game is not taken for the download");
                File.WriteAllText(Path.Combine(download, "payload.manifest"), "BWGIFT2");
                Check(LauncherPaths.NotInstalled(files + "\\").Contains("start \"Setup"), "started from the download: points to Setup");
                File.WriteAllText(Path.Combine(files, "game", "runblack.exe"), "fixture");
                Check(LauncherPaths.NotInstalled(files) == null && LauncherPaths.NotInstalled(paths.Package) == null, "an installed game starts normally");
                Reject(() => LauncherPaths.Child(paths.Game, "../outside"), "package traversal rejected");
                Reject(() => LauncherPaths.Child(paths.Game, "C:\\outside"), "absolute child path rejected");
                uint[] cloudTags = Enumerable.Range(0, 16).Select(i => 0x9000001au | ((uint)i << 12)).ToArray();
                Check(cloudTags.All(ReparsePath.IsExactCloudTag), "all sixteen exact Microsoft cloud tags accepted");
                uint[] blockedTags = { 0, 0xa0000003u, 0xa000000cu, 0x80000021u, 0x80000015u,
                    0x9000001cu, 0xb000001au, 0x9001001au, 0x9000001bu, 0x9000ffffu };
                Check(blockedTags.All(t => !ReparsePath.IsExactCloudTag(t)), "junction symlink legacy unknown and mask-boundary tags rejected");
                bool metadataRead = false;
                ReparsePath.RejectLink(paths.Game, p => FileAttributes.Directory, p => {
                    metadataRead = true; throw new IOException("Fixture metadata must not be read.");
                });
                Check(!metadataRead, "ordinary paths skip reparse metadata lookup");
                foreach (uint tag in cloudTags)
                    ReparsePath.RejectLink(paths.Game, p => FileAttributes.Directory | FileAttributes.ReparsePoint,
                        p => new ReparseMetadata(FileAttributes.Directory | FileAttributes.ReparsePoint, tag));
                Check(true, "cloud directories pass the production metadata guard");
                ReparsePath.RejectLink(paths.Exe, p => FileAttributes.ReparsePoint,
                    p => new ReparseMetadata(FileAttributes.ReparsePoint, 0x9000f01au));
                Check(true, "cloud files pass the production metadata guard");
                foreach (uint tag in blockedTags)
                    Reject(() => ReparsePath.RejectLink(paths.Game, p => FileAttributes.ReparsePoint,
                        p => new ReparseMetadata(FileAttributes.ReparsePoint, tag)), "unsafe reparse tag denied: " + tag.ToString("X8"));
                Reject(() => ReparsePath.RejectLink(paths.Game, p => FileAttributes.ReparsePoint,
                    p => { throw new System.ComponentModel.Win32Exception(5); }), "native tag lookup failure is denied");
                Reject(() => ReparsePath.RejectLink(paths.Game, p => FileAttributes.ReparsePoint,
                    p => { throw new IOException("Fixture only."); }), "metadata IO failure is denied");
                Reject(() => ReparsePath.RejectLink(paths.Game, p => FileAttributes.ReparsePoint,
                    p => new ReparseMetadata(FileAttributes.Directory, 0x9000001au)), "reparse attribute race is denied");
                Reject(() => ReparsePath.RejectLink(paths.Game, p => { throw new UnauthorizedAccessException(); },
                    p => new ReparseMetadata(FileAttributes.ReparsePoint, 0x9000001au)), "unreadable path attributes are denied");
                ReparsePath.RejectLink(paths.Exe, p => { throw new FileNotFoundException(); },
                    p => { throw new IOException("Fixture metadata must not be read."); });
                ReparsePath.RejectLink(paths.Exe, p => { throw new DirectoryNotFoundException(); },
                    p => { throw new IOException("Fixture metadata must not be read."); });
                Check(true, "new restore targets and missing parent paths remain allowed");
                Check(!File.Exists(Path.Combine(root, "outside")), "metadata fixtures create no paths outside package boundaries");
                Check(paths.Saves.EndsWith(@"documents\My Games\Black & White"), "Documents save path");
                Check(paths.Settings.StartsWith(Path.Combine(root, "local"), StringComparison.OrdinalIgnoreCase), "preferences remain in user-scoped folder");

                UserSettings settings = new UserSettings { PresetId = "4k", Display = @"\\.\DISPLAY1" };
                Check(!settings.FullscreenScale && settings.LockCursor && settings.Alignment == 0, "fullscreen scaling defaults to off, cursor lock defaults to on and alignment defaults to neutral");
                settings.Save(paths.Settings);
                UserSettings loaded = UserSettings.Load(paths.Settings, GraphicsPreset.All[3], "fallback");
                Check(loaded.PresetId == "4k" && loaded.Display == settings.Display && !loaded.FullscreenScale && loaded.LockCursor && loaded.Alignment == 0, "preferences round trip");
                settings.PresetId = "1440p"; settings.FullscreenScale = true; settings.LockCursor = false; settings.Alignment = -85;
                settings.Save(paths.Settings);
                loaded = UserSettings.Load(paths.Settings, GraphicsPreset.All[3], "fallback");
                Check(loaded.PresetId == "1440p" && loaded.FullscreenScale && !loaded.LockCursor && loaded.Alignment == -85, "fullscreen scaling enabled, cursor lock disabled and evil alignment round trip");
                settings.Alignment = 100; settings.Save(paths.Settings);
                loaded = UserSettings.Load(paths.Settings, GraphicsPreset.All[3], "fallback");
                Check(loaded.Alignment == 100, "good alignment round trip");
                File.WriteAllText(paths.Settings, "Preset=../../outside\nScreenW=-1\nDisplay=fixture\nFullscreenScale=invalid\nLockCursor=invalid\nAlignment=999\n");
                loaded = UserSettings.Load(paths.Settings, GraphicsPreset.All[2], "fallback");
                Check(loaded.PresetId == "1080p" && !loaded.FullscreenScale && loaded.LockCursor && loaded.Alignment == 0, "invalid preset, fullscreen scale, cursor lock and alignment safely fall back");
                File.WriteAllText(paths.Settings, "Preset=1440p\nDisplay=fixture\n");
                loaded = UserSettings.Load(paths.Settings, GraphicsPreset.All[2], "fallback");
                Check(loaded.PresetId == "1440p" && !loaded.FullscreenScale && loaded.LockCursor && loaded.Alignment == 0, "missing fullscreen scale, cursor lock and alignment use safe defaults");
                bool themeContrastOk = true;
                for (int a = -100; a <= 100; ++a) {
                    Theme.SetAlignment(a);
                    if (Theme.ContrastRatio(Theme.Ink, Theme.Cream) < 4.5 ||
                        Theme.ContrastRatio(Theme.Surface, Theme.Cream) < 4.5 ||
                        Theme.ContrastRatio(Theme.Accent, Theme.AccentFg) < 4.5 ||
                        Theme.ContrastRatio(Theme.SecondaryBg, Theme.SecondaryFg) < 4.5) {
                        themeContrastOk = false;
                        break;
                    }
                }
                Theme.SetAlignment(0);
                Check(themeContrastOk && Theme.Alignment == 0, "all 201 alignment theme stops maintain >= 4.5:1 WCAG contrast");
                // Offline unit tests for RealWeatherService (zero network I/O)
                Check(!settings.MatchLocalWeather && settings.WeatherLocation == "", "local real-world weather defaults to off and location defaults to auto");
                settings.MatchLocalWeather = true; settings.WeatherLocation = "Edinburgh"; settings.Save(paths.Settings);
                loaded = UserSettings.Load(paths.Settings, GraphicsPreset.All[3], "fallback");
                Check(loaded.MatchLocalWeather && loaded.WeatherLocation == "Edinburgh", "local real-world weather and location override round trip");
                Reject(() => new UserSettings { PresetId = "4k", Display = "fixture", WeatherLocation = "London\nPreset=bad" }.Save(paths.Settings), "weather location newline injection rejected");
                double gLat, gLon; string gPlace;
                Check(RealWeatherService.TryParseCoordinates("51.5074, -0.1278", out gLat, out gLon) && Math.Abs(gLat - 51.5074) < 0.001 && Math.Abs(gLon + 0.1278) < 0.001, "parse lat/lon coordinate override");
                Check(!RealWeatherService.TryParseCoordinates("Edinburgh", out gLat, out gLon) && !RealWeatherService.TryParseCoordinates("95.0, 0.0", out gLat, out gLon), "reject non-coordinate and out-of-range coordinates");
                Check(RealWeatherService.ServiceCoordinate(51.50742) == "51.51" && RealWeatherService.ServiceCoordinate(-0.12781) == "-0.13" &&
                    RealWeatherService.ServiceCoordinate(-0.004) == "0.00" && RealWeatherService.ServiceCoordinate(55.955) == "55.96" &&
                    RealWeatherService.ServiceCoordinate(-180.0) == "-180.00" && RealWeatherService.ServiceCoordinate(89.999) == "90.00", "positions sent to the weather service are rounded to two decimal places");
                Check(RealWeatherService.TryParseOpenMeteoGeo("{\"results\":[{\"name\":\"Edinburgh\",\"latitude\":55.95206,\"longitude\":-3.19648,\"country\":\"United Kingdom\"}]}", out gLat, out gLon, out gPlace) &&
                    Math.Abs(gLat - 55.95206) < 0.001 && Math.Abs(gLon + 3.19648) < 0.001 && gPlace == "Edinburgh, United Kingdom", "parse Open-Meteo geocoding JSON");
                Check(!RealWeatherService.TryParseOpenMeteoGeo("{\"generationtime_ms\":0.2}", out gLat, out gLon, out gPlace), "reject empty geocoding result");
                Check(RealWeatherService.TryParseGeo("{\"success\":true,\"latitude\":51.5074,\"longitude\":-0.1278,\"city\":\"London\",\"country\":\"United Kingdom\"}", out gLat, out gLon, out gPlace) &&
                    Math.Abs(gLat - 51.5074) < 0.001 && Math.Abs(gLon + 0.1278) < 0.001 && gPlace == "London, United Kingdom", "parse ipwho.is numeric geo JSON");
                Check(RealWeatherService.TryParseGeo("{\"latitude\":\"40.7128\",\"longitude\":\"-74.0060\",\"city\":\"New York\",\"country\":\"US\"}", out gLat, out gLon, out gPlace) &&
                    Math.Abs(gLat - 40.7128) < 0.001 && Math.Abs(gLon + 74.0060) < 0.001, "parse geojs.io quoted geo JSON");
                Check(!RealWeatherService.TryParseGeo("{\"success\":false,\"latitude\":51.5,\"longitude\":-0.1}", out gLat, out gLon, out gPlace), "reject failed geo response");
                double oTemp, oWind, oDir, oCloud; int oWmo;
                Check(RealWeatherService.TryParseOpenMeteo("{\"current_units\":{\"weather_code\":\"wmo code\"},\"current\":{\"temperature_2m\":9.4,\"weather_code\":61,\"wind_speed_10m\":5.5,\"wind_direction_10m\":210,\"cloud_cover\":85}}",
                    out oTemp, out oWmo, out oWind, out oDir, out oCloud) && oWmo == 61 && Math.Abs(oTemp - 9.4) < 0.01 && Math.Abs(oCloud - 85) < 0.01, "parse Open-Meteo current JSON");
                string rainIni = RealWeatherService.BuildWeatherIni(51.5, -0.1, 9.4, 61, 5.5, 210, 85, new DateTimeOffset(2026, 12, 17, 17, 0, 0, TimeSpan.Zero));
                string stormIni = RealWeatherService.BuildWeatherIni(51.5, -0.1, 14.0, 95, 12.0, 90, 100, new DateTimeOffset(2026, 12, 17, 17, 0, 0, TimeSpan.Zero));
                string snowIni = RealWeatherService.BuildWeatherIni(51.5, -0.1, -2.5, 73, 4.0, 0, 90, new DateTimeOffset(2026, 12, 17, 17, 0, 0, TimeSpan.Zero));
                Check(rainIni.Contains("preset=2") && rainIni.Contains("rain=45") && stormIni.Contains("preset=5") && stormIni.Contains("strike_lo=8") && snowIni.Contains("preset=11") && snowIni.Contains("snow=90"),
                    "real weather INI presets match Weather.inc schema");
                Reject(() => new UserSettings { PresetId = "4k", Display = "display\nPreset=bad" }.Save(paths.Settings), "preference newline injection rejected");
                Check(GraphicsPreset.ForDisplay(new Rectangle(0, 0, 3840, 2160)).Id == "4k", "4K default display choice");
                DisplayChoice large = new DisplayChoice("left", new Rectangle(-3840,-200,3840,2160),
                    new Rectangle(-3840,-200,3840,2120), false, 0);
                DisplayChoice reduced = new DisplayChoice("left", new Rectangle(0,0,1920,1080),
                    new Rectangle(0,0,1920,1040), false, 0);
                DisplayChoice narrow = new DisplayChoice("right", new Rectangle(0,0,1080,3840),
                    new Rectangle(0,0,1080,3800), true, 1);
                UserSettings displaySettings = new UserSettings { Display = "left", PresetId = "4k" };
                Check(DisplayChoice.Resolve(new[] { large }, displaySettings) == large, "resolve negative-origin 4K output");
                Check(DisplayChoice.Resolve(new[] { reduced }, displaySettings) == null, "same device with smaller bounds is stale");
                Check(DisplayChoice.Resolve(new[] { narrow }, displaySettings) == null, "removed output never aliases primary");
                Check(DisplayChoice.Preferred(new[] { narrow, reduced }, "missing") == reduced, "fallback favours usable landscape");
                Check(DisplayChoice.Preferred(new DisplayChoice[0], "missing") == null, "no monitor during reconnect");
                Check(narrow.Outputs().Length == 0 && reduced.Outputs().Length == 2, "filter by both axes");
                Check(!large.SameAs(reduced) && large.SameAs(large), "detect changed desktop");
                Check(reduced.Presentation(GraphicsPreset.Find("1080p")).Contains("taskbar") &&
                    !reduced.Presentation(GraphicsPreset.Find("windowed")).Contains("taskbar") &&
                    large.Presentation(GraphicsPreset.Find("4k")).Contains("borderless"), "window frame warning and borderless mode");
                Check(large.Presentation(GraphicsPreset.Find("1440p"), false).Contains("window") &&
                    large.Presentation(GraphicsPreset.Find("1440p"), true).Contains("scales") &&
                    large.Presentation(GraphicsPreset.Find("1440p"), true).Contains("fullscreen") &&
                    reduced.Presentation(GraphicsPreset.Find("1080p"), true).Contains("borderless fullscreen") &&
                    large.Presentation(GraphicsPreset.Find("4k"), true).Contains("borderless") &&
                    !large.Presentation(GraphicsPreset.Find("4k"), true).Contains("scales"),
                    "presentation text distinguishes scaled fullscreen, native borderless and windowed modes");
                Check(GraphicsPreset.ForDisplay(new Rectangle(0, 0, 2560, 1440)).Id == "1440p", "1440p default display choice");
                Check(GraphicsPreset.Find("4k").Fits(new Rectangle(-3840, -600, 3840, 2160)), "negative desktop origin does not limit 4K");
                Check(!GraphicsPreset.Find("1440p").Fits(new Rectangle(0, 0, 1920, 1080)), "oversized display selection refused");
                Check(!GraphicsPreset.Find("1080p").Fits(new Rectangle(0, 0, 1920, 1000)), "height checked separately from width");
                Check(GraphicsPreset.All.All(p => p.Width * 9 == p.Height * 16), "all presets preserve 16:9 aspect");
                Dictionary<string, int> values = GameSession.GraphicsValues(GraphicsPreset.All[0]);
                Check(values.Count == 6 && values["FullScreen"] == 0 && values["ScreenW"] == 3840 && values["ScreenH"] == 2160 &&
                    values["ScreenD"] == 32 && values["detailidx"] == 4 && values["VSync"] == 1, "exact graphics registry values without registry access");
                string wrapped = WrapperConfiguration.Update(File.ReadAllText(paths.Wrapper), new Point(-2560, 40));
                Check(wrapped.Contains("Dd7to9 = 1") && wrapped.Contains("CustomSetting = keep") && wrapped.Contains("[Next]\r\nValue = retain"), "wrapper compatibility and unknown settings preserved");
                Check(wrapped.Contains("LimitPerFrameFPS           = 60") && wrapped.Contains("ShowFPSCounter             = 0"), "60 fps cap and hidden counter");
                Check(wrapped.Contains("InitialWindowPositionLeft  = -2560"), "negative secondary-monitor coordinates retained");
                Check(WrapperConfiguration.Update(wrapped, new Point(-2560, 40)) == wrapped, "wrapper update is idempotent");

                Check(!wrapped.Contains("DdrawOverride"), "classic wrapper leaves DirectDraw output alone");
                string switched = "[Dd7to9]\r\nDdrawOverrideWidth = 0\r\nDdrawOverrideHeight = 0\r\n" + wrapped;
                foreach (GraphicsPreset output in GraphicsPreset.All.Reverse()) {
                    switched = WrapperConfiguration.Update(switched, Point.Empty, output.Id == "4k", output);
                    Dictionary<string, int> graphics = GameSession.GraphicsValues(output, true);
                    Check(switched.StartsWith("[Dd7to9]\r\n" +
                        "DdrawOverrideWidth".PadRight(26) + " = " + graphics["ScreenW"] + "\r\n" +
                        "DdrawOverrideHeight".PadRight(26) + " = " + graphics["ScreenH"] + "\r\n") &&
                        switched.Split(new[] { "DdrawOverride" }, StringSplitOptions.None).Length == 3 &&
                        switched == WrapperConfiguration.Update(switched, Point.Empty, output.Id == "4k", output),
                        "Enhanced first device matches BWSetup after switching to " + output.Id);
                }
                Check(WrapperConfiguration.Update(wrapped, Point.Empty, false, GraphicsPreset.Find("1440p"))
                    .Contains("[Dd7to9]\r\nDdrawOverrideWidth"), "missing DirectDraw section added for Enhanced");
                Check(wrapped.Contains("WindowModeBorder           = 1") &&
                    wrapped.Contains("FullscreenWindowMode       = 0"),
                    "default smaller resolution keeps windowed border and FullscreenWindowMode disabled");
                string scaled1440 = WrapperConfiguration.Update(wrapped, new Point(-3840, -200), false, GraphicsPreset.Find("1440p"), true);
                Check(scaled1440.Contains("EnableWindowMode           = 1") &&
                    scaled1440.Contains("WindowModeBorder           = 0") &&
                    scaled1440.Contains("FullscreenWindowMode       = 1") &&
                    scaled1440.Contains("SetInitialWindowPosition   = 1") &&
                    scaled1440.Contains("InitialWindowPositionLeft  = -3840") &&
                    scaled1440.Contains("InitialWindowPositionTop   = -200") &&
                    scaled1440.Contains("DdrawOverrideWidth         = 2560") &&
                    scaled1440.Contains("DdrawOverrideHeight        = 1440") &&
                    WrapperConfiguration.Update(scaled1440, new Point(-3840, -200), false, GraphicsPreset.Find("1440p"), true) == scaled1440,
                    "fullscreen scaling on smaller resolution enables borderless FullscreenWindowMode at monitor origin");
                string native4kScaled = WrapperConfiguration.Update(wrapped, Point.Empty, true, GraphicsPreset.Find("4k"), true);
                Check(native4kScaled.Contains("EnableWindowMode           = 1") &&
                    native4kScaled.Contains("WindowModeBorder           = 0") &&
                    native4kScaled.Contains("FullscreenWindowMode       = 0") &&
                    native4kScaled == WrapperConfiguration.Update(wrapped, Point.Empty, true, GraphicsPreset.Find("4k"), false),
                    "native 4K stays borderless with FullscreenWindowMode disabled even when scaling is enabled");

                string profile = LauncherPaths.Child(paths.Saves, @"Profiles\Freya\profile.txt");
                Directory.CreateDirectory(Path.GetDirectoryName(profile)); File.WriteAllText(profile, "original");
                File.WriteAllText(Path.Combine(paths.Saves, "keep.txt"), "keep");
                string first = SaveService.Backup(paths.Saves, paths.Backups, () => false, false);
                Check(ReadEntry(first, "Profiles/Freya/profile.txt") == "original", "nested save backup preserves bytes");
                File.WriteAllText(profile, "current-before-restore");
                string extra = Path.Combine(paths.Saves, "current-only.txt"); File.WriteAllText(extra, "retain-current");
                string stageFolder;
                using (RestorePlan plan = SaveService.Stage(first, paths.Staging, () => false)) {
                    stageFolder = plan.Folder;
                    Check(plan.Files.Length == 2 && SaveService.Conflicts(plan, paths.Saves) == 2, "restore preflight identifies file conflicts");
                    RestoreResult restored = SaveService.Restore(plan, paths.Saves, paths.Backups, () => false);
                    Check(restored.RestoredFiles == 2 && File.ReadAllText(profile) == "original", "production restore writes staged save bytes");
                    Check(File.ReadAllText(extra) == "retain-current", "restore deletes no current-only files");
                    Check(ReadEntry(restored.CurrentBackup, "Profiles/Freya/profile.txt") == "current-before-restore" &&
                        ReadEntry(restored.CurrentBackup, "current-only.txt") == "retain-current", "mandatory timestamped pre-restore backup preserves current state");
                }
                Check(!Directory.Exists(stageFolder), "owned restore staging is cleaned up");
                int backupsBefore = Directory.GetFiles(paths.Backups).Length;
                bool runningRejected = false;
                try { SaveService.Backup(paths.Saves, paths.Backups, () => true, false); } catch (InvalidOperationException) { runningRejected = true; }
                Check(runningRejected && Directory.GetFiles(paths.Backups).Length == backupsBefore, "backup refuses active game without writes");
                bool locked = false;
                using (FileStream held = File.Open(profile, FileMode.Open, FileAccess.Read, FileShare.None)) {
                    try { SaveService.Backup(paths.Saves, paths.Backups, () => false, false); }
                    catch (IOException) { locked = true; }
                }
                Check(locked && Directory.GetFiles(paths.Backups).Length == backupsBefore && File.ReadAllText(profile) == "original",
                    "locked save aborts backup without publishing a partial ZIP or leaving temporary files");
                runningRejected = false;
                try { SaveService.Backup(paths.Saves, paths.Backups, () => Directory.GetFiles(paths.Backups, "*.zip.tmp").Length > 0, false); }
                catch (InvalidOperationException) { runningRejected = true; }
                Check(runningRejected && Directory.GetFiles(paths.Backups).Length == backupsBefore && File.ReadAllText(profile) == "original",
                    "game starting before backup publication discards the temporary ZIP and preserves save bytes");
                runningRejected = false;
                try { using (SaveService.Stage(first, paths.Staging, () => true)) { } } catch (InvalidOperationException) { runningRejected = true; }
                Check(runningRejected, "restore staging refuses active game");

                string[] maliciousNames = { "../escaped.txt", "/absolute.txt", "C:/absolute.txt", "safe\\..\\escaped.txt", "safe//empty.txt", "safe/CON.txt", "safe/file:stream", "safe/trailing." };
                for (int i = 0; i < maliciousNames.Length; i++) {
                    string bad = Path.Combine(root, "bad-" + i + ".zip"); CreateZip(bad, maliciousNames[i]);
                    Reject(() => { using (SaveService.Stage(bad, paths.Staging, () => false)) { } }, "unsafe ZIP path rejected: " + maliciousNames[i]);
                }
                string duplicate = Path.Combine(root, "duplicate.zip"); CreateZip(duplicate, "Profiles/A.txt", "profiles/a.txt");
                Reject(() => { using (SaveService.Stage(duplicate, paths.Staging, () => false)) { } }, "case-insensitive duplicate ZIP names rejected");
                string collision = Path.Combine(root, "collision.zip"); CreateZip(collision, "Profiles/A", "Profiles/A/file.txt");
                Reject(() => { using (SaveService.Stage(collision, paths.Staging, () => false)) { } }, "ZIP file/folder collision rejected");
                string link = Path.Combine(root, "link.zip");
                using (FileStream file = File.Create(link))
                using (ZipArchive zip = new ZipArchive(file, ZipArchiveMode.Create)) {
                    ZipArchiveEntry entry = zip.CreateEntry("linked-save"); entry.ExternalAttributes = unchecked((int)0xa1ff0000);
                    using (StreamWriter writer = new StreamWriter(entry.Open())) writer.Write("../outside");
                }
                Reject(() => { using (SaveService.Stage(link, paths.Staging, () => false)) { } }, "symbolic-link ZIP entry rejected");
                string oversized = Path.Combine(root, "oversized.zip"); CreateZip(oversized, "huge.txt");
                byte[] bytes = File.ReadAllBytes(oversized);
                for (int i = 0; i < bytes.Length - 28; i++)
                    if (bytes[i] == 0x50 && bytes[i + 1] == 0x4b && bytes[i + 2] == 1 && bytes[i + 3] == 2) {
                        Array.Copy(BitConverter.GetBytes(0x90000000U), 0, bytes, i + 24, 4); break;
                    }
                File.WriteAllBytes(oversized, bytes);
                Reject(() => { using (SaveService.Stage(oversized, paths.Staging, () => false)) { } }, "oversized declared ZIP content rejected before extraction");
                Check(!File.Exists(Path.Combine(root, "escaped.txt")), "no archive traversal output exists");
                Check(Directory.GetDirectories(paths.Staging).Length == 0, "invalid archives leave no staging folders");
                string corrupt = Path.Combine(root, "bad-integrity.zip"); CreateZip(corrupt, "corrupted.txt");
                bytes = File.ReadAllBytes(corrupt);
                for (int i = 0; i < bytes.Length - 20; i++)
                    if (bytes[i] == 0x50 && bytes[i + 1] == 0x4b && bytes[i + 2] == 1 && bytes[i + 3] == 2) {
                        Array.Copy(BitConverter.GetBytes(0x12345678U), 0, bytes, i + 16, 4); break;
                    }
                File.WriteAllBytes(corrupt, bytes);
                Reject(() => { using (SaveService.Stage(corrupt, paths.Staging, () => false)) { } }, "corrupted ZIP entry CRC rejected before restore");
                Check(File.ReadAllText(profile) == "original" && File.ReadAllText(extra) == "retain-current", "invalid backup attempts leave current saves unchanged");
                string unicode = Path.Combine(root, "unicode.zip"); CreateZip(unicode, "Profiles/Éden/世界.sav");
                using (RestorePlan plan = SaveService.Stage(unicode, paths.Staging, () => false))
                    Check(plan.Files.Length == 1 && plan.Files[0] == "Profiles/Éden/世界.sav", "Unicode ZIP paths and CRCs survive staging");
                ProfileTests(root);
                CarryOverTests(root);
                EnhancedTests(root);
                SelectorTests();
                SessionLifecycleTests();
                LargeAddressTests(root);
                Results.Add("No forms, game process, real registry access, or display changes were performed; profile tests use an injected in-memory backend.");
                File.WriteAllLines(report, Results, new UTF8Encoding(false));
                Console.WriteLine("PASS " + (Results.Count - 1) + " checks. " + report); return 0;
            } catch (Exception error) {
                Results.Add(error.ToString()); File.WriteAllLines(report, Results, new UTF8Encoding(false));
                Console.Error.WriteLine(error.ToString()); return 1;
            }
        }
    }
}
