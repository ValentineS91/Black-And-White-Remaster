using System;

namespace ReturnToEden
{
    // Pure lifecycle policy; fixtures inject failures without observing processes.
    internal static class GameSessionLifecycle
    {
        internal static string FailureLabel(string phase, Exception error)
        {
            var native = error as System.ComponentModel.Win32Exception;
            return "Session state observation failed: " + error.GetType().Name + " phase=" + phase +
                (native == null ? "" : " native=" + native.NativeErrorCode.ToString(System.Globalization.CultureInfo.InvariantCulture));
        }
        static void Report(Action<Exception> report, Exception error)
        { try { if (report != null) report(error); } catch { } }
        internal static bool RunningOrUnknown(Func<bool> probe, Action<Exception> report)
        {
            try { return probe(); }
            catch (Exception error) { Report(report, error); return true; }
        }
        // Caller has already confirmed HasExited. Exit metadata is optional;
        // selector cleanup precedes it, and an exited handle must always release.
        internal static int? FinishExited(Action restore, Func<int> exitCode, Action release, Action<Exception> report)
        {
            try { restore(); return exitCode(); }
            catch (Exception error) { Report(report, error); return null; }
            finally { try { release(); } catch (Exception error) { Report(report, error); } }
        }
    }
}
