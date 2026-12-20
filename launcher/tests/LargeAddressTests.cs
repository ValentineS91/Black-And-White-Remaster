using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;

namespace ReturnToEden
{
    // 4 GB switch (src/launcher-general-v1/LargeAddress.cs) on fixture files only. A fixture PE header stands in
    // for runblack.exe: e_lfanew 0x140, so the file header's Characteristics byte is at 0x156 as in the real file.
    internal static partial class LauncherSelfTest
    {
        static byte[] LargeAddressFixture(byte flag)
        {
            byte[] bytes = new byte[0x400];
            bytes[0] = (byte)'M'; bytes[1] = (byte)'Z';
            BitConverter.GetBytes(0x140).CopyTo(bytes, 0x3C);
            bytes[0x140] = (byte)'P'; bytes[0x141] = (byte)'E';
            bytes[0x144] = 0x4C; bytes[0x145] = 0x01;          // i386
            bytes[LargeAddressSwitch.FlagOffset] = flag;
            for (int i = 0x200; i < bytes.Length; i++) bytes[i] = (byte)(i * 7);
            return bytes;
        }
        static void LargeAddressTests(string root)
        {
            string folder = Path.Combine(root, "large-address");
            string game = Path.Combine(folder, "game"), originals = Path.Combine(folder, "originals");
            Directory.CreateDirectory(game);
            string exe = Path.Combine(game, "runblack.exe");
            byte[] off = LargeAddressFixture(LargeAddressSwitch.FlagOff), on = LargeAddressFixture(LargeAddressSwitch.FlagOn);
            var known = new LargeAddressSwitch.Known(LargeAddressSwitch.Hash(off), LargeAddressSwitch.Hash(on));
            List<string> log = new List<string>();
            Action<string> note = m => log.Add(m);

            Check(LargeAddressSwitch.FlagOffset == 0x156 && LargeAddressSwitch.FlagOff == 0x0F && LargeAddressSwitch.FlagOn == 0x2F &&
                LargeAddressSwitch.OriginalSha256 == "fd5ab54f7a885422130b27296dc5de9ad221447e1025014e4f6b5f69bc241d29" &&
                LargeAddressSwitch.PatchedSha256 == "7edd55ba0cb44564104656252fbacdcfbd44a38f0d51799f782d93a131755a66",
                "4 GB switch: production offset, flag values and the two runblack.exe hashes");
            Check(LargeAddressSwitch.HeaderMatches(off) && LargeAddressSwitch.Classify(off, known) == LargeAddressSwitch.State.Off &&
                LargeAddressSwitch.Classify(on, known) == LargeAddressSwitch.State.On, "4 GB switch: fixture header and states recognised");
            Check(LargeAddressSwitch.Classify(off) == LargeAddressSwitch.State.Unknown, "4 GB switch: a file that is not runblack.exe 1.42 is unknown to production");

            File.WriteAllBytes(exe, off);
            Check(LargeAddressSwitch.Apply(exe, false, originals, note, known) == null && File.ReadAllBytes(exe).SequenceEqual(off) &&
                !Directory.Exists(originals), "4 GB switch: off when already off changes nothing");
            Check(LargeAddressSwitch.Apply(exe, true, originals, note, known) == null && File.ReadAllBytes(exe).SequenceEqual(on),
                "4 GB switch: on sets exactly the flag byte");
            byte[] after = File.ReadAllBytes(exe);
            Check(Enumerable.Range(0, off.Length).Count(i => off[i] != after[i]) == 1 && after[0x156] == 0x2F,
                "4 GB switch: one byte differs from the original, at 0x156");
            string kept = Directory.GetFiles(originals).SingleOrDefault();
            Check(kept != null && File.ReadAllBytes(kept).SequenceEqual(off), "4 GB switch: a copy of the original is kept in the launcher's folder");
            Check(LargeAddressSwitch.Apply(exe, true, originals, note, known) == null && File.ReadAllBytes(exe).SequenceEqual(on),
                "4 GB switch: on when already on changes nothing");
            Check(LargeAddressSwitch.Apply(exe, false, originals, note, known) == null && File.ReadAllBytes(exe).SequenceEqual(off),
                "4 GB switch: off gives back the original byte for byte");
            Check(Directory.GetFiles(game).Length == 1, "4 GB switch: no temporary file left beside the game");

            byte[] other = (byte[])off.Clone(); other[0x300] ^= 1;
            File.WriteAllBytes(exe, other);
            log.Clear();
            string line = LargeAddressSwitch.Apply(exe, true, originals, note, known);
            Check(line == LargeAddressSwitch.Unavailable && File.ReadAllBytes(exe).SequenceEqual(other) && log.Any(m => m.Contains("not a recognised version")),
                "4 GB switch: an unrecognised file is left untouched and the player gets one line");
            Check(LargeAddressSwitch.Apply(exe, false, originals, note, known) == null && File.ReadAllBytes(exe).SequenceEqual(other),
                "4 GB switch: turning off an unrecognised file says nothing and changes nothing");

            File.WriteAllBytes(exe, off);
            File.SetAttributes(exe, FileAttributes.ReadOnly);
            try {
                log.Clear();
                line = LargeAddressSwitch.Apply(exe, true, originals, note, known);
                Check(line == LargeAddressSwitch.Failed(true) && File.ReadAllBytes(exe).SequenceEqual(off) && !line.Contains("\n") &&
                    Directory.GetFiles(game).Length == 1, "4 GB switch: a file that cannot be replaced stays runnable and the player gets one line");
            } finally { File.SetAttributes(exe, FileAttributes.Normal); }

            byte[] badHeader = (byte[])off.Clone(); BitConverter.GetBytes(0x150).CopyTo(badHeader, 0x3C);
            Check(!LargeAddressSwitch.HeaderMatches(badHeader), "4 GB switch: the flag byte must be the PE file header's Characteristics");

            UserSettings fresh = UserSettings.Load(Path.Combine(folder, "missing.ini"), GraphicsPreset.All[3], "fixture");
#if STANDARD_TERRAIN_DEFAULT
            Check(!fresh.LargeAddress, "4 GB switch: off by default until qualified");
#else
            Check(fresh.LargeAddress, "4 GB switch: on by default");
#endif
            string prefs = Path.Combine(folder, "prefs.ini");
            new UserSettings { PresetId = "4k", Display = "fixture", LargeAddress = false }.Save(prefs);
            Check(!UserSettings.Load(prefs, GraphicsPreset.All[3], "fixture").LargeAddress && File.ReadAllText(prefs).Contains("LargeAddress=0"),
                "4 GB switch: turning it off is remembered");
            new UserSettings { PresetId = "4k", Display = "fixture", LargeAddress = true }.Save(prefs);
            Check(UserSettings.Load(prefs, GraphicsPreset.All[3], "fixture").LargeAddress && File.ReadAllText(prefs).Contains("LargeAddress=1"),
                "4 GB switch: turning it on is remembered");
            File.WriteAllText(prefs, "Preset=4k\r\nDisplay=fixture\r\nLargeAddress=yes\r\n");
            Check(UserSettings.Load(prefs, GraphicsPreset.All[3], "fixture").LargeAddress == fresh.LargeAddress, "4 GB switch: an unreadable value keeps the default");
        }
    }
}
