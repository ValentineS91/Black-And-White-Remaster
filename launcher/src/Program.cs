using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace ReturnToEden
{
    internal static class Program
    {
        [DllImport("user32.dll")] static extern bool SetProcessDpiAwarenessContext(IntPtr context);
        [DllImport("shcore.dll")] static extern int SetProcessDpiAwareness(int awareness);
        [DllImport("user32.dll")] static extern bool SetProcessDPIAware();
        static void EnableDpiAwareness()
        {
            try { if (SetProcessDpiAwarenessContext(new IntPtr(-4))) return; } catch (EntryPointNotFoundException) { }
            catch (DllNotFoundException) { }
            try { if (SetProcessDpiAwareness(2) == 0) return; } catch (EntryPointNotFoundException) { }
            catch (DllNotFoundException) { }
            try { SetProcessDPIAware(); } catch (EntryPointNotFoundException) { }
        }
        [STAThread]
        static int Main(string[] args)
        {
            // Self tests use fixtures only: no forms, game process, registry, or display changes.
            if (args.Length == 2 && args[0] == "--self-test") return LauncherSelfTest.Run(args[1]);
            EnableDpiAwareness();
            Application.EnableVisualStyles(); Application.SetCompatibleTextRenderingDefault(false);
            try {
                string notInstalled = LauncherPaths.NotInstalled(AppDomain.CurrentDomain.BaseDirectory);
                if (notInstalled != null) throw new InvalidDataException(notInstalled);
                LauncherPaths paths = new LauncherPaths(AppDomain.CurrentDomain.BaseDirectory,
                    Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                    Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments));
                paths.ValidatePackage();
                if (!paths.Enhanced && !paths.RemixTrial) throw new InvalidDataException("The RTX Enhanced edition certificate is missing. Keep this launcher with its complete Enhanced package.");
                Application.Run(new MainForm(paths)); return 0;
            } catch (Exception error) {
                MessageBox.Show(error.Message, "Black & White", MessageBoxButtons.OK, MessageBoxIcon.Information);
                return 1;
            }
        }
    }
}
