using System;
using System.IO;
using System.Security.Cryptography;

namespace ReturnToEden
{
    // Large address space (4 GB) switch, 18 Dec 2026 (user: "Is it possible to have it as an opt-out in the launcher?").
    // The game is a 32-bit program limited to 2 GB of memory unless its PE file header carries
    // IMAGE_FILE_LARGE_ADDRESS_AWARE. The switch sets or clears that one flag in the player's own runblack.exe:
    // the byte at file offset 0x156 (the file header's Characteristics) becomes 0x2F (on) or 0x0F (off).
    // It acts only when the whole file hashes to the known original or the known patched value, so any other
    // runblack.exe is never touched. The new file is written beside the old one, its hash checked, and then
    // swapped in with File.Replace (one rename, never a write into the existing file, so a hard-linked copy
    // elsewhere is not changed). Clearing the flag gives back the original byte for byte; a copy of the
    // original is also kept in the launcher's own folder the first time the flag is set.
    // A failure leaves the current file in place and returns one plain line for the player; the game still runs.
    internal static class LargeAddressSwitch
    {
        internal const long FlagOffset = 0x156;
        internal const byte FlagOff = 0x0F, FlagOn = 0x2F;
        internal const string OriginalSha256 = "fd5ab54f7a885422130b27296dc5de9ad221447e1025014e4f6b5f69bc241d29";
        internal const string PatchedSha256 = "7edd55ba0cb44564104656252fbacdcfbd44a38f0d51799f782d93a131755a66";
        internal const long MaxSize = 64L * 1024 * 1024;
        internal enum State { Off, On, Unknown }

        internal static string Hash(byte[] bytes)
        {
            using (SHA256 sha = SHA256.Create()) return BitConverter.ToString(sha.ComputeHash(bytes)).Replace("-", "").ToLowerInvariant();
        }
        // The two accepted files. Production uses runblack.exe 1.42 (Runblack); the self test uses a fixture pair.
        internal sealed class Known
        {
            internal readonly string Off, On;
            internal Known(string off, string on) { Off = off; On = on; }
        }
        internal static readonly Known Runblack = new Known(OriginalSha256, PatchedSha256);
        internal static State Classify(byte[] bytes, Known known = null)
        {
            known = known ?? Runblack;
            if (bytes == null || bytes.Length <= FlagOffset) return State.Unknown;
            string digest = Hash(bytes);
            if (digest == known.Off && bytes[FlagOffset] == FlagOff) return State.Off;
            if (digest == known.On && bytes[FlagOffset] == FlagOn) return State.On;
            return State.Unknown;
        }
        // The flag byte must be the PE file header's Characteristics: e_lfanew + 4 (signature) + 18.
        internal static bool HeaderMatches(byte[] bytes)
        {
            if (bytes.Length < 0x200 || bytes[0] != (byte)'M' || bytes[1] != (byte)'Z') return false;
            int lfanew = BitConverter.ToInt32(bytes, 0x3C);
            if (lfanew <= 0 || lfanew + 24 > bytes.Length) return false;
            if (bytes[lfanew] != (byte)'P' || bytes[lfanew + 1] != (byte)'E' || bytes[lfanew + 2] != 0 || bytes[lfanew + 3] != 0) return false;
            return lfanew + 4 + 18 == FlagOffset;
        }
        internal static State Inspect(string exe, Known known = null)
        {
            LauncherPaths.RejectLink(exe);
            FileInfo info = new FileInfo(exe);
            if (!info.Exists || info.Length > MaxSize) return State.Unknown;
            return Classify(File.ReadAllBytes(exe), known);
        }

        // Makes runblack.exe match the wanted state. Returns null when it already matches or was switched, or
        // one line for the player when it could not be switched (the file is then unchanged and still runnable).
        internal static string Apply(string exe, bool want, string originalsFolder, Action<string> log, Known known = null)
        {
            known = known ?? Runblack;
            string temporary = null;
            try {
                LauncherPaths.RejectLink(exe);
                FileInfo info = new FileInfo(exe);
                if (!info.Exists || info.Length > MaxSize) return want ? Unavailable : null;
                byte[] bytes = File.ReadAllBytes(exe);
                State now = Classify(bytes, known);
                if (now == State.Unknown) {
                    log("4 GB switch: runblack.exe is not a recognised version (sha256 " + Hash(bytes) + "); left unchanged.");
                    return want ? Unavailable : null;
                }
                if ((now == State.On) == want) return null;
                if (!HeaderMatches(bytes)) { log("4 GB switch: unexpected PE header; left unchanged."); return Failed(want); }
                if (now == State.Off && originalsFolder != null) KeepOriginal(bytes, originalsFolder, log, known);
                bytes[FlagOffset] = want ? FlagOn : FlagOff;
                string expected = want ? known.On : known.Off;
                if (Hash(bytes) != expected) { log("4 GB switch: the changed file did not give the expected hash; left unchanged."); return Failed(want); }
                temporary = exe + "." + Guid.NewGuid().ToString("N") + ".4gb";
                using (FileStream output = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None, 1 << 16, FileOptions.WriteThrough))
                    output.Write(bytes, 0, bytes.Length);
                if (Hash(File.ReadAllBytes(temporary)) != expected) { log("4 GB switch: the written file did not read back correctly; left unchanged."); return Failed(want); }
                File.Replace(temporary, exe, null);
                temporary = null;
                State after = Inspect(exe, known);
                if ((after == State.On) != want || after == State.Unknown) { log("4 GB switch: runblack.exe did not read back as expected after the swap."); return Failed(want); }
                log("4 GB switch: runblack.exe now " + (want ? "has" : "does not have") + " the large address space (sha256 " + expected + ").");
                return null;
            } catch (Exception error) {
                log("4 GB switch failed: " + error.GetType().Name + "; runblack.exe left as it was.");
                return Failed(want);
            } finally {
                if (temporary != null) try { if (File.Exists(temporary)) File.Delete(temporary); } catch { /* best effort */ }
            }
        }
        internal const string Unavailable = "4 GB mode is unavailable for this copy of the game. It starts with the standard 2 GB.";
        internal static string Failed(bool want)
        {
            return want ? "4 GB mode could not be turned on. The game starts with the standard 2 GB."
                        : "4 GB mode could not be turned off. The game starts with 4 GB.";
        }
        static void KeepOriginal(byte[] original, string folder, Action<string> log, Known known)
        {
            try {
                Directory.CreateDirectory(folder);
                string copy = LauncherPaths.Child(folder, "runblack-" + known.Off.Substring(0, 12) + ".exe.original");
                if (File.Exists(copy) && Classify(File.ReadAllBytes(copy), known) == State.Off) return;
                AtomicBytes(copy, original);
                log("4 GB switch: kept a copy of the original runblack.exe in the launcher's folder.");
            } catch (Exception error) {
                // The flag can always be cleared again to give back the original, so a missing copy is not fatal.
                log("4 GB switch: could not keep a copy of the original (" + error.GetType().Name + ").");
            }
        }
        static void AtomicBytes(string path, byte[] bytes)
        {
            string temporary = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try {
                File.WriteAllBytes(temporary, bytes);
                if (File.Exists(path)) File.Replace(temporary, path, null); else File.Move(temporary, path);
            } finally { if (File.Exists(temporary)) File.Delete(temporary); }
        }
    }
}
