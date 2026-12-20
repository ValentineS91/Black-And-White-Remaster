using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.IO;
using System.Linq;
using System.Text;

namespace ReturnToEden
{
    internal static partial class LauncherSelfTest
    {
        sealed class FixtureSelectors : IEnhancedSelectorStore
        {
            internal readonly Dictionary<string, SelectorValue> Values = new Dictionary<string, SelectorValue>();
            internal int Sets, Removes, Reads, FailSetOnCall, IgnoreSetOnCall, FailReadOnCall;
            internal bool FailAfterSet;
            public SelectorValue Read(string name)
            {
                WindowsEnhancedSelectorStore.Name(name); Reads++;
                if (Reads == FailReadOnCall) throw new IOException("fixture read failure");
                SelectorValue value; return Values.TryGetValue(name, out value) ? SelectorValue.Copy(value) : null;
            }
            public void Set(string name, SelectorValue value)
            {
                WindowsEnhancedSelectorStore.Name(name); Sets++;
                bool fail = Sets == FailSetOnCall;
                if (fail && !FailAfterSet) throw new IOException("fixture setter failure before mutation");
                if (Sets != IgnoreSetOnCall) Values[name] = SelectorValue.Copy(value);
                if (fail) throw new IOException("fixture setter failure after mutation");
            }
            public void Remove(string name)
            { WindowsEnhancedSelectorStore.Name(name); Removes++; Values.Remove(name); }
        }
        static SelectorValue Selector(uint kind, params byte[] bytes)
        { return new SelectorValue { Kind = kind, Bytes = bytes }; }
        static FixtureSelectors ExistingSelectors()
        {
            FixtureSelectors store = new FixtureSelectors();
            store.Values["HardwareTnL"] = Selector(4, 255, 255, 255, 255);
            store.Values["D3DeviceGuid"] = Selector(2, Encoding.Unicode.GetBytes("%fixture-original%\0"));
            return store;
        }
        static bool OriginalSelectors(FixtureSelectors store)
        {
            FixtureSelectors original = ExistingSelectors();
            return SelectorValue.Equal(store.Read("HardwareTnL"), original.Read("HardwareTnL")) &&
                SelectorValue.Equal(store.Read("D3DeviceGuid"), original.Read("D3DeviceGuid"));
        }
        static void SelectorThrows<T>(Action action, string label) where T : Exception
        {
            bool refused = false;
            try { action(); } catch (T) { refused = true; }
            Check(refused, label);
        }
        static void SelectorTests()
        {
            FixtureSelectors store = ExistingSelectors(); List<string> log = new List<string>();
            EnhancedSelectorLease lease = new EnhancedSelectorLease(store, log.Add);
            int invoked = 0;
            object token = new object();
            object result = lease.Start(() => {
                invoked++;
                Check(SelectorValue.Equal(store.Read("HardwareTnL"), Selector(4, 1, 0, 0, 0)) &&
                    SelectorValue.Equal(store.Read("D3DeviceGuid"), Selector(3, GameSession.EnhancedHardwareGuid())),
                    "selector lease verifies exact Enhanced bytes before invoking launch");
                return token;
            });
            Check(invoked == 1 && ReferenceEquals(result, token), "selector launch delegate invoked once and result preserved");
            Check(lease.Restore().Success && OriginalSelectors(store), "normal exit restores original DWORD bits and unexpanded REG_EXPAND_SZ bytes");
            int writes = store.Sets;
            Check(lease.Restore().Success && store.Sets == writes, "exit cleanup is idempotent without repeated writes");
            Check(log.All(s => !s.Contains("%fixture-original%") && !s.Contains("FF-FF")), "selector diagnostics omit captured value contents");
            SelectorThrows<InvalidOperationException>(() => lease.Start(() => true), "used selector session cannot launch again");

            foreach (uint kind in new uint[] { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }) {
                FixtureSelectors typed = new FixtureSelectors();
                byte[] payload = kind == 0 ? new byte[0] : new byte[] { 0, 255, 128, 1, 0, 0, 17, 254 };
                typed.Values["HardwareTnL"] = Selector(kind, payload);
                EnhancedSelectorLease typedLease = new EnhancedSelectorLease(typed, null);
                typedLease.Start(() => true);
                Check(typedLease.Restore().Success && SelectorValue.Equal(typed.Read("HardwareTnL"), Selector(kind, payload)) &&
                    typed.Read("D3DeviceGuid") == null, "raw selector kind/bytes and independently absent GUID restored kind=" + kind);
            }
            FixtureSelectors absent = new FixtureSelectors(); EnhancedSelectorLease missing = new EnhancedSelectorLease(absent, null);
            missing.Start(() => true);
            Check(missing.Restore().Success && absent.Values.Count == 0 && absent.Removes == 2, "two originally absent selector values are removed without deleting a registry subtree");

            foreach (bool after in new[] { false, true }) foreach (int failed in new[] { 1, 2 }) {
                FixtureSelectors partial = ExistingSelectors(); partial.FailSetOnCall = failed; partial.FailAfterSet = after;
                EnhancedSelectorLease partialLease = new EnhancedSelectorLease(partial, null);
                bool launched = false;
                SelectorThrows<IOException>(() => partialLease.Start(() => { launched = true; return true; }),
                    "selector partial setter failure surfaced at=" + failed + " after=" + after);
                Check(!launched && partialLease.Restore().Success && OriginalSelectors(partial),
                    "partial selector writes recover exact original state at=" + failed + " after=" + after);
            }
            FixtureSelectors failedStart = ExistingSelectors(); EnhancedSelectorLease startLease = new EnhancedSelectorLease(failedStart, null);
            SelectorThrows<Win32Exception>(() => startLease.Start<object>(() => { throw new Win32Exception(2); }), "process-start failure is preserved after successful selector recovery");
            Check(startLease.Restore().Success && OriginalSelectors(failedStart), "process-start failure restores both original selectors");

            FixtureSelectors captureFail = ExistingSelectors(); captureFail.FailReadOnCall = 2;
            SelectorThrows<IOException>(() => new EnhancedSelectorLease(captureFail, null), "second snapshot read failure refuses before either selector write");
            Check(captureFail.Sets == 0 && captureFail.Removes == 0, "incomplete two-selector snapshot leaves backend untouched");
            FixtureSelectors oversized = ExistingSelectors(); oversized.Values["HardwareTnL"] = Selector(3, new byte[65537]);
            SelectorThrows<InvalidDataException>(() => new EnhancedSelectorLease(oversized, null), "oversized selector snapshot refuses before writes");
            Check(oversized.Sets == 0, "bounded snapshot refusal has no writes");
            FixtureSelectors unknown = ExistingSelectors(); unknown.Values["D3DeviceGuid"] = Selector(777, 0);
            SelectorThrows<InvalidDataException>(() => new EnhancedSelectorLease(unknown, null), "unknown registry kind refuses before selector mutation");
            Check(unknown.Sets == 0, "unsupported selector kind refusal has no writes");

            FixtureSelectors beforeConflict = ExistingSelectors(); EnhancedSelectorLease beforeLease = new EnhancedSelectorLease(beforeConflict, null);
            beforeConflict.Values["HardwareTnL"] = Selector(4, 9, 0, 0, 0);
            SelectorThrows<IOException>(() => beforeLease.Start(() => true), "external change after capture refuses launch before overwriting it");
            Check(beforeConflict.Sets == 0 && beforeConflict.Read("HardwareTnL").Bytes[0] == 9, "pre-launch conflict is preserved");

            FixtureSelectors conflict = ExistingSelectors(); List<string> conflictLog = new List<string>();
            EnhancedSelectorLease conflictLease = new EnhancedSelectorLease(conflict, conflictLog.Add); conflictLease.Start(() => true);
            conflict.Values["D3DeviceGuid"] = Selector(4, GameSession.EnhancedHardwareGuid());
            SelectorRestoreResult conflicted = conflictLease.Restore();
            Check(!conflicted.Success && conflicted.Message.Contains("D3DeviceGuid") && conflict.Read("D3DeviceGuid").Kind == 4,
                "exit kind-only external conflict is preserved and reported");
            Check(conflict.Read("HardwareTnL").Bytes[0] == 255 && conflictLog.Any(s => s.Contains("restore-conflict-preserved")),
                "one external conflict does not prevent independent selector restoration or sanitized logging");
            conflict.Values["D3DeviceGuid"] = Selector(3, GameSession.EnhancedHardwareGuid()); int conflictWrites = conflict.Sets;
            Check(!conflictLease.Restore().Success && conflict.Sets == conflictWrites, "completed conflict decision is never retried against a later external value");

            FixtureSelectors deleted = ExistingSelectors(); EnhancedSelectorLease deleteLease = new EnhancedSelectorLease(deleted, null);
            deleteLease.Start(() => true); deleted.Values.Remove("HardwareTnL");
            Check(!deleteLease.Restore().Success && !deleted.Values.ContainsKey("HardwareTnL"), "external deletion remains absent rather than recreating original value");
            Check(deleted.Read("D3DeviceGuid").Kind == 2, "external deletion does not prevent independent GUID restoration");

            foreach (bool silent in new[] { false, true }) {
                FixtureSelectors recoveryFail = ExistingSelectors();
                if (silent) recoveryFail.IgnoreSetOnCall = 3; else recoveryFail.FailSetOnCall = 3;
                EnhancedSelectorLease recoveryLease = new EnhancedSelectorLease(recoveryFail, null); recoveryLease.Start(() => true);
                SelectorRestoreResult failedRestore = recoveryLease.Restore();
                Check(!failedRestore.Success && failedRestore.Message.Contains("HardwareTnL") && recoveryFail.Read("D3DeviceGuid").Kind == 2,
                    "restore write failure or failed readback reports failure while other selector recovers silent=" + silent);
            }
            FixtureSelectors loggingFail = ExistingSelectors(); EnhancedSelectorLease logLease = new EnhancedSelectorLease(loggingFail, s => { throw new IOException("fixture log failure"); });
            logLease.Start(() => true);
            Check(logLease.Restore().Success && OriginalSelectors(loggingFail), "diagnostic failure cannot interrupt selector recovery");
            SelectorThrows<InvalidDataException>(() => WindowsEnhancedSelectorStore.Name("ScreenW"), "selector backend refuses names outside its two-value boundary");
        }
    }
}
