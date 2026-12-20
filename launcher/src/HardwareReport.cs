using System;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;

namespace ReturnToEden
{
    internal static class HardwareReport
    {
        const string Unknown = "Unknown";

        internal const string ReleaseFile = "remaster-version.txt";
        internal static string Release(string value)
        {
            return value != null && value.Length <= 20 &&
                Regex.IsMatch(value, @"\A(?:0|[1-9][0-9]?)\.(?:0|[1-9][0-9]?)\.(?:0|[1-9][0-9]?)(?:-(?:test|rc)\.[1-9][0-9]{0,2})?\z", RegexOptions.CultureInvariant)
                ? value : Unknown;
        }

        // A display label only. Never use the release string to decide compatibility.
        internal static string InstalledRelease(string package)
        {
            string path = Path.Combine(package, ReleaseFile);
            try {
                if ((File.GetAttributes(path) & (FileAttributes.ReparsePoint | FileAttributes.Directory)) != 0) return Unknown;
                using (FileStream source = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read)) {
                    if (source.Length < 5 || source.Length > 20) return Unknown;
                    byte[] data = new byte[(int)source.Length];
                    if (source.Read(data, 0, data.Length) != data.Length) return Unknown;
                    return Release(System.Text.Encoding.ASCII.GetString(data));
                }
            } catch (IOException) { return Unknown; }
            catch (UnauthorizedAccessException) { return Unknown; }
            catch (System.Security.SecurityException) { return Unknown; }
        }

        // DISPLAY_DEVICEW has two trailing 128-WCHAR fields (ID and registry key).
        // Reserve their native space without converting either to a managed string.
        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode, Size = 840)]
        struct DisplayDevice
        {
            internal int Size;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] internal string Name;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] internal string Description;
            internal uint Flags;
        }

        [DllImport("user32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        static extern bool EnumDisplayDevicesW(string device, uint index, ref DisplayDevice entry, uint flags);

        // Never echo arbitrary driver strings, friendly display names or XML titles.
        // Match the complete model, including only recognised product suffixes.
        static string Model(string value)
        {
            if (String.IsNullOrEmpty(value) || value.Length > 96) return Unknown;
            const string pattern = @"\A(?:NVIDIA (?:GeForce (?:RTX|GTX) [0-9]{3,4}(?: Ti)?(?: SUPER)?(?: Laptop GPU| with Max-Q Design)?|RTX A?[0-9]{4}(?: Ada Generation)?(?: Laptop GPU)?)"
                + @"|AMD Radeon(?:\(TM\))? RX [0-9]{3,4}(?:M|S| XT| XTX| GRE)?"
                + @"|Intel(?:\(R\))? Arc(?:\(TM\))? [AB][0-9]{3}M?(?: Graphics)?"
                + @"|Microsoft Basic Display Adapter)\z";
            return Regex.IsMatch(value, pattern, RegexOptions.CultureInvariant) ? value : Unknown;
        }

        // Screen.DeviceName identifies a desktop output. Hybrid laptops can use a
        // different GPU for rendering, so this is never a renderer eligibility test.
        internal static string Adapter(string displayName)
        {
            if (String.IsNullOrEmpty(displayName) || displayName.Length > 31 ||
                !Regex.IsMatch(displayName, @"\A\\\\\.\\DISPLAY[0-9]+\z", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant))
                return Unknown;
            try {
                for (uint i = 0; i < 64; i++) {
                    DisplayDevice entry = new DisplayDevice();
                    entry.Size = Marshal.SizeOf(typeof(DisplayDevice));
                    if (!EnumDisplayDevicesW(null, i, ref entry, 0)) break;
                    if (String.Equals(entry.Name, displayName, StringComparison.OrdinalIgnoreCase))
                        return Model(entry.Description);
                }
            } catch (DllNotFoundException) {
            } catch (EntryPointNotFoundException) {
            } catch (System.Security.SecurityException) {
            } catch (MarshalDirectiveException) {
            }
            return Unknown;
        }

        static string Resolution(int width, int height)
        {
            if (width <= 0 || height <= 0 || width > 65535 || height > 65535) return Unknown;
            return String.Format(CultureInfo.InvariantCulture, "{0} x {1}", width, height);
        }

        // Build the export from an allowlist, even if the UI passes untrusted
        // settings. No log reads, system identifiers or environment lookups.
        internal static string Describe(string version, string adapter, int displayWidth, int displayHeight,
                                        int outputWidth, int outputHeight, string preset, string release = null)
        {
            if (String.IsNullOrEmpty(version) || version.Length > 24 ||
                !Regex.IsMatch(version, @"\A(?:[vV]?[0-9]{1,2}(?:\.[0-9]{1,5}){1,3}|R[0-9]{1,3})\z", RegexOptions.CultureInvariant))
                version = Unknown;
            switch (preset) {
                case "high": case "balanced": case "ultra-performance": case "ultra": case "performance": break;
                default: preset = Unknown; break;
            }
            return String.Join(Environment.NewLine, new string[] {
                "Black & White RTX",
                "Package version " + Release(release),
                "Launcher version " + version,
                "Display adapter " + Model(adapter),
                "Display resolution " + Resolution(displayWidth, displayHeight),
                "Selected output " + Resolution(outputWidth, outputHeight),
                "RTX preset " + preset,
                ""
            });
        }
    }
}
