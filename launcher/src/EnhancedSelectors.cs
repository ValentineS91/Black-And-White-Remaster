using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using Microsoft.Win32;
using Microsoft.Win32.SafeHandles;

namespace ReturnToEden
{
    // Null means absent. Raw bytes avoid expansion/coercion of an existing value.
    internal sealed class SelectorValue
    {
        internal uint Kind;
        internal byte[] Bytes;
        internal static SelectorValue Copy(SelectorValue value)
        { return value == null ? null : new SelectorValue { Kind = value.Kind, Bytes = (byte[])value.Bytes.Clone() }; }
        internal static bool Equal(SelectorValue a, SelectorValue b)
        { return a == null || b == null ? a == b : a.Kind == b.Kind && a.Bytes.SequenceEqual(b.Bytes); }
        internal static void Validate(SelectorValue value)
        { if (value != null && (value.Kind > 11 || value.Bytes == null || value.Bytes.Length > 65536)) throw new InvalidDataException("A hardware selector cannot be preserved safely."); }
    }
    internal interface IEnhancedSelectorStore
    {
        SelectorValue Read(string name);
        void Set(string name, SelectorValue value);
        void Remove(string name);
    }
    // Only production Play constructs this backend. Fixtures inject memory stores.
    internal sealed class WindowsEnhancedSelectorStore : IEnhancedSelectorStore
    {
        [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
        static extern int RegQueryValueExW(SafeRegistryHandle key, string name, IntPtr reserved, out uint type, byte[] data, ref uint length);
        [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
        static extern int RegSetValueExW(SafeRegistryHandle key, string name, int reserved, uint type, byte[] data, uint length);
        internal static void Name(string name)
        { if (name != "HardwareTnL" && name != "D3DeviceGuid") throw new InvalidDataException("Unexpected hardware selector name."); }
        public SelectorValue Read(string name)
        {
            Name(name);
            using (RegistryKey user = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry32))
            using (RegistryKey key = user.OpenSubKey(GameSession.SetupKey, false)) {
                if (key == null) return null;
                uint kind, length = 0;
                int result = RegQueryValueExW(key.Handle, name, IntPtr.Zero, out kind, null, ref length);
                if (result == 2) return null;
                if (result != 0 || length > 65536) throw new IOException("A hardware selector could not be captured safely.");
                uint actualKind, actualLength = length; byte[] bytes = new byte[length];
                result = RegQueryValueExW(key.Handle, name, IntPtr.Zero, out actualKind, bytes, ref actualLength);
                if (result != 0 || actualKind != kind || actualLength != length) throw new IOException("A hardware selector changed during capture.");
                return new SelectorValue { Kind = kind, Bytes = bytes };
            }
        }
        public void Set(string name, SelectorValue value)
        {
            Name(name); SelectorValue.Validate(value);
            if (value == null) throw new ArgumentNullException("value");
            using (RegistryKey user = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry32))
            using (RegistryKey key = user.CreateSubKey(GameSession.SetupKey)) {
                if (RegSetValueExW(key.Handle, name, 0, value.Kind, value.Bytes, (uint)value.Bytes.Length) != 0)
                    throw new IOException("A hardware selector could not be written.");
            }
        }
        public void Remove(string name)
        {
            Name(name);
            using (RegistryKey user = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry32))
            using (RegistryKey key = user.OpenSubKey(GameSession.SetupKey, true))
                if (key != null) key.DeleteValue(name, false);
        }
    }
    internal sealed class SelectorRestoreResult
    {
        internal bool Success;
        internal string Message;
    }
    // In-memory lease only: normal exit/start failure, not power-loss recovery.
    internal sealed class EnhancedSelectorLease
    {
        static readonly string[] Names = { "HardwareTnL", "D3DeviceGuid" };
        readonly IEnhancedSelectorStore store;
        readonly Action<string> log;
        readonly SelectorValue[] original = new SelectorValue[2];
        readonly SelectorValue[] installed = {
            new SelectorValue { Kind = (uint)RegistryValueKind.DWord, Bytes = BitConverter.GetBytes(1) },
            new SelectorValue { Kind = (uint)RegistryValueKind.Binary, Bytes = GameSession.EnhancedHardwareGuid() }
        };
        readonly bool[] attempted = new bool[2];
        bool started;
        SelectorRestoreResult restored;
        internal EnhancedSelectorLease(IEnhancedSelectorStore store, Action<string> log)
        {
            if (store == null) throw new ArgumentNullException("store");
            this.store = store; this.log = log;
            // Complete both bounded snapshots before the first mutation.
            for (int i = 0; i < Names.Length; i++) {
                SelectorValue value = store.Read(Names[i]); SelectorValue.Validate(value);
                original[i] = SelectorValue.Copy(value);
            }
        }
        void Notice(string name, string reason, Exception error = null)
        {
            try { if (log != null) log("Enhanced selector " + name + " " + reason +
                (error == null ? "" : " exception=" + error.GetType().Name + " hresult=" + error.HResult.ToString("X8")) + "."); }
            catch { /* Diagnostics never change recovery behavior. */ }
        }
        internal T Start<T>(Func<T> start)
        {
            if (started || restored != null) throw new InvalidOperationException("The hardware selector session has already been used.");
            if (start == null) throw new ArgumentNullException("start");
            started = true;
            try {
                for (int i = 0; i < Names.Length; i++) {
                    if (!SelectorValue.Equal(store.Read(Names[i]), original[i]))
                        throw new IOException("A hardware selector changed before launch. Try again after other graphics tools have closed.");
                    attempted[i] = true; // A failing setter may have performed its write.
                    store.Set(Names[i], SelectorValue.Copy(installed[i]));
                    if (!SelectorValue.Equal(store.Read(Names[i]), installed[i]))
                        throw new IOException("The Enhanced hardware selection did not verify.");
                }
                return start();
            } catch (Exception error) {
                SelectorRestoreResult result = Restore();
                if (!result.Success) throw new IOException(result.Message, error);
                throw;
            }
        }
        internal SelectorRestoreResult Restore()
        {
            if (restored != null) return restored; // Never retry a conflict later.
            List<string> failures = new List<string>();
            for (int i = 0; i < Names.Length; i++) {
                if (!attempted[i]) continue;
                try {
                    SelectorValue current = store.Read(Names[i]);
                    if (SelectorValue.Equal(current, original[i])) { Notice(Names[i], "already-original"); continue; }
                    if (!SelectorValue.Equal(current, installed[i])) {
                        failures.Add(Names[i]); Notice(Names[i], "restore-conflict-preserved"); continue;
                    }
                    if (original[i] == null) store.Remove(Names[i]);
                    else store.Set(Names[i], SelectorValue.Copy(original[i]));
                    if (!SelectorValue.Equal(store.Read(Names[i]), original[i]))
                        throw new IOException("Hardware selector restoration did not verify.");
                    Notice(Names[i], "restored");
                } catch (Exception error) {
                    failures.Add(Names[i]); Notice(Names[i], "restore-failed", error);
                }
            }
            restored = new SelectorRestoreResult { Success = failures.Count == 0,
                Message = failures.Count == 0 ? "" : "Hardware selection cleanup needs attention (" +
                    String.Join(", ", failures) + "). Any detected external changes were preserved. See the launcher log before playing Classic." };
            return restored;
        }
    }
}
