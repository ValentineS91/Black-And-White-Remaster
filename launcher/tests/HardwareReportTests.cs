using System;
using System.Runtime.InteropServices;

namespace ReturnToEden
{
    // Standalone fixtures. Only invalid display names enter Adapter, so no
    // machine-specific graphics state or native calls are required.
    internal static class HardwareReportTests
    {
        static int checks;

        static void Check(bool ok, string message)
        {
            if (!ok) throw new Exception("FAILED " + message);
            ++checks;
        }

        static int Main()
        {
            Type device = typeof(HardwareReport).GetNestedType("DisplayDevice", System.Reflection.BindingFlags.NonPublic);
            Check(Marshal.SizeOf(device) == 840 && Marshal.OffsetOf(device, "Flags").ToInt32() == 324, "DISPLAY_DEVICEW layout");
            Check(HardwareReport.Adapter(null) == "Unknown" &&
                  HardwareReport.Adapter(@"\\.\DISPLAY1\Monitor0") == "Unknown", "invalid display fallback");
            string gpu = "NVIDIA GeForce RTX 4090";
            string report = HardwareReport.Describe("0.2.0.0", gpu, 3840, 2160, 2560, 1440, "balanced");
            Check(report == String.Join(Environment.NewLine, new string[] {
                "Black & White RTX", "Package version Unknown", "Launcher version 0.2.0.0", "Display adapter " + gpu,
                "Display resolution 3840 x 2160", "Selected output 2560 x 1440", "RTX preset balanced", ""
            }), "export has only the approved fields");
            foreach (string release in new[] { "1.0.0", "0.1.2-test.3", "99.99.99-rc.999" })
                Check(HardwareReport.Describe("0.4.1.0",gpu,1920,1080,1280,720,"high",release)
                    .Contains("Package version " + release + Environment.NewLine + "Launcher version 0.4.1.0"), "separate versions");
            foreach (string value in new[] { "1.0", "01.0.0", "1.0.0\n", "1.0.0-rc.0", "1.0.0-test.1000", "0.0.0.0", "1.0.0\r\nName", "x", "１.２.３" })
                Check(HardwareReport.Release(value) == "Unknown", "reject arbitrary package text");
            foreach (string model in new string[] { "NVIDIA GeForce RTX 4070 Ti SUPER", "NVIDIA GeForce RTX 4060 Laptop GPU",
                                                    "AMD Radeon RX 7900 XTX", "Intel(R) Arc(TM) A770 Graphics" })
                Check(HardwareReport.Describe("R3", model, 1, 1, 1, 1, "high").Contains("Display adapter " + model), "GPU model");
            foreach (string preset in new string[] { "performance", "balanced", "high", "ultra", "ultra-performance" })
                Check(HardwareReport.Describe("v1.2", gpu, 1, 1, 1, 1, preset).Contains("RTX preset " + preset), "preset ID");
            string empty = HardwareReport.Describe(null, null, 0, 0, 0, 0, null);
            foreach (string bad in new string[] { "", "PlayerSurname", @"C:\Example\Private\game", @"\\host\share",
                         "user@example.org", "high\r\nlog", "1.2\n", gpu + "\n", gpu + "\0secret", gpu + " Account",
                         "GPU-1234", "192.168.0.1", "0.2.0.0/secret", "high\u202e", new string('X', 8192) })
                Check(HardwareReport.Describe(bad, bad, -1, 100, 100, Int32.MaxValue, bad, bad) == empty, "unexpected text rejected");
            Console.WriteLine("PASS hardware report fixtures " + checks);
            return 0;
        }
    }
}
