using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows.Forms;
using Microsoft.Win32;

namespace RemasterUninstall
{
    // Finds programs that are running from the files this uninstall would delete. Full paths decide, so
    // another copy of the game in a different folder never counts, even though its programs have the same names.
    internal static class RunningPrograms
    {
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern IntPtr OpenProcess(uint access, bool inherit, int id);
        [DllImport("kernel32.dll")]
        private static extern bool CloseHandle(IntPtr handle);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool QueryFullProcessImageName(IntPtr process, uint flags, StringBuilder path, ref int size);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr CreateFile(string path, uint access, uint share, IntPtr security, uint mode, uint flags, IntPtr template);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern uint GetFinalPathNameByHandle(IntPtr file, StringBuilder path, uint size, uint flags);

        // The real path behind short names and substituted drive letters. The path itself if it cannot be opened.
        internal static string RealPath(string path)
        {
            IntPtr file = CreateFile(path, 0, 7, IntPtr.Zero, 3, 0x02000000, IntPtr.Zero);
            if (file == new IntPtr(-1)) return path;
            try
            {
                StringBuilder real = new StringBuilder(32768);
                uint length = GetFinalPathNameByHandle(file, real, (uint)real.Capacity, 0);
                return length == 0 || length >= real.Capacity ? path : real.ToString();
            }
            finally { CloseHandle(file); }
        }

        private static string ImagePath(int id)
        {
            IntPtr process = OpenProcess(0x1000, false, id); // Limited query. Works for elevated programs too.
            if (process == IntPtr.Zero) return null;
            try
            {
                StringBuilder path = new StringBuilder(32768);
                int size = path.Capacity;
                return QueryFullProcessImageName(process, 0, path, ref size) ? path.ToString() : null;
            }
            finally { CloseHandle(process); }
        }

        // Windows refuses to open a running program for writing. Nothing is written here.
        internal static bool InUse(string file)
        {
            try
            {
                using (new FileStream(file, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite | FileShare.Delete)) { }
                return false;
            }
            catch (IOException ex)
            {
                int code = ex.HResult & 0xffff;
                return code == 32 || code == 33;
            }
            catch (UnauthorizedAccessException) { return false; }
        }

        internal static List<string> Find(IEnumerable<string> installed)
        {
            var programs = new Dictionary<string, List<string>>(StringComparer.OrdinalIgnoreCase);
            foreach (string file in installed)
            {
                if (!file.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) || !File.Exists(file)) continue;
                string name = Path.GetFileNameWithoutExtension(file);
                if (!programs.ContainsKey(name)) programs.Add(name, new List<string>());
                programs[name].Add(file);
            }
            var running = new SortedSet<string>(StringComparer.OrdinalIgnoreCase);
            int self = Process.GetCurrentProcess().Id;
            foreach (Process process in Process.GetProcesses())
            {
                using (process)
                {
                    List<string> files;
                    if (process.Id == self || !programs.TryGetValue(process.ProcessName, out files)) continue;
                    string image = ImagePath(process.Id);
                    string real = image == null ? null : RealPath(image);
                    foreach (string file in files)
                    {
                        // Another account's program can hide its path. Then ask whether our own file is in use.
                        if (real == null ? InUse(file) : String.Equals(real, RealPath(file), StringComparison.OrdinalIgnoreCase))
                            running.Add(Path.GetFileName(file));
                    }
                }
            }
            return running.ToList();
        }
    }

    internal static class Program
    {
        private const string ProductTitle = "Black & White RTX Enhanced";
        // Exit codes: 0 removed or the player answered No, 1 failed, 2 no install-manifest.txt,
        // 3 refused because this copy of the game is running. After 3 nothing has been removed.
        private const int StillRunning = 3;

        // The game writes each trained creature here. Setup never lists those files, so they stay.
        private static string Creatures(string targetDir)
        {
            return Path.Combine(targetDir, "game", "Scripts", "CreatureMind");
        }

        [STAThread]
        internal static int Main(string[] args)
        {
            bool silent = false;
            bool noRegistry = false;
            string targetDir = AppDomain.CurrentDomain.BaseDirectory;

            for (int i = 0; i < args.Length; i++)
            {
                if (string.Equals(args[i], "--silent", StringComparison.OrdinalIgnoreCase))
                {
                    silent = true;
                }
                else if (string.Equals(args[i], "--no-registry", StringComparison.OrdinalIgnoreCase))
                {
                    noRegistry = true;
                }
                else if (string.Equals(args[i], "--dir", StringComparison.OrdinalIgnoreCase) && i + 1 < args.Length)
                {
                    targetDir = args[++i];
                }
            }

            targetDir = Path.GetFullPath(targetDir).TrimEnd('\\', '/');
            string manifestPath = Path.Combine(targetDir, "install-manifest.txt");
            if (!File.Exists(manifestPath))
            {
                if (!silent)
                {
                    MessageBox.Show("Install manifest not found: " + manifestPath, ProductTitle, MessageBoxButtons.OK, MessageBoxIcon.Error);
                }
                return 2;
            }

            if (!silent)
            {
                DialogResult res = MessageBox.Show(
                    "Remove " + ProductTitle + " from:\n" + targetDir + "\n\nYour saved games in Documents\\My Games\\Black & White will NOT be deleted." +
                    "\n\nYour trained creature will NOT be deleted either. Its files stay in:\n" + Creatures(targetDir) +
                    "\nYour saved games need them. Keep or back up that folder before you delete anything that is left.",
                    "Uninstall " + ProductTitle,
                    MessageBoxButtons.YesNo,
                    MessageBoxIcon.Question);
                if (res != DialogResult.Yes)
                {
                    return 0;
                }
            }

            try
            {
                string[] lines = File.ReadAllLines(manifestPath, new UTF8Encoding(false, true));
                List<string> filesToDelete = new List<string>();
                var folders = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                var checkedPaths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                if (!InstallOwnership.Direct(manifestPath)) throw new IOException("The installation inventory is linked.");
                List<string> shortcutsToDelete = new List<string>();

                foreach (string raw in lines)
                {
                    if (string.IsNullOrWhiteSpace(raw) || raw.StartsWith("#", StringComparison.Ordinal))
                    {
                        continue;
                    }
                    if (raw.StartsWith("SHORTCUT\t", StringComparison.Ordinal))
                    {
                        shortcutsToDelete.Add(raw);
                    }
                    else if (raw.StartsWith("FILE\t", StringComparison.Ordinal))
                    {
                        string rel = raw.Substring("FILE\t".Length).Replace('/', '\\');
                        if (rel.IndexOf("..", StringComparison.Ordinal) >= 0 || Path.IsPathRooted(rel))
                        {
                            continue;
                        }
                        string full = Path.GetFullPath(Path.Combine(targetDir, rel));
                        if (full.StartsWith(targetDir + "\\", StringComparison.OrdinalIgnoreCase))
                        {
                            for (string p = Path.GetDirectoryName(full); p != null && !String.Equals(p, targetDir, StringComparison.OrdinalIgnoreCase);
                                p = Path.GetDirectoryName(p))
                            {
                                if (!checkedPaths.Add(p)) break;
                                if (Directory.Exists(p))
                                {
                                    if ((File.GetAttributes(p) & FileAttributes.ReparsePoint) != 0)
                                        throw new IOException("An installed folder was replaced with a link. No files removed.");
                                    folders.Add(p);
                                }
                            }
                            if (File.Exists(full) && (File.GetAttributes(full) & FileAttributes.ReparsePoint) != 0)
                                throw new IOException("An installed file was replaced with a link. No files removed.");
                            filesToDelete.Add(full);
                        }
                    }
                }

                // Last step before anything is removed.
                for (List<string> running; (running = RunningPrograms.Find(filesToDelete)).Count != 0;)
                {
                    string message = "Black & White is still running from this folder:\n" + targetDir + "\n(" + String.Join(", ", running) +
                        ")\n\nClose the game and its launcher first. Nothing has been removed.";
                    if (silent) Console.Error.WriteLine(message);
                    if (silent || MessageBox.Show(message, "Uninstall " + ProductTitle, MessageBoxButtons.RetryCancel,
                        MessageBoxIcon.Information) != DialogResult.Retry) return StillRunning;
                }

                InstallOwnership owner = InstallOwnership.Read(targetDir, lines);
                if (owner != null && shortcutsToDelete.Count != 0)
                {
                    bool fixture = noRegistry && args.Contains("--fixture-shortcuts");
                    string parent = Path.GetDirectoryName(targetDir);
                    string desktop = fixture ? Path.Combine(parent, "desktop") : Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
                    string programs = fixture ? Path.Combine(parent, "startmenu") : Environment.GetFolderPath(Environment.SpecialFolder.Programs);
                    if (!fixture && !String.IsNullOrEmpty(programs)) programs = Path.Combine(programs, "Black & White RTX Enhanced");
                    foreach (string row in shortcutsToDelete) owner.RemoveLink(row, desktop, programs);
                    // Setup made this folder. Another copy's shortcut in it keeps it.
                    try
                    {
                        if (!String.IsNullOrEmpty(programs) && Directory.Exists(programs) && InstallOwnership.Direct(programs) &&
                            !Directory.EnumerateFileSystemEntries(programs).Any()) Directory.Delete(programs, false);
                    }
                    catch (IOException) { }
                    catch (UnauthorizedAccessException) { }
                }

                string selfPath = Path.GetFullPath(System.Reflection.Assembly.GetExecutingAssembly().Location);
                foreach (string file in filesToDelete)
                {
                    if (string.Equals(file, selfPath, StringComparison.OrdinalIgnoreCase))
                    {
                        continue;
                    }
                    if (File.Exists(file))
                    {
                        File.SetAttributes(file, FileAttributes.Normal);
                        File.Delete(file);
                    }
                }

                File.Delete(manifestPath);

                // Never walk unrelated subtrees or prune user-created empty folders.
                if (Directory.Exists(targetDir))
                {
                    foreach (string dir in folders.OrderByDescending(d => d.Length))
                    {
                        try
                        {
                            if (!Directory.EnumerateFileSystemEntries(dir).Any())
                            {
                                Directory.Delete(dir, false);
                            }
                        }
                        catch (IOException) { }
                        catch (UnauthorizedAccessException) { }
                    }
                }

                if (!noRegistry && owner != null) owner.Unregister();

                if (!silent)
                {
                    bool creatures = Directory.Exists(Creatures(targetDir)) && Directory.EnumerateFiles(Creatures(targetDir), "*.erc").Any();
                    MessageBox.Show(ProductTitle + " has been uninstalled." + (creatures ?
                        "\n\nYour trained creature's files are still here. Keep or back up this folder:\n" + Creatures(targetDir) : ""), ProductTitle, MessageBoxButtons.OK, MessageBoxIcon.Information);
                }
                return 0;
            }
            catch (Exception ex)
            {
                if (!silent)
                {
                    MessageBox.Show("Uninstall failed: " + ex.Message, ProductTitle, MessageBoxButtons.OK, MessageBoxIcon.Error);
                }
                return 1;
            }
        }
    }
}
