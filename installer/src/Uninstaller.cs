using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Windows.Forms;
using Microsoft.Win32;

namespace RemasterUninstall
{
    internal static class Program
    {
        private const string ProductTitle = "Black & White RTX Enhanced";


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
                    "Remove " + ProductTitle + " from:\n" + targetDir + "\n\nYour saved games in Documents\\My Games\\Black & White will NOT be deleted.",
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

                InstallOwnership owner = InstallOwnership.Read(targetDir, lines);
                if (owner != null && shortcutsToDelete.Count != 0)
                {
                    bool fixture = noRegistry && args.Contains("--fixture-shortcuts");
                    string parent = Path.GetDirectoryName(targetDir);
                    string desktop = fixture ? Path.Combine(parent, "desktop") : Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
                    string programs = fixture ? Path.Combine(parent, "startmenu") : Environment.GetFolderPath(Environment.SpecialFolder.Programs);
                    if (!fixture && !String.IsNullOrEmpty(programs)) programs = Path.Combine(programs, "Black & White RTX Enhanced");
                    foreach (string row in shortcutsToDelete) owner.RemoveLink(row, desktop, programs);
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
                    MessageBox.Show(ProductTitle + " has been uninstalled.", ProductTitle, MessageBoxButtons.OK, MessageBoxIcon.Information);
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
