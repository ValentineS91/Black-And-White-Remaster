using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Xml;
using System.Xml.Linq;
using Microsoft.Win32;
using Microsoft.Win32.SafeHandles;

namespace ReturnToEden
{
    internal sealed class ProfileValue
    {
        internal string Name;
        internal RegistryValueKind Kind;
        internal byte[] Bytes;
    }
    internal sealed class ProfileData
    {
        internal string Key;
        internal readonly List<ProfileValue> Values = new List<ProfileValue>();
    }
    // Tests inject an in-memory store. Only the UI constructs WindowsProfileStore.
    internal interface IProfileStore
    {
        string[] Keys();
        ProfileValue Selector();
        ProfileData Read(string key);
        void Merge(ProfileState state, Action beforeWrite, ProfileState safety);
    }
    internal sealed class ProfileState
    {
        internal const string Reserved = "__ReturnToEden";
        internal const string Manifest = Reserved + "/v1/profile-state.xml";
        internal const string Creatures = Reserved + "/v1/creatures/";
        internal const int MaximumManifest = 1024 * 1024, MaximumProfiles = 256;
        internal const long MaximumCreatureBytes = 64L * 1024 * 1024;
        internal readonly List<ProfileData> Profiles = new List<ProfileData>();
        internal readonly List<string> CreatureFiles = new List<string>();
        internal ProfileValue Current;
        internal static readonly string[] DWords = { "CircleSlot(1)", "HAND_ORIENTATION", "IMMERSION_KEY",
            "numberofloads", "numberofsaves", "pitchaboutcentre", "player symbol", "pushscroll", "stuff", "timestarted" };
        internal static readonly string[] ValueNames = new[] { "file", "creature name", "LoveBuckets" }.Concat(DWords).ToArray();
        static readonly UnicodeEncoding Utf16 = new UnicodeEncoding(false, false, true);
        static InvalidDataException Invalid() { return new InvalidDataException("The backup's offline profile metadata is invalid or unsupported."); }
        internal static bool IsReserved(string relative)
        { return relative.Equals(Reserved, StringComparison.OrdinalIgnoreCase) || relative.StartsWith(Reserved + "/", StringComparison.OrdinalIgnoreCase); }
        internal static string KeyName(string key)
        {
            if (String.IsNullOrEmpty(key) || key.Length > 254 || key.IndexOfAny(new[] { '/', '\\' }) >= 0 || SaveService.ValidateName(key) != key)
                throw Invalid();
            return key;
        }
        static bool Hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
        // Native KeyToProfileName: initial '_' or isxdigit selects the encoded form;
        // otherwise legacy ASCII names are widened. Reject malformed native inputs.
        internal static string DecodeKey(string key)
        {
            KeyName(key);
            if (key.Any(c => c > 127)) throw Invalid();
            StringBuilder output = new StringBuilder();
            if (key[0] != '_' && !Hex(key[0])) output.Append(key);
            else for (int i = 0; i < key.Length;) {
                if (key[i] == '_') {
                    if (i + 1 >= key.Length) throw Invalid();
                    output.Append(key[i + 1]); i += 2;
                } else {
                    if (i + 4 > key.Length || !key.Substring(i, 4).All(Hex)) throw Invalid();
                    output.Append((char)Convert.ToUInt16(key.Substring(i, 4), 16)); i += 4;
                }
            }
            string name = output.ToString();
            if (name.Length == 0 || name.Length > 48 || name.IndexOf('\0') >= 0) throw Invalid();
            try { Utf16.GetBytes(name); } catch (EncoderFallbackException) { throw Invalid(); }
            return name;
        }
        internal static string WideString(byte[] bytes, int maximumCharacters)
        {
            if (bytes == null || bytes.Length < 2 || bytes.Length > (maximumCharacters + 1) * 2 ||
                bytes.Length % 2 != 0 || bytes[bytes.Length - 1] != 0 || bytes[bytes.Length - 2] != 0) throw Invalid();
            try {
                string value = Utf16.GetString(bytes, 0, bytes.Length - 2);
                if (value.IndexOf('\0') >= 0) throw Invalid();
                return value;
            } catch (DecoderFallbackException) { throw Invalid(); }
        }
        internal static string EncodeName(string name)
        {
            if (String.IsNullOrEmpty(name) || name.Length > 48 || name.IndexOf('\0') >= 0) throw Invalid();
            try { Utf16.GetBytes(name); } catch (EncoderFallbackException) { throw Invalid(); }
            StringBuilder key = new StringBuilder();
            foreach (char c in name) {
                // Native 0x107 ctype table: ASCII alphanumeric only; other UTF16
                // code units become four lowercase hex digits.
                if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) key.Append('_').Append(c);
                else key.Append(((int)c).ToString("x4", System.Globalization.CultureInfo.InvariantCulture));
            }
            return key.ToString();
        }
        internal static string CreatureName(string file)
        {
            if (file == null || !Regex.IsMatch(file, @"\AC[0-9a-fA-F]{1,8}\.erc\z", RegexOptions.CultureInvariant)) throw Invalid();
            return file;
        }
        internal static void ValidateValue(ProfileValue value, bool selector)
        {
            if (value == null || value.Bytes == null || value.Bytes.Length > 65536) throw Invalid();
            if (selector) {
                if (value.Name != "Profile" || value.Kind != RegistryValueKind.Binary) throw Invalid();
                WideString(value.Bytes, 48); return;
            }
            if (!ValueNames.Contains(value.Name, StringComparer.Ordinal)) throw Invalid();
            if (value.Name == "file") {
                if (value.Kind != RegistryValueKind.String) throw Invalid();
                CreatureName(WideString(value.Bytes, 14));
            } else if (DWords.Contains(value.Name, StringComparer.Ordinal)) {
                if (value.Kind != RegistryValueKind.DWord || value.Bytes.Length != 4) throw Invalid();
            } else if (value.Kind != RegistryValueKind.Binary) throw Invalid();
        }
        internal static HashSet<string> SaveKeys(IEnumerable<string> files)
        {
            HashSet<string> keys = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (string file in files) {
                string[] parts = file.Split('/');
                if (parts.Length >= 3 && parts[0].Equals("Profiles", StringComparison.OrdinalIgnoreCase)) keys.Add(KeyName(parts[1]));
            }
            if (keys.Count > MaximumProfiles) throw Invalid();
            return keys;
        }
        internal static string SelectedKey(IEnumerable<string> keys, ProfileValue current)
        {
            if (current == null) return null;
            ValidateValue(current, true); string selected = WideString(current.Bytes, 48);
            if (selected.Length == 0) return null;
            string canonical = EncodeName(selected), match = null, legacy = null;
            foreach (string key in keys) {
                string decoded;
                try { decoded = DecodeKey(key); } catch (InvalidDataException) { continue; }
                if (key.Equals(canonical, StringComparison.OrdinalIgnoreCase)) {
                    if (match != null && !match.Equals(key, StringComparison.OrdinalIgnoreCase)) throw Invalid();
                    match = key;
                } else if (key[0] != '_' && !Hex(key[0]) && decoded.Equals(selected, StringComparison.OrdinalIgnoreCase)) {
                    if (legacy != null && !legacy.Equals(key, StringComparison.OrdinalIgnoreCase)) throw Invalid(); legacy = key;
                }
            }
            return match ?? legacy;
        }
        internal static ProfileState Capture(IProfileStore store, IEnumerable<string> files)
        {
            ProfileState state = new ProfileState { Current = store.Selector() };
            HashSet<string> keys = SaveKeys(files);
            string selected = SelectedKey(store.Keys(), state.Current);
            if (selected != null) keys.Add(selected);
            foreach (string key in keys.OrderBy(k => k, StringComparer.Ordinal)) {
                ProfileData profile = store.Read(key);
                if (profile != null) state.Profiles.Add(profile);
            }
            state.Validate(files); return state;
        }
        internal HashSet<string> ReferencedCreatures()
        {
            HashSet<string> names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (ProfileData profile in Profiles) {
                string name = CreatureOf(profile);
                if (name != null) { names.Add(name); names.Add("Physique" + name); }
            }
            return names;
        }
        internal static string CreatureOf(ProfileData profile)
        {
            ProfileValue file = profile.Values.FirstOrDefault(v => v.Name == "file");
            return file == null ? null : CreatureName(WideString(file.Bytes, 14));
        }
        internal void Validate(IEnumerable<string> saveFiles)
        {
            if (Profiles.Count > MaximumProfiles) throw Invalid();
            if (Current != null) ValidateValue(Current, true);
            HashSet<string> represented = SaveKeys(saveFiles), unique = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            int totalValueBytes = Current == null ? 0 : Current.Bytes.Length;
            foreach (ProfileData profile in Profiles) {
                DecodeKey(profile.Key);
                if (!unique.Add(profile.Key) || profile.Values.Count > ValueNames.Length) throw Invalid();
                HashSet<string> values = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                foreach (ProfileValue value in profile.Values) {
                    ValidateValue(value, false); if (!values.Add(value.Name)) throw Invalid();
                    totalValueBytes += value.Bytes.Length; if (totalValueBytes > MaximumManifest / 2) throw Invalid();
                }
                if (!represented.Contains(profile.Key) && SelectedKey(new[] { profile.Key }, Current) == null) throw Invalid();
            }
            HashSet<string> references = ReferencedCreatures(), creatures = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (string name in CreatureFiles)
                if (!references.Contains(name) || !creatures.Add(name) || name.IndexOfAny(new[] { '/', '\\' }) >= 0) throw Invalid();
        }
        internal void ResolveSelector(IProfileStore store)
        {
            if (Current != null && WideString(Current.Bytes, 48).Length != 0 &&
                SelectedKey(Profiles.Select(p => p.Key).Concat(store.Keys()), Current) == null)
                throw new InvalidDataException("This backup selects a profile whose metadata is missing. Restore its registered profile metadata before using this backup.");
        }
        internal bool MissingSaveMetadata(IEnumerable<string> files)
        { return SaveKeys(files).Except(Profiles.Select(p => p.Key), StringComparer.OrdinalIgnoreCase).Any(); }
        static XElement ValueElement(string element, ProfileValue value)
        { return new XElement(element, new XAttribute("name", value.Name), new XAttribute("kind", value.Kind.ToString()), Convert.ToBase64String(value.Bytes)); }
        internal byte[] Serialize(IEnumerable<string> saveFiles)
        {
            Validate(saveFiles);
            XElement root = new XElement("ClassicProfileState", new XAttribute("version", "1"));
            root.Add(Current == null ? new XElement("selector", new XAttribute("absent", "true")) : ValueElement("selector", Current));
            foreach (ProfileData profile in Profiles.OrderBy(p => p.Key, StringComparer.Ordinal))
                root.Add(new XElement("profile", new XAttribute("key", profile.Key), profile.Values.OrderBy(v => v.Name, StringComparer.Ordinal).Select(v => ValueElement("value", v))));
            foreach (string name in CreatureFiles.OrderBy(s => s, StringComparer.Ordinal)) root.Add(new XElement("creature", new XAttribute("name", name)));
            using (MemoryStream stream = new MemoryStream()) {
                using (XmlWriter writer = XmlWriter.Create(stream, new XmlWriterSettings { Encoding = new UTF8Encoding(false), CloseOutput = false })) root.Save(writer);
                byte[] bytes = stream.ToArray(); if (bytes.Length > MaximumManifest) throw Invalid(); return bytes;
            }
        }
        static void Attributes(XElement node, params string[] names)
        {
            if (node.Attributes().Count() != names.Length || node.Attributes().Any(a => !names.Contains(a.Name.ToString(), StringComparer.Ordinal))) throw Invalid();
        }
        static ProfileValue ParseValue(XElement node)
        {
            Attributes(node, "name", "kind");
            if (node.Elements().Any() || node.Value.Length > 90000) throw Invalid();
            RegistryValueKind kind;
            if (!Enum.TryParse<RegistryValueKind>((string)node.Attribute("kind"), false, out kind) || kind.ToString() != (string)node.Attribute("kind")) throw Invalid();
            return new ProfileValue { Name = (string)node.Attribute("name"), Kind = kind, Bytes = Convert.FromBase64String(node.Value) };
        }
        internal static ProfileState Parse(string path, IEnumerable<string> saveFiles)
        {
            if (new FileInfo(path).Length > MaximumManifest) throw Invalid();
            try {
                XElement root;
                using (XmlReader reader = XmlReader.Create(path, new XmlReaderSettings { DtdProcessing = DtdProcessing.Prohibit,
                    XmlResolver = null, MaxCharactersInDocument = MaximumManifest, IgnoreComments = false })) root = XElement.Load(reader);
                if (root.Name != "ClassicProfileState") throw Invalid();
                Attributes(root, "version"); if ((string)root.Attribute("version") != "1") throw Invalid();
                ProfileState state = new ProfileState(); bool sawSelector = false;
                foreach (XNode item in root.Nodes()) {
                    XElement node = item as XElement;
                    if (node == null) { if (item is XText && String.IsNullOrWhiteSpace(((XText)item).Value)) continue; throw Invalid(); }
                    if (node.Name == "selector") {
                        if (sawSelector) throw Invalid(); sawSelector = true;
                        if (node.Attribute("absent") != null) {
                            Attributes(node, "absent"); if ((string)node.Attribute("absent") != "true" || node.Nodes().Any()) throw Invalid();
                        } else state.Current = ParseValue(node);
                    }
                    else if (node.Name == "profile") {
                        Attributes(node, "key"); ProfileData profile = new ProfileData { Key = (string)node.Attribute("key") };
                        foreach (XNode child in node.Nodes()) {
                            XElement value = child as XElement;
                            if (value == null) { if (child is XText && String.IsNullOrWhiteSpace(((XText)child).Value)) continue; throw Invalid(); }
                            if (value.Name != "value") throw Invalid(); profile.Values.Add(ParseValue(value));
                        }
                        state.Profiles.Add(profile);
                    } else if (node.Name == "creature") {
                        Attributes(node, "name"); if (node.Nodes().Any()) throw Invalid(); state.CreatureFiles.Add((string)node.Attribute("name"));
                    } else throw Invalid();
                }
                if (!sawSelector) throw Invalid(); state.Validate(saveFiles); return state;
            } catch (XmlException) { throw Invalid(); } catch (FormatException) { throw Invalid(); } catch (ArgumentException) { throw Invalid(); }
        }
    }
    internal sealed class WindowsProfileStore : IProfileStore
    {
        const string Root = @"Software\Lionhead Studios Ltd\Black & White\LHMultiplayer";
        [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
        static extern int RegQueryValueExW(SafeRegistryHandle key, string name, IntPtr reserved, out uint type, byte[] data, ref uint length);
        [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
        static extern int RegSetValueExW(SafeRegistryHandle key, string name, int reserved, uint type, byte[] data, uint length);
        static ProfileValue ReadValue(RegistryKey key, string name)
        {
            if (key == null) return null;
            uint kind, length = 0; int result = RegQueryValueExW(key.Handle, name, IntPtr.Zero, out kind, null, ref length);
            if (result == 2) return null;
            if (result != 0 || length > 65536) throw new InvalidDataException("An offline profile value could not be read safely.");
            byte[] bytes = new byte[length]; uint actual = length;
            result = RegQueryValueExW(key.Handle, name, IntPtr.Zero, out kind, bytes, ref actual);
            if (result != 0 || actual != length) throw new InvalidDataException("Offline profile metadata changed during backup. Try again with the game closed.");
            return new ProfileValue { Name = name, Kind = (RegistryValueKind)kind, Bytes = bytes };
        }
        public string[] Keys()
        {
            using (RegistryKey user = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry32))
            using (RegistryKey profiles = user.OpenSubKey(Root + @"\Profiles", false)) {
                string[] names = profiles == null ? new string[0] : profiles.GetSubKeyNames();
                if (names.Length > ProfileState.MaximumProfiles) throw new InvalidDataException("There are too many registered profiles for this backup format.");
                return names;
            }
        }
        public ProfileValue Selector()
        {
            using (RegistryKey user = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry32))
            using (RegistryKey root = user.OpenSubKey(Root, false)) return ReadValue(root, "Profile");
        }
        public ProfileData Read(string name)
        {
            ProfileState.DecodeKey(name);
            using (RegistryKey user = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry32))
            using (RegistryKey key = user.OpenSubKey(Root + @"\Profiles\" + name, false)) {
                if (key == null) return null;
                ProfileData profile = new ProfileData { Key = name };
                foreach (string valueName in ProfileState.ValueNames) { ProfileValue value = ReadValue(key, valueName); if (value != null) profile.Values.Add(value); }
                return profile;
            }
        }
        static void Set(RegistryKey key, ProfileValue value)
        {
            if (RegSetValueExW(key.Handle, value.Name, 0, (uint)value.Kind, value.Bytes, (uint)value.Bytes.Length) != 0)
                throw new IOException("Offline profile metadata could not be restored. The pre-restore backup is preserved.");
            ProfileValue actual = ReadValue(key, value.Name);
            if (actual == null || actual.Kind != value.Kind || !actual.Bytes.SequenceEqual(value.Bytes))
                throw new IOException("Offline profile metadata did not verify after restore. The pre-restore backup is preserved.");
        }
        static void CheckUnchanged(RegistryKey key, string name, ProfileValue expected)
        {
            ProfileValue current = ReadValue(key, name);
            if (expected == null ? current != null :
                current == null || current.Kind != expected.Kind || !current.Bytes.SequenceEqual(expected.Bytes))
                throw new IOException("Your profile changed while the launcher was restoring. Close the game and make a new backup before trying again.");
        }
        public void Merge(ProfileState state, Action beforeWrite, ProfileState safety)
        {
            using (RegistryKey user = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry32)) {
                foreach (ProfileData profile in state.Profiles) {
                    ProfileData previous = safety.Profiles.FirstOrDefault(p =>
                        String.Equals(p.Key, profile.Key, StringComparison.OrdinalIgnoreCase));
                    ProfileState.DecodeKey(profile.Key); beforeWrite();
                    using (RegistryKey key = user.CreateSubKey(Root + @"\Profiles\" + profile.Key))
                        foreach (ProfileValue value in profile.Values) {
                            ProfileState.ValidateValue(value, false); beforeWrite();
                            CheckUnchanged(key, value.Name, previous == null ? null :
                                previous.Values.FirstOrDefault(v => v.Name == value.Name));
                            Set(key, value);
                        }
                }
                if (state.Current != null) {
                    ProfileState.ValidateValue(state.Current, true); beforeWrite();
                    using (RegistryKey key = user.CreateSubKey(Root)) {
                        CheckUnchanged(key, "Profile", safety.Current);
                        Set(key, state.Current);
                    }
                } else {
                    beforeWrite();
                    using (RegistryKey key = user.OpenSubKey(Root, true)) {
                        CheckUnchanged(key, "Profile", safety.Current);
                        if (key == null) return;
                        key.DeleteValue("Profile", false);
                        if (ReadValue(key, "Profile") != null) throw new IOException("The absent profile selector did not verify after restore. The safety backup is preserved.");
                    }
                }
            }
        }
    }
}
