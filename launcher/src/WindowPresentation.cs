using System;
using System.Diagnostics;
using System.Collections.Generic;
using System.Drawing;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;

namespace ReturnToEden
{
    internal static class WindowPresentation
    {
        [StructLayout(LayoutKind.Sequential)] struct Rect { public int Left, Top, Right, Bottom; }
        [StructLayout(LayoutKind.Sequential)] struct PointValue { public int X, Y; }
        [DllImport("kernel32.dll")] static extern void SetLastError(uint error);
        [DllImport("user32.dll", SetLastError = true)] static extern int GetWindowLong(IntPtr window, int index);
        [DllImport("user32.dll", SetLastError = true)] static extern int SetWindowLong(IntPtr window, int index, int value);
        [DllImport("user32.dll", SetLastError = true)] static extern bool GetWindowRect(IntPtr window, out Rect rect);
        [DllImport("user32.dll", SetLastError = true)] static extern bool GetClientRect(IntPtr window, out Rect rect);
        [DllImport("user32.dll", SetLastError = true)] static extern bool ClientToScreen(IntPtr window, ref PointValue point);
        [DllImport("user32.dll")] static extern bool IsIconic(IntPtr window);
        [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        static extern IntPtr SendMessageTimeoutW(IntPtr window, uint message, UIntPtr wParam, IntPtr lParam, uint flags, uint timeout, out UIntPtr result);
        [DllImport("user32.dll", SetLastError = true)] static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int width, int height, uint flags);
        [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern int GetClassName(IntPtr window, StringBuilder name, int capacity);
        [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
        [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr window, int command);
        delegate bool EnumWindowCallback(IntPtr window, IntPtr parameter);
        [DllImport("user32.dll")] static extern bool EnumWindows(EnumWindowCallback callback, IntPtr parameter);
        static readonly ConditionalWeakTable<Process, Diagnostics> Sessions = new ConditionalWeakTable<Process, Diagnostics>();
        static readonly Stopwatch PresentationClock = Stopwatch.StartNew();
        // Pure monotonic-clock policy; a matching HWND gets at most three sends.
        // A successful send finishes the current presentation episode. Later
        // actual presentation changes may rearm only the remaining HWND budget.
        sealed class OriginRefresh
        {
            internal IntPtr Window;
            internal long NotBefore;
            internal int Attempts;
            internal bool Complete, Paused, InFlight;
            internal void Observe(IntPtr window, long now)
            {
                if (window != Window) { Window = window; Attempts = 0; Complete = false; InFlight = false; NotBefore = now + 2000; }
                if (Paused) { Paused = false; Changed(now); }
            }
            internal void Changed(long now)
            { if (Attempts < 3) { Complete = false; NotBefore = now + 2000; } }
            internal void Pause() { Paused = true; }
            internal bool Ready(long now)
            { return Window != IntPtr.Zero && !Paused && !InFlight && !Complete && Attempts < 3 && now >= NotBefore; }
            internal bool Begin(long now)
            { if (!Ready(now)) return false; Attempts++; InFlight = true; return true; }
            internal void Finish(bool success, long now)
            { InFlight = false; Complete = success || Attempts >= 3; if (!Complete) NotBefore = now + 1000; }
        }
        sealed class Diagnostics
        {
#if REMASTER_ICON
            internal IntPtr IconWindow;
#endif
            internal readonly OriginRefresh Refresh = new OriginRefresh();
            readonly Dictionary<string, string> last = new Dictionary<string, string>();
            int records;
            internal bool Minimized;
            internal void Record(string phase, string message, Action<string> log)
            {
                if (log == null || records > 64) return;
                string previous;
                if (last.TryGetValue(phase, out previous) && previous == message) return;
                last[phase] = message;
                try {
                    if (records == 64) log("Presentation diagnostics capped for this session; polling continues.");
                    else log("Presentation " + phase + " " + message);
                } catch { /* Diagnostic failures must not discard the tracked child. */ }
                records++;
            }
        }
        static string Handle(IntPtr window) { return "0x" + window.ToInt64().ToString("X"); }
        static string ClassName(IntPtr window)
        {
            if (window == IntPtr.Zero) return "none";
            StringBuilder name = new StringBuilder(128);
            int length = GetClassName(window, name, name.Capacity);
            if (length == 0) return "unavailable(error=" + Marshal.GetLastWin32Error() + ")";
            string value = name.ToString();
            StringBuilder safe = new StringBuilder(value.Length);
            foreach (char c in value) safe.Append(Char.IsControl(c) ? '?' : c);
            return safe.ToString();
        }
        static string Snapshot(IntPtr window)
        {
            // The launcher runs PerMonitorV2-aware: these are device-pixel screen
            // coordinates, without converting through the game's SystemAware DPI.
            SetLastError(0); int style = GetWindowLong(window, -16);
            int styleError = style == 0 ? Marshal.GetLastWin32Error() : 0;
            Rect rect; bool rectResult = GetWindowRect(window, out rect);
            int rectError = rectResult ? 0 : Marshal.GetLastWin32Error();
            PointValue origin = new PointValue(); bool originResult = ClientToScreen(window, ref origin);
            int originError = originResult ? 0 : Marshal.GetLastWin32Error();
            return "style=0x" + unchecked((uint)style).ToString("X8") + " styleError=" + styleError +
                " windowRectPx=" + rect.Left + "," + rect.Top + "," + rect.Right + "," + rect.Bottom +
                " rectResult=" + rectResult + " rectError=" + rectError +
                " clientOriginPx=" + origin.X + "," + origin.Y + " originResult=" + originResult + " originError=" + originError;
        }

        static bool IsGameWindow(IntPtr window, int processId)
        {
            uint owner; GetWindowThreadProcessId(window, out owner);
            if (owner != (uint)processId) return false;
            StringBuilder name = new StringBuilder(128);
            GetClassName(window, name, name.Capacity);
            return name.ToString() == "LIONHEAD";
        }
        // Minimized geometry does not describe the restored client. A slow
        // probe or log call can also span a minimize or a handle change.
        static bool CanPresent(Process process, IntPtr window, Diagnostics diagnostics, Action<string> log)
        {
            if (process.HasExited || !IsGameWindow(window, process.Id)) return false;
            bool minimized = IsIconic(window);
            if (diagnostics.Minimized != minimized) {
                diagnostics.Minimized = minimized;
                diagnostics.Record("visibility", "pid=" + process.Id + " minimized=" + minimized, log);
                if (!minimized) {
                    if (process.HasExited || !IsGameWindow(window, process.Id)) return false;
                    minimized = IsIconic(window);
                }
            }
            if (!minimized) return true;
            diagnostics.Refresh.Pause();
            return false;
        }
        static bool IsWindowResponsive(IntPtr window)
        {
            UIntPtr probeResult;
            return SendMessageTimeoutW(window, 0u, UIntPtr.Zero, IntPtr.Zero,
                0x0002u | 0x0020u, 50u, out probeResult) != IntPtr.Zero;
        }
        static IntPtr PackOrigin(int x, int y)
        { return new IntPtr(unchecked(((y & 0xffff) << 16) | (x & 0xffff))); }
        static void RefreshOrigin(Process process, IntPtr window, Size target, Rectangle display,
            Diagnostics diagnostics, string selection, Action<string> log)
        {
            OriginRefresh refresh = diagnostics.Refresh;
            if (refresh.Window != window || !refresh.Ready(PresentationClock.ElapsedMilliseconds)) return;
            if (!IsGameWindow(window, process.Id)) return;
            if (IsIconic(window)) { refresh.Pause(); return; }
            SetLastError(0); int style = GetWindowLong(window, -16);
            int error = style == 0 ? Marshal.GetLastWin32Error() : 0;
            Rect outer, client; PointValue origin = new PointValue();
            if (error != 0 || !GetWindowRect(window, out outer) || !GetClientRect(window, out client) || !ClientToScreen(window, ref origin)) {
                diagnostics.Record("origin-refresh-read-failed", selection + " error=" + (error != 0 ? error : Marshal.GetLastWin32Error()), log); return;
            }
            int desired = (style & ~0x00cf0000) | unchecked((int)0x80000000);
            if (style != desired || (style & 0x10000000) == 0 || outer.Left != display.Left || outer.Top != display.Top ||
                outer.Right - outer.Left != target.Width || outer.Bottom - outer.Top != target.Height ||
                client.Right - client.Left != target.Width || client.Bottom - client.Top != target.Height ||
                origin.X != display.Left || origin.Y != display.Top) {
                diagnostics.Record("origin-refresh-wait", selection + " geometryNotSettled=True " + Snapshot(window), log); return;
            }
            // Fresh native boundary immediately before sending. Never use an
            // iconic origin or another process/class, even after a prior match.
            if (process.HasExited || !IsGameWindow(window, process.Id)) return;
            if (IsIconic(window)) { refresh.Pause(); return; }
            if (!refresh.Begin(PresentationClock.ElapsedMilliseconds)) return;
            diagnostics.Record("origin-refresh-before", selection + " attempt=" + refresh.Attempts + " message=WM_MOVE3 originPx=" + origin.X + "," + origin.Y, log);
            // Registered WndProc 7DBF30 -> WM_MOVE dispatcher 7DBFE7 ->
            // LHScreenSetMSOffset 7DE820 recomputes ClientToScreen, ignoring
            // lParam.
            if (!CanPresent(process, window, diagnostics, log)) {
                refresh.Finish(false, PresentationClock.ElapsedMilliseconds);
                return;
            }
            SetLastError(0); UIntPtr messageResult;
            IntPtr sent = SendMessageTimeoutW(window, 3, UIntPtr.Zero, PackOrigin(origin.X, origin.Y),
                0x0002 | 0x0020, 500, out messageResult); // ABORTIFHUNG | ERRORONEXIT
            error = sent == IntPtr.Zero ? Marshal.GetLastWin32Error() : 0;
            bool success = sent != IntPtr.Zero;
            refresh.Finish(success, PresentationClock.ElapsedMilliseconds);
            diagnostics.Record("origin-refresh-after", selection + " attempt=" + refresh.Attempts + " success=" + success +
                " error=" + error + " messageResult=" + messageResult.ToUInt64() + " retryPending=" + !refresh.Complete +
                " " + Snapshot(window), log);
        }

        // The legacy game reapplies its bordered style after renderer creation.
        // Apply presentation only to the tracked child's LIONHEAD window. Keep
        // the renderer resolution independent of the scaled borderless client.
        internal static Size PresentationSize(GraphicsPreset preset, Rectangle display, bool scale)
        {
            return scale && preset.Id != "4k" ? display.Size : new Size(preset.Width, preset.Height);
        }

#if REMASTER_ICON
        // The launcher stays alive for the full session. Keep the icon handle alive
        // too. Change only the confirmed game window, never the original executable.
        static Icon remasterIcon;
        static void SetGameIcon(IntPtr window, Diagnostics diagnostics, Action<string> log)
        {
            if (diagnostics.IconWindow == window) return;
            diagnostics.IconWindow = window;
            try {
                if (remasterIcon == null)
                    remasterIcon = Icon.ExtractAssociatedIcon(System.Reflection.Assembly.GetExecutingAssembly().Location);
                if (remasterIcon == null) return;
                UIntPtr previous;
                // WM_SETICON / ICON_BIG. Let Windows derive the small title icon.
                bool sent = SendMessageTimeoutW(window, 0x80, new UIntPtr(1), remasterIcon.Handle,
                    2u | 0x20u, 100, out previous) != IntPtr.Zero;
                diagnostics.Record("icon", "window=" + Handle(window) + " sent=" + sent, log);
            } catch (Exception error) { diagnostics.Record("icon", error.GetType().Name, log); }
        }
#endif
        internal static void Apply(Process process, GraphicsPreset preset, Rectangle display, Action<string> log, bool fullscreenScale = false)
        {
            if (process.HasExited) return;
            process.Refresh();
            Diagnostics diagnostics = Sessions.GetValue(process, p => new Diagnostics());
            IntPtr main = process.MainWindowHandle, window = main;
            string mainClass = ClassName(main); bool fallback = window == IntPtr.Zero || !IsGameWindow(window, process.Id);
            if (fallback) {
                window = IntPtr.Zero;
                EnumWindows((candidate, parameter) => {
                    if (!IsGameWindow(candidate, process.Id)) return true;
                    window = candidate; return false;
                }, IntPtr.Zero);
            }
            string selection = "pid=" + process.Id + " main=" + Handle(main) + " mainClass=" + mainClass +
                " selected=" + Handle(window) + " selectedClass=" + ClassName(window) + " fallback=" + fallback;
            diagnostics.Record("selection", selection, log);
            if (window == IntPtr.Zero || !CanPresent(process, window, diagnostics, log)) return;
#if REMASTER_ICON
            SetGameIcon(window, diagnostics, log);
#endif
            SetLastError(0); int style = GetWindowLong(window, -16);
            int readError = style == 0 ? Marshal.GetLastWin32Error() : 0;
            if (readError != 0) { diagnostics.Record("read-failed", selection + " styleError=" + readError, log); return; }
            if ((style & 0x10000000) == 0) {
                if (!IsWindowResponsive(window)) { diagnostics.Record("window-busy", selection + " phase=show", log); return; }
                diagnostics.Record("show-before", selection + " " + Snapshot(window), log);
                if (!CanPresent(process, window, diagnostics, log)) return;
                bool wasVisible = ShowWindow(window, 4); // SHOWNOACTIVATE; return value is prior visibility, not success.
                diagnostics.Record("show-after", selection + " previousVisible=" + wasVisible + " " + Snapshot(window), log);
            }
            if (preset.Id != "4k" && !fullscreenScale) { diagnostics.Record("steady", selection + " preset=" + preset.Id + " " + Snapshot(window), log); return; }
            Size target = PresentationSize(preset, display, fullscreenScale);
            // ShowWindow may change visibility and other style bits. Use a fresh
            // owned-window observation before deriving the 4K borderless style.
            if (!CanPresent(process, window, diagnostics, log)) return;
            SetLastError(0); style = GetWindowLong(window, -16);
            readError = style == 0 ? Marshal.GetLastWin32Error() : 0;
            if (readError != 0) { diagnostics.Record("read-failed", selection + " styleError=" + readError, log); return; }
            if ((style & 0x10000000) == 0) { diagnostics.Record("show-incomplete", selection + " styleStillHidden=True", log); return; }
            diagnostics.Refresh.Observe(window, PresentationClock.ElapsedMilliseconds);
            int desired = (style & ~0x00cf0000) | unchecked((int)0x80000000);
            Rect rect;
            if (!GetWindowRect(window, out rect)) {
                diagnostics.Record("read-failed", selection + " rectError=" + Marshal.GetLastWin32Error(), log); return;
            }
            if (style == desired && rect.Left == display.Left && rect.Top == display.Top &&
                rect.Right - rect.Left == target.Width && rect.Bottom - rect.Top == target.Height) {
                diagnostics.Record("steady", selection + " preset=" + preset.Id + " scaled=" + fullscreenScale + " " + Snapshot(window), log);
                RefreshOrigin(process, window, target, display, diagnostics, selection, log); return;
            }
            if (!IsWindowResponsive(window)) { diagnostics.Record("window-busy", selection + " phase=style", log); return; }
            diagnostics.Record("change-before", selection + " desiredStyle=0x" + unchecked((uint)desired).ToString("X8") +
                " desiredRectPx=" + display.Left + "," + display.Top + "," + target.Width + "," + target.Height + " " + Snapshot(window), log);
            int previousStyle = style, styleError = 0; bool styleCalled = style != desired;
            if (!CanPresent(process, window, diagnostics, log)) return;
            if (styleCalled) { SetLastError(0); previousStyle = SetWindowLong(window, -16, desired); styleError = previousStyle == 0 ? Marshal.GetLastWin32Error() : 0; }
            if (styleCalled && !CanPresent(process, window, diagnostics, log)) return;
            bool positionResult = SetWindowPos(window, IntPtr.Zero, display.Left, display.Top, target.Width, target.Height,
                0x0004 | 0x0010 | 0x0020 | (fullscreenScale && preset.Id != "4k" ? 0x0400u : 0u)); // NOSENDCHANGING avoids a clamp to the render size
            int positionError = positionResult ? 0 : Marshal.GetLastWin32Error();
            if (!IsIconic(window) && IsGameWindow(window, process.Id) && ((styleCalled && styleError == 0) || positionResult))
                diagnostics.Refresh.Changed(PresentationClock.ElapsedMilliseconds);
            diagnostics.Record("change-after", selection + " styleCalled=" + styleCalled + " previousStyle=0x" +
                unchecked((uint)previousStyle).ToString("X8") + " styleError=" + styleError + " positionResult=" + positionResult +
                " positionError=" + positionError + " " + Snapshot(window), log);
        }
    }
}
