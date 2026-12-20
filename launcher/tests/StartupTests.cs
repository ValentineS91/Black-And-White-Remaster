using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace ReturnToEden
{
    // Standalone fixtures compiled by build.ps1.
    internal static class StartupTests
    {
        const string Prefix = "terrain-live-metadata-v6-";
        const string Boot = "{\"tid\":17204,\"qpc\":2870230410527,\"event\":\"bootstrap-installed\",\"factory\":\"01234567\"}";
        const string Early = "{\"tid\":4944,\"qpc\":2869101974531,\"event\":\"entry-candidate-admitted\"}\n";
        const string Ddraw = "{\"tid\":4944,\"qpc\":2869103037902,\"event\":\"entry-refused\",\"reason\":\"DDRAW-IAT\",\"index\":0}\n";
        static int count;

        static void Check(bool ok, string name)
        {
            if (!ok) throw new Exception("FAILED: " + name);
            count++;
            Console.WriteLine("PASS " + name);
        }

        static int Main(string[] args)
        {
            try {
                string game = Path.Combine(args[0], "startup fixtures");
                if (Directory.Exists(game)) return 65;
                Directory.CreateDirectory(game);
                List<string> events = new List<string>();
                string path = Path.Combine(game, Prefix + "123");
                File.WriteAllText(path + ".jsonl", Boot + "\n");
                File.WriteAllText(path + "-1.jsonl", Ddraw);
                EnhancedStartup watch = new EnhancedStartup(game);
                File.WriteAllText(path + "4.jsonl", Ddraw);
                File.WriteAllText(path + "-64.jsonl", Boot + "\n");
                watch.Observe(123, 2, false, null, events.Add);
                Check(watch.State == "pending", "ignores old PID logs, PID prefixes and out-of-range suffixes");
                Check(watch.Observe(123, 91, false, null, events.Add).Contains("waiting"), "long startup is unconfirmed, not refused");
                Check(events.Count == 1, "pending state does not spam diagnostics");
                string live = path + "-2.jsonl";
                File.WriteAllText(live, Early);
                watch.Observe(123, 92, false, null, events.Add);
                Check(watch.State == "initialising", "admission alone is insufficient");
                using (File.Open(live, FileMode.Open, FileAccess.ReadWrite, FileShare.None)) {
                    watch.Observe(123, 93, false, null, events.Add);
                    Check(watch.State == "unavailable", "sharing violation is recoverable");
                }
                using (var writer = new FileStream(live, FileMode.Append, FileAccess.Write, FileShare.Read)) {
                    byte[] record = Encoding.ASCII.GetBytes(Boot);
                    writer.Write(record, 0, record.Length);
                    writer.Flush();
                    watch.Observe(123, 94, false, null, events.Add);
                    Check(watch.State == "initialising", "unterminated event waits for finalisation");
                    writer.WriteByte(10);
                    writer.Flush();
                    watch.Observe(123, 95, false, null, events.Add);
                    Check(watch.State == "installed", "reads live shared handle after complete event");
                }
                Check(watch.Observe(123, 120, true, unchecked((int)0xC0000005), events.Add).Contains("0xC0000005"),
                      "late abnormal exit reports hexadecimal code");
                watch = new EnhancedStartup(game);
                File.WriteAllText(path + "-3.jsonl", Ddraw);
                Check(watch.Observe(123, 30, true, 0, events.Add).Contains("DDRAW-IAT"), "final poll catches refusal despite exit zero");
                Check(events[events.Count-1].Contains("reason=DDRAW-IAT") && !events[events.Count-1].Contains(game),
                      "logs reason without the source path");
                watch = new EnhancedStartup(game);
                File.WriteAllText(path + "-4.jsonl", Ddraw.Replace("entry-refused", "bootstrap-refused").Replace("DDRAW-IAT", "bridge-device-compose"));
                watch.Observe(123, 5, false, null, s => { throw new IOException(); });
                Check(watch.State == "bootstrap-refused", "diagnostic write failure cannot hide bootstrap refusal");
                watch = new EnhancedStartup(game);
                Check(watch.Observe(123, 55, true, 0, events.Add).Contains("unconfirmed"), "missing log never implies success or proves a moved path");
                watch = new EnhancedStartup(game);
                File.WriteAllText(path + "-5.jsonl", new string('x', 20000) + "\n" + Boot + "\n");
                watch.Observe(123, 8, false, null, events.Add);
                Check(watch.State != "installed", "bounded startup scan ignores arbitrary trailing data");
                watch = new EnhancedStartup(Path.Combine(game, "missing"));
                Check(watch.State == "unavailable", "unreadable directory does not prevent game launch");
                string renderer = Path.Combine(Directory.CreateDirectory(Path.Combine(game, "rtx-remix", "logs")).FullName, "remix-dxvk.log");
                File.WriteAllText(renderer, "[10:00:00.000] info:  Game: runblack.exe\n[BW-ngx] FG 2x submitted pairs=1\n");
                watch = new EnhancedStartup(game);
                File.WriteAllText(path + "-6.jsonl", Boot + "\n");
                Check(!watch.Observe(123, 50, false, null, events.Add).Contains("generation"), "old renderer evidence ignored");
                File.WriteAllText(renderer, "[11:00:00.000] info:  Game: runblack.exe\n[BW-pipeline] compile compute\n[BW-loading] mesh groups=51");
                Check(watch.Observe(123, 51, false, null, events.Add).Contains("shaders"), "cold shader feedback ignores incomplete records");
                File.AppendAllText(renderer, "2 queued imports=410\n[BW-loading] first traced output recorded at frame 5\n");
                Check(watch.Observe(123, 52, false, null, events.Add).Contains("512 mesh"), "assets still loading after first traced output");
                File.AppendAllText(renderer, "[BW-ngx] RR success count=1\n[BW-ngx] FG 2x submitted pairs=1\n[BW-assets] replacement assets loaded in 16000 ms\n");
                string msg = watch.Observe(123, 54, false, null, events.Add);
                Check(msg.Contains("Reconstruction active") && msg.Contains("generation active"), "observed features after load");
                Check(watch.Observe(123, 55, true, 0, events.Add).Contains("ended"), "exit supersedes loading feedback");
                Console.WriteLine("PASS " + count + " Enhanced startup checks.");
                return 0;
            } catch (Exception e) { Console.Error.WriteLine(e); return 1; }
        }
    }
}
