using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Security.Cryptography;
using Microsoft.Win32;

// Compiled into both Setup and the removal tool. Legacy registrations and
// absolute SHORTCUT paths have no provable owner and must be left alone.
internal sealed class InstallOwnership
{
    const string Prefix = "# Installation\t";
    const string Parent = @"Software\Microsoft\Windows\CurrentVersion\Uninstall\";
    internal const string Desktop = "desktop", Menu = "startmenu";
    readonly string id;
    internal readonly string Folder;
    internal string Header { get { return Prefix + id; } }
    internal string Key { get { return Parent + "BlackAndWhiteRTXEnhanced-" + id; } }
    internal string Tag { get { return id.Substring(0, 10); } }
    internal string Command { get { return "\"" + Path.Combine(Folder, "Uninstall Black & White Enhanced.exe") + "\""; } }

    internal InstallOwnership(string folder) : this(folder, Guid.NewGuid().ToString("N")) { }
    InstallOwnership(string folder, string token)
    {
        Folder = Path.GetFullPath(folder).TrimEnd('\\', '/');
        id = token;
    }

    internal static InstallOwnership Read(string folder, string[] lines)
    {
        if (lines.Length < 2 || !lines[1].StartsWith(Prefix, StringComparison.Ordinal) ||
            lines.Count(line => line.StartsWith(Prefix, StringComparison.Ordinal)) != 1) return null;
        string value = lines[1].Substring(Prefix.Length);
        Guid parsed;
        if (!Guid.TryParseExact(value, "N", out parsed) || parsed == Guid.Empty || parsed.ToString("N") != value) return null;
        return new InstallOwnership(folder, value);
    }

    internal Dictionary<string,object> Registration(string title, string release)
    {
        var values = new Dictionary<string,object> {
            { "DisplayName", title + " (" + Tag + ")" }, { "InstallLocation", Folder },
            { "UninstallString", Command }, { "InstallationId", id },
            { "DisplayIcon", Path.Combine(Folder, "Play Black & White.exe") },
            { "Publisher", "Black & White RTX Remaster" }, { "NoModify", 1 }, { "NoRepair", 1 }
        };
        if (release != null) values.Add("DisplayVersion", release);
        return values;
    }

    internal void Register(string title, string release)
    {
        using (var existing = Registry.CurrentUser.OpenSubKey(Key))
            if (existing != null) throw new IOException("The installation identifier is already registered.");
        using (var key = Registry.CurrentUser.CreateSubKey(Key)) {
            if (key == null || key.ValueCount != 0) throw new IOException("Could not create a separate uninstall entry.");
            foreach (var item in Registration(title, release)) key.SetValue(item.Key, item.Value);
        }
    }

    internal bool Matches(Func<string,object> read)
    {
        return Object.Equals(read("InstallationId"), id) &&
            String.Equals(read("InstallLocation") as string, Folder, StringComparison.OrdinalIgnoreCase) &&
            String.Equals(read("UninstallString") as string, Command, StringComparison.OrdinalIgnoreCase);
    }

    internal void Unregister()
    {
        using (var key = Registry.CurrentUser.OpenSubKey(Key)) {
            if (key == null || key.SubKeyCount != 0 ||
                !Matches(k => key.GetValue(k, null, RegistryValueOptions.DoNotExpandEnvironmentNames))) return;
        }
        Registry.CurrentUser.DeleteSubKey(Key, false);
    }

    internal string Link(string role, string directory)
    {
        if (role != Desktop && role != Menu) throw new InvalidDataException("Invalid shortcut role.");
        if (String.IsNullOrWhiteSpace(directory) || !Path.IsPathRooted(directory))
            throw new IOException("The shortcut folder is unavailable.");
        return Path.Combine(directory, (role == Menu ? "Play " : "") + "Black & White RTX Enhanced (" + Tag + ").lnk");
    }

    internal static string Fingerprint(string path)
    {
        using (var input = File.OpenRead(path))
        using (var hash = SHA256.Create()) return BitConverter.ToString(hash.ComputeHash(input)).Replace("-", "");
    }

    internal static bool Direct(string path)
    {
        for (string p = path; p != null; p = Path.GetDirectoryName(p))
            if ((File.GetAttributes(p) & FileAttributes.ReparsePoint) != 0) return false;
        return true;
    }

    internal void RemoveLink(string row, string desktop, string programs)
    {
        string[] cells = row.Split('\t');
        if (cells.Length != 3 || cells[0] != "SHORTCUT" || cells[2].Length != 64 ||
            (cells[1] != Desktop && cells[1] != Menu)) return;
        string directory = cells[1] == Desktop ? desktop : programs;
        if (String.IsNullOrEmpty(directory)) return;
        string path = Link(cells[1], directory);
        if (!File.Exists(path) || !Direct(path) || new FileInfo(path).Length > 1024 * 1024 ||
            Fingerprint(path) != cells[2]) return;
        Type shellType = Type.GetTypeFromProgID("WScript.Shell");
        if (shellType == null) return;
        object shell = Activator.CreateInstance(shellType);
        object link = shellType.InvokeMember("CreateShortcut", BindingFlags.InvokeMethod, null, shell, new object[] { path });
        Func<string,string> field = name => link.GetType().InvokeMember(name, BindingFlags.GetProperty, null, link, null) as string;
        if (String.Equals(field("TargetPath"), Path.Combine(Folder, "Play Black & White.exe"), StringComparison.OrdinalIgnoreCase) &&
            String.Equals(field("WorkingDirectory"), Folder, StringComparison.OrdinalIgnoreCase) &&
            String.IsNullOrEmpty(field("Arguments")) && Fingerprint(path) == cells[2])
            File.Delete(path);
    }
}
