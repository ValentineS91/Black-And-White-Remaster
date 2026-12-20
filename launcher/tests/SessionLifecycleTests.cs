using System;
using System.Collections.Generic;
using System.IO;

namespace ReturnToEden
{
    internal static partial class LauncherSelfTest
    {
        static void SessionLifecycleTests()
        {
            Check(!GameSessionLifecycle.RunningOrUnknown(() => false, null) && GameSessionLifecycle.RunningOrUnknown(() => true, null),
                "process-state guard distinguishes confirmed closed and running observations");
            Check(GameSessionLifecycle.FailureLabel("presentation", new System.ComponentModel.Win32Exception(5, "private path")) ==
                "Session state observation failed: Win32Exception phase=presentation native=5", "native diagnostics omit exception text");
            Check(GameSessionLifecycle.FailureLabel("process-list", new IOException("private path")) ==
                "Session state observation failed: IOException phase=process-list", "managed diagnostics omit exception text");
            int reported = 0;
            Check(GameSessionLifecycle.RunningOrUnknown(() => { throw new IOException("fixture probe failure"); }, e => reported++) && reported == 1,
                "failed global process observation remains fail-closed and reports the error");
            Check(GameSessionLifecycle.RunningOrUnknown(() => { throw new IOException(); }, e => { throw new Exception(); }),
                "diagnostic failure cannot turn unknown process state into a launch or close permission");
            List<string> order = new List<string>();
            int? code = GameSessionLifecycle.FinishExited(() => order.Add("restore"), () => { order.Add("exit"); return 0; }, () => order.Add("release"), null);
            Check(code == 0 && String.Join(",", order) == "restore,exit,release", "confirmed exit restores selectors before metadata and releases exactly once");
            order.Clear(); reported = 0;
            code = GameSessionLifecycle.FinishExited(() => order.Add("restore"), () => { throw new IOException("fixture exit metadata"); }, () => order.Add("release"), e => reported++);
            Check(!code.HasValue && reported == 1 && String.Join(",", order) == "restore,release",
                "unreadable exit metadata cannot suppress selector cleanup or retain a confirmed-dead session");
            order.Clear(); reported = 0;
            code = GameSessionLifecycle.FinishExited(() => { throw new IOException("fixture cleanup callback"); }, () => { order.Add("exit"); return 0; }, () => order.Add("release"), e => reported++);
            Check(!code.HasValue && reported == 1 && String.Join(",", order) == "release", "unexpected cleanup callback failure is reported and confirmed-exited handle releases");
            reported = 0;
            code = GameSessionLifecycle.FinishExited(() => { }, () => 7, () => { throw new IOException("fixture dispose failure"); }, e => reported++);
            Check(code == 7 && reported == 1, "handle-disposal diagnostic preserves known exit result");
            bool released = false;
            code = GameSessionLifecycle.FinishExited(() => { }, () => { throw new IOException(); }, () => released = true, e => { throw new Exception(); });
            Check(!code.HasValue && released, "reporter failure cannot retain a confirmed-exited session");
        }
    }
}
