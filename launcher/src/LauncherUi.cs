using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace ReturnToEden
{
    internal static class Theme
    {
        internal static int Alignment { get; private set; }
        internal static Color Ink { get; private set; }
        internal static Color Surface { get; private set; }
        internal static Color Cream { get; private set; }
        internal static Color Muted { get; private set; }
        internal static Color Accent { get; private set; }
        internal static Color Green { get { return Accent; } }
        internal static Color AccentFg { get; private set; }
        internal static Color AccentHover { get; private set; }
        internal static Color SecondaryBg { get; private set; }
        internal static Color SecondaryFg { get; private set; }
        internal static Color SecondaryHover { get; private set; }
        internal static Color SecondaryBorder { get; private set; }
        internal static Color InputBg { get; private set; }
        internal static Color InputFg { get; private set; }
        internal static Color Highlight { get; private set; }
        internal static Color Amber { get; private set; }

        static Theme()
        {
            SetAlignment(0);
        }

        static Color Lerp(Color a, Color b, double t)
        {
            t = Math.Max(0.0, Math.Min(1.0, t));
            return Color.FromArgb(
                (int)Math.Round(a.R + (b.R - a.R) * t),
                (int)Math.Round(a.G + (b.G - a.G) * t),
                (int)Math.Round(a.B + (b.B - a.B) * t));
        }

        static double LinearChannel(int c)
        {
            double s = c / 255.0;
            return s <= 0.03928 ? s / 12.92 : Math.Pow((s + 0.055) / 1.055, 2.4);
        }

        internal static double RelativeLuminance(Color c)
        {
            return 0.2126 * LinearChannel(c.R) + 0.7152 * LinearChannel(c.G) + 0.0722 * LinearChannel(c.B);
        }

        internal static double ContrastRatio(Color a, Color b)
        {
            double l1 = RelativeLuminance(a);
            double l2 = RelativeLuminance(b);
            return (Math.Max(l1, l2) + 0.05) / (Math.Min(l1, l2) + 0.05);
        }

        internal static string AlignmentName(int value)
        {
            if (value <= -60) return "Evil";
            if (value <= -15) return "Dark";
            if (value < 15) return "Neutral";
            if (value < 60) return "Light";
            return "Good";
        }

        internal static void SetAlignment(int value)
        {
            value = Math.Max(-100, Math.Min(100, value));
            Alignment = value;

            // Neutral (0): crisp monochrome Black & White
            Color nInk = Color.FromArgb(17, 17, 17);
            Color nSurf = Color.FromArgb(30, 30, 30);
            Color nText = Color.FromArgb(245, 245, 245);
            Color nMuted = Color.FromArgb(168, 168, 168);
            Color nAcc = Color.FromArgb(242, 242, 242);
            Color nAccH = Color.FromArgb(216, 216, 216);
            Color nSecBg = Color.FromArgb(36, 36, 36);
            Color nSecH = Color.FromArgb(56, 56, 56);
            Color nSecBd = Color.FromArgb(88, 88, 88);
            Color nHi = Color.FromArgb(228, 228, 228);
            Color nAmb = Color.FromArgb(255, 204, 102);
            Color nInBg = Color.FromArgb(242, 242, 242);
            Color nInFg = Color.FromArgb(17, 17, 17);

            if (value <= 0) {
                double t = -value / 100.0;
                // Evil (-100): charred volcanic obsidian, molten crimson & ember
                Ink = Lerp(nInk, Color.FromArgb(22, 8, 9), t);
                Surface = Lerp(nSurf, Color.FromArgb(40, 14, 17), t);
                Cream = Lerp(nText, Color.FromArgb(250, 234, 230), t);
                Muted = Lerp(nMuted, Color.FromArgb(204, 140, 134), t);
                Accent = Lerp(nAcc, Color.FromArgb(196, 36, 36), t);
                AccentHover = Lerp(nAccH, Color.FromArgb(222, 52, 52), t);
                AccentFg = RelativeLuminance(Accent) >= 0.24 ? Color.FromArgb(17, 17, 17) : Color.FromArgb(255, 248, 248);
                SecondaryBg = Lerp(nSecBg, Color.FromArgb(52, 18, 21), t);
                SecondaryHover = Lerp(nSecH, Color.FromArgb(74, 26, 30), t);
                SecondaryFg = Lerp(nText, Color.FromArgb(250, 234, 230), t);
                SecondaryBorder = Lerp(nSecBd, Color.FromArgb(126, 40, 44), t);
                Highlight = Lerp(nHi, Color.FromArgb(255, 118, 98), t);
                Amber = Lerp(nAmb, Color.FromArgb(255, 184, 77), t);
                InputBg = Lerp(nInBg, Color.FromArgb(248, 236, 234), t);
                InputFg = Lerp(nInFg, Color.FromArgb(24, 8, 9), t);
            } else {
                double t = value / 100.0;
                // Good (+100): luminous alabaster white, celestial azure & gold.
                // Split cleanly at t=0.5 so backgrounds never linger in low-contrast mid-grey.
                if (t < 0.5) {
                    double u = t / 0.5;
                    Ink = Lerp(nInk, Color.FromArgb(18, 36, 62), u);
                    Surface = Lerp(nSurf, Color.FromArgb(28, 52, 86), u);
                    Cream = Lerp(nText, Color.FromArgb(244, 249, 255), u);
                    Muted = Lerp(nMuted, Color.FromArgb(158, 194, 232), u);
                    Accent = Lerp(nAcc, Color.FromArgb(90, 162, 242), u);
                    AccentHover = Lerp(nAccH, Color.FromArgb(116, 180, 250), u);
                    AccentFg = RelativeLuminance(Accent) >= 0.24 ? Color.FromArgb(14, 24, 38) : Color.FromArgb(255, 255, 255);
                    SecondaryBg = Lerp(nSecBg, Color.FromArgb(30, 56, 92), u);
                    SecondaryHover = Lerp(nSecH, Color.FromArgb(44, 76, 120), u);
                    SecondaryFg = Lerp(nText, Color.FromArgb(244, 249, 255), u);
                    SecondaryBorder = Lerp(nSecBd, Color.FromArgb(84, 132, 186), u);
                    Highlight = Lerp(nHi, Color.FromArgb(245, 214, 122), u);
                    Amber = Lerp(nAmb, Color.FromArgb(255, 212, 118), u);
                    InputBg = Lerp(nInBg, Color.FromArgb(248, 252, 255), u);
                    InputFg = Lerp(nInFg, Color.FromArgb(16, 30, 48), u);
                } else {
                    double u = (t - 0.5) / 0.5;
                    Ink = Lerp(Color.FromArgb(224, 235, 248), Color.FromArgb(242, 246, 251), u);
                    Surface = Lerp(Color.FromArgb(244, 249, 255), Color.FromArgb(255, 255, 255), u);
                    Cream = Color.FromArgb(16, 30, 48);
                    Muted = Lerp(Color.FromArgb(62, 82, 108), Color.FromArgb(74, 94, 120), u);
                    Accent = Lerp(Color.FromArgb(32, 108, 206), Color.FromArgb(24, 102, 204), u);
                    AccentHover = Lerp(Color.FromArgb(48, 126, 226), Color.FromArgb(40, 120, 224), u);
                    AccentFg = Color.FromArgb(255, 255, 255);
                    SecondaryBg = Lerp(Color.FromArgb(206, 222, 242), Color.FromArgb(224, 234, 247), u);
                    SecondaryHover = Lerp(Color.FromArgb(188, 208, 235), Color.FromArgb(206, 222, 242), u);
                    SecondaryFg = Color.FromArgb(16, 30, 48);
                    SecondaryBorder = Lerp(Color.FromArgb(148, 176, 212), Color.FromArgb(168, 192, 222), u);
                    Highlight = Lerp(Color.FromArgb(156, 106, 10), Color.FromArgb(174, 118, 10), u);
                    Amber = Color.FromArgb(160, 80, 0);
                    InputBg = Color.FromArgb(255, 255, 255);
                    InputFg = Color.FromArgb(16, 30, 48);
                }
            }
            // Guarantee AccentFg contrast >= 4.5 across all transitions (pure Black/White guarantees >= 4.58 for every RGB color)
            if (ContrastRatio(Accent, AccentFg) < 4.5) {
                AccentFg = ContrastRatio(Accent, Color.Black) >= ContrastRatio(Accent, Color.White) ? Color.Black : Color.White;
            }
        }

        // The .NET 4 launcher can receive scaled fonts without scaled
        // absolute table rows. Scale the two dialogs once as a unit and
        // cap the result for smaller desktops.
        internal static void FitDialog(Form dialog, Size? workArea = null)
        {
            var area = workArea ?? Screen.FromPoint(Cursor.Position).WorkingArea.Size;
            float dpi;
            using (var graphics = Graphics.FromHwnd(IntPtr.Zero)) dpi = graphics.DpiY / 96f;
            float factor = Math.Max(1f, Math.Min(dpi, Math.Min(
                (area.Width - 32f) / dialog.ClientSize.Width,
                (area.Height - 72f) / dialog.ClientSize.Height)));
            if (factor != dpi) FitFonts(dialog, factor / dpi);
            // WinForms scales absolute TableLayoutPanel rows and columns with the form.
            // Scaling them separately as well pushes Save below the window at 150% DPI.
            if (factor != 1) dialog.Scale(new SizeF(factor, factor));
        }
        static void FitFonts(Control control, float ratio)
        {
            // Scale children before changing fonts that they inherit.
            foreach (Control child in control.Controls) FitFonts(child, ratio);
            var font = control.Font;
            control.Font = new Font(font.FontFamily, font.SizeInPoints * ratio, font.Style);
        }
        internal static void StyleButton(Button button, bool primary)
        {
            button.BackColor = button.Enabled ? (primary ? Accent : SecondaryBg) : Muted;
            button.ForeColor = primary ? AccentFg : SecondaryFg;
            button.FlatAppearance.BorderSize = primary ? 0 : 1;
            button.FlatAppearance.BorderColor = SecondaryBorder;
            button.FlatAppearance.MouseOverBackColor = primary ? AccentHover : SecondaryHover;
        }
        internal static Button Button(string title, bool primary)
        {
            Button button = new Button { Text = title, Height = 44, FlatStyle = FlatStyle.Flat,
                Font = new Font("Segoe UI", 10, FontStyle.Regular), Cursor = Cursors.Hand,
                UseVisualStyleBackColor = false, UseMnemonic = false, Margin = new Padding(0, 0, 12, 12) };
            StyleButton(button, primary);
            button.EnabledChanged += (s, e) => StyleButton(button, primary);
            return button;
        }
        internal static Label Label(string text, float size, Color color)
        { return new Label { Text = text, AutoSize = true, UseMnemonic = false, Font = new Font("Segoe UI", size), ForeColor = color, BackColor = Color.Transparent }; }
    }

    internal sealed class MainForm : Form
    {
        readonly LauncherPaths paths;
        UserSettings settings;
        readonly Label heading, subtitle, invitation, selection, status, alignEvil, alignGood, alignLabel, versionLabel, weatherLocLabel;
        readonly Button play, graphics, backup, restore, openSaves, reportButton, testWeatherButton;
        readonly TableLayoutPanel layout, alignRow, weatherRow;
        readonly CheckBox realWeatherCheck;
        readonly TextBox weatherLocationBox;
        readonly Panel divider;
        readonly TrackBar alignTrack;
        readonly System.Windows.Forms.Timer timer;
        Process session;
        EnhancedStartup startup;
        int startupPid;
        EnhancedSelectorLease hardwareSelectors;
        WrapperConfiguration.OutputLease displayOutput;
        string sessionCleanupNotice;
        readonly System.Collections.Generic.HashSet<string> sessionFailures = new System.Collections.Generic.HashSet<string>();
        bool gameStateUnknown;
        readonly Stopwatch sessionClock = new Stopwatch();
        DateTime lastWeatherRefreshUtc = DateTime.MinValue;
        bool checkingWeather;
        bool busy;

        internal MainForm(LauncherPaths paths)
        {
            this.paths = paths;
            DisplayChoice best = DisplayChoice.Preferred(DisplayChoice.Current(), null);
            if (best == null) throw new InvalidOperationException("Connect a display and reopen the launcher.");
            settings = UserSettings.Load(paths.Settings, paths.RemixTrial ? GraphicsPreset.All[3] : GraphicsPreset.ForDisplay(best.Bounds), best.DeviceName);
            if (paths.Enhanced && paths.Edition.Find(settings.RtxPreset) == null) settings.RtxPreset = paths.Edition.DefaultPreset;
            Theme.SetAlignment(settings.Alignment);
            // Keep the saved selection until the player accepts a replacement in Graphics.
            Text = "Black & White RTX";
            AutoScaleMode = AutoScaleMode.None;
            ClientSize = new Size(724, paths.Enhanced ? 664 : 586);
            BackColor = Theme.Ink; ForeColor = Theme.Cream;
            Font = new Font("Segoe UI", 10);
            StartPosition = FormStartPosition.CenterScreen;
            try { Icon = Icon.ExtractAssociatedIcon(paths.Exe); } catch { }

            layout = new TableLayoutPanel { Dock = DockStyle.Fill, Padding = new Padding(38, 26, 38, 22),
                ColumnCount = 1, RowCount = paths.Enhanced ? 12 : 10, BackColor = Theme.Ink };
            layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 60));
            layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 32));
            layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 68));
            layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 60));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            if (paths.Enhanced) {
                layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
                layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            }
            layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 46));
            layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 2));
            layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 52));
            heading = new Label { Text = "Black & White RTX", UseMnemonic = false, Dock = DockStyle.Fill,
                Font = new Font("Georgia", 31), ForeColor = Theme.Cream, AutoSize = false };
            layout.Controls.Add(heading, 0, 0);
            subtitle = Theme.Label("Path-Traced Remaster", 12, Theme.Muted);
            layout.Controls.Add(subtitle, 0, 1);
            invitation = Theme.Label(paths.RemixTrial ? "Experimental RTX compatibility test · separate saves." :
                paths.Enhanced ? SaveMessages.Invitation :
                "Start or continue the original campaign in the game menu.", 11, Theme.Cream);
            invitation.Anchor = AnchorStyles.Left | AnchorStyles.Bottom;
            invitation.Margin = new Padding(0, 0, 0, 14);
            layout.Controls.Add(invitation, 0, 2);
            selection = Theme.Label("", 10, Theme.Muted);
            selection.Margin = new Padding(0, 0, 0, 8);
            layout.Controls.Add(selection, 0, 3);
            play = Theme.Button("Play Black & White", true); play.Dock = DockStyle.Fill; play.Height = 56;
            play.Font = new Font("Segoe UI", 14); play.Margin = new Padding(0, 0, 0, 12);
            play.Click += (s, e) => StartGame(); layout.Controls.Add(play, 0, 4);
            TableLayoutPanel controls = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 3, RowCount = 1, Margin = Padding.Empty };
            for (int column = 0; column < 3; column++) controls.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100f / 3));
            graphics = Theme.Button("Graphics", false); graphics.Width = 150; graphics.Click += (s, e) => SelectGraphics();
            backup = Theme.Button("Back Up Saves", false); backup.Width = 176; backup.Click += async (s, e) => await BackUp();
            restore = Theme.Button("Restore Backup", false); restore.Width = 176; restore.Click += async (s, e) => await Restore();
            Button[] actions = { graphics, backup, restore };
            for (int i = 0; i < actions.Length; ++i) {
                actions[i].Dock = DockStyle.Fill;
                actions[i].Margin = new Padding(4 * i, 0, 8 - 4 * i, 10);
                controls.Controls.Add(actions[i], i, 0);
            }
            layout.Controls.Add(controls, 0, 5);

            alignRow = new TableLayoutPanel { Dock = DockStyle.Fill, AutoSize = true, ColumnCount = 4, RowCount = 1, Margin = new Padding(0, 4, 0, 4), BackColor = Theme.Ink };
            alignRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            alignRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            alignRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            alignRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            alignLabel = Theme.Label("Theme · Neutral", 9, Theme.Muted);
            alignLabel.AutoSize = true; alignLabel.Anchor = AnchorStyles.Left; alignLabel.Margin = new Padding(0, 0, 14, 0);
            alignLabel.Cursor = Cursors.Hand;
            alignEvil = Theme.Label("Evil", 9, Theme.Muted);
            alignEvil.AutoSize = true; alignEvil.Anchor = AnchorStyles.Right; alignEvil.Margin = new Padding(0, 0, 8, 0);
            alignGood = Theme.Label("Good", 9, Theme.Muted);
            alignGood.AutoSize = true; alignGood.Anchor = AnchorStyles.Left; alignGood.Margin = new Padding(8, 0, 0, 0);
            alignTrack = new TrackBar { Minimum = -100, Maximum = 100, Value = settings.Alignment, TickStyle = TickStyle.None,
                SmallChange = 10, LargeChange = 25, AutoSize = false, Height = 30, Dock = DockStyle.Fill, BackColor = Theme.Ink,
                AccessibleName = "Theme alignment" };
            alignTrack.ValueChanged += (s, e) => {
                settings.Alignment = alignTrack.Value;
                Theme.SetAlignment(settings.Alignment);
                ApplyTheme();
            };
            EventHandler saveAlignment = (s, e) => { try { if (!busy) settings.Save(paths.Settings); } catch { } };
            alignTrack.MouseUp += (s, e) => saveAlignment(s, e);
            alignTrack.KeyUp += (s, e) => saveAlignment(s, e);
            alignLabel.Click += (s, e) => { alignTrack.Value = 0; saveAlignment(s, e); };
            alignRow.Controls.Add(alignLabel, 0, 0);
            alignRow.Controls.Add(alignEvil, 1, 0);
            alignRow.Controls.Add(alignTrack, 2, 0);
            alignRow.Controls.Add(alignGood, 3, 0);
            layout.Controls.Add(alignRow, 0, 6);

            int nextRow = 7;
            if (paths.Enhanced) {
                realWeatherCheck = new CheckBox { Text = "Match real-world weather (on Play: sends a position rounded to ~1 km to Open-Meteo)",
                    Checked = settings.MatchLocalWeather, AutoSize = true, UseMnemonic = false,
                    ForeColor = Theme.Cream, BackColor = Color.Transparent, Margin = new Padding(0, 4, 0, 2) };
                layout.Controls.Add(realWeatherCheck, 0, nextRow++);

                weatherRow = new TableLayoutPanel { Dock = DockStyle.Fill, AutoSize = true, ColumnCount = 3, RowCount = 1, Margin = new Padding(0, 0, 0, 6), BackColor = Theme.Ink };
                weatherRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
                weatherRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
                weatherRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
                weatherLocLabel = Theme.Label("Place or lat, lon (blank: a lookup service sees your IP)", 9, Theme.Muted);
                weatherLocLabel.AutoSize = true; weatherLocLabel.Anchor = AnchorStyles.Left; weatherLocLabel.Margin = new Padding(0, 0, 10, 0);
                weatherLocationBox = new TextBox { Text = settings.WeatherLocation ?? "", MaxLength = 80, Dock = DockStyle.Fill,
                    BackColor = Theme.InputBg, ForeColor = Theme.InputFg, Enabled = settings.MatchLocalWeather,
                    AccessibleName = "Weather location", Margin = new Padding(0, 4, 0, 4) };
                testWeatherButton = Theme.Button("Test", false);
                testWeatherButton.Width = 76; testWeatherButton.Height = 28; testWeatherButton.Margin = new Padding(8, 2, 0, 2);
                testWeatherButton.Enabled = settings.MatchLocalWeather;
                weatherRow.Controls.Add(weatherLocLabel, 0, 0);
                weatherRow.Controls.Add(weatherLocationBox, 1, 0);
                weatherRow.Controls.Add(testWeatherButton, 2, 0);
                layout.Controls.Add(weatherRow, 0, nextRow++);

                realWeatherCheck.CheckedChanged += (s, e) => {
                    SyncWeatherSettings(true);
                    bool active = realWeatherCheck.Enabled && realWeatherCheck.Checked;
                    weatherLocationBox.Enabled = active;
                    testWeatherButton.Enabled = active && !checkingWeather;
                };
                weatherLocationBox.Leave += (s, e) => SyncWeatherSettings(true);
                testWeatherButton.Click += (s, e) => {
                    SyncWeatherSettings(true);
                    string query = settings.WeatherLocation;
                    checkingWeather = true;
                    testWeatherButton.Enabled = false;
                    status.Text = "Checking weather…";
                    Task.Run(() => RealWeatherService.FetchSummary(query)).ContinueWith(t => {
                        if (IsDisposed || !IsHandleCreated) return;
                        BeginInvoke((Action)(() => {
                            if (IsDisposed) return;
                            checkingWeather = false;
                            status.Text = t.IsFaulted ? "Weather check failed." : t.Result;
                            testWeatherButton.Enabled = realWeatherCheck.Enabled && realWeatherCheck.Checked;
                        }));
                    });
                };
            }

            openSaves = new Button { Text = "Open Saves ↗", FlatStyle = FlatStyle.Flat, AutoSize = true,
                ForeColor = Theme.Muted, BackColor = Theme.Ink, Cursor = Cursors.Hand, Height = 34,
                Margin = new Padding(0), Padding = new Padding(0), TextAlign = ContentAlignment.MiddleLeft };
            openSaves.FlatAppearance.BorderSize = 0;
            openSaves.EnabledChanged += (s, e) => openSaves.BackColor = openSaves.Enabled ? Theme.Ink : Theme.Muted;
            openSaves.Click += (s, e) => OpenSaveFolder();
            FlowLayoutPanel links = new FlowLayoutPanel { Dock = DockStyle.Fill, Margin = Padding.Empty, WrapContents = false };
            links.Controls.Add(openSaves);
            if (paths.Enhanced) {
                reportButton = new Button { Text = "Export display report", AutoSize = true, FlatStyle = FlatStyle.Flat,
                    ForeColor = Theme.Muted, BackColor = Theme.Ink, Cursor = Cursors.Hand, Margin = new Padding(12,0,0,0) };
                reportButton.FlatAppearance.BorderSize = 0;
                reportButton.Click += (s, e) => ExportDisplayReport();
                links.Controls.Add(reportButton);
                versionLabel = Theme.Label("Package " + HardwareReport.InstalledRelease(paths.Package) +
                    "\nLauncher " + typeof(MainForm).Assembly.GetName().Version.ToString(), 8, Theme.Muted);
                versionLabel.Margin = new Padding(12, 0, 0, 0);
                links.Controls.Add(versionLabel);
            }
            layout.Controls.Add(links, 0, nextRow++);
            divider = new Panel { Dock = DockStyle.Fill, BackColor = Theme.Accent };
            layout.Controls.Add(divider, 0, nextRow++);
            status = Theme.Label("Welcome back.", 9, Theme.Muted); status.AutoSize = false; status.Dock = DockStyle.Fill;
            status.Padding = new Padding(0, 12, 0, 0); layout.Controls.Add(status, 0, nextRow);
            Controls.Add(layout);
            ApplyTheme();
            Theme.FitDialog(this);
            MinimumSize = Size;
            timer = new System.Windows.Forms.Timer { Interval = 600 };
            timer.Tick += (s, e) => PollGame(); timer.Start();
            FormClosing += (s, e) => {
                PollGame();
                if (busy || session != null || ObserveGameRunning()) {
                    e.Cancel = true; status.Text = busy ? SaveMessages.BusyClose : gameStateUnknown ? "Unable to confirm the game state. Try again shortly." : "Exit Black & White before closing the launcher.";
                }
            };
            FormClosed += (s, e) => { timer.Dispose(); if (session != null) session.Dispose(); };
            if (SelectedScreen == null) status.Text = "Open Graphics to choose an available display and resolution.";
            UpdateSelection(); PollGame();
        }
        void ApplyTheme()
        {
            BackColor = Theme.Ink; ForeColor = Theme.Cream;
            layout.BackColor = Theme.Ink;
            heading.ForeColor = Theme.Cream;
            subtitle.ForeColor = Theme.Muted;
            invitation.ForeColor = Theme.Cream;
            selection.ForeColor = Theme.Muted;
            Theme.StyleButton(play, true);
            Theme.StyleButton(graphics, false);
            Theme.StyleButton(backup, false);
            Theme.StyleButton(restore, false);
            alignRow.BackColor = Theme.Ink;
            alignTrack.BackColor = Theme.Ink;
            alignLabel.Text = "Theme · " + Theme.AlignmentName(settings.Alignment);
            alignLabel.ForeColor = Theme.Muted;
            alignEvil.ForeColor = settings.Alignment < -15 ? Theme.Highlight : Theme.Muted;
            alignGood.ForeColor = settings.Alignment > 15 ? Theme.Highlight : Theme.Muted;
            if (realWeatherCheck != null) realWeatherCheck.ForeColor = Theme.Cream;
            if (weatherRow != null) weatherRow.BackColor = Theme.Ink;
            if (weatherLocLabel != null) weatherLocLabel.ForeColor = Theme.Muted;
            if (weatherLocationBox != null) { weatherLocationBox.BackColor = Theme.InputBg; weatherLocationBox.ForeColor = Theme.InputFg; }
            if (testWeatherButton != null) Theme.StyleButton(testWeatherButton, false);
            openSaves.ForeColor = Theme.Muted;
            openSaves.BackColor = openSaves.Enabled ? Theme.Ink : Theme.Muted;
            if (reportButton != null) { reportButton.ForeColor = Theme.Muted; reportButton.BackColor = Theme.Ink; }
            if (versionLabel != null) versionLabel.ForeColor = Theme.Muted;
            divider.BackColor = Theme.Accent;
            status.ForeColor = Theme.Muted;
        }
        DisplayChoice SelectedScreen
        { get { return DisplayChoice.Resolve(DisplayChoice.Current(), settings); } }
        void UpdateSelection()
        {
            GraphicsPreset preset = GraphicsPreset.Find(settings.PresetId);
            string size = preset.Width + " × " + preset.Height;
            string mode = settings.FullscreenScale && preset.Id != "4k" ? "  ·  Fullscreen" : "";
            selection.Text = paths.Enhanced ? size + mode + "  ·  " + paths.Edition.Find(settings.RtxPreset).Title :
                (paths.RemixTrial ? "RTX compatibility test  ·  " : "Classic  ·  ") + size +
                (mode.Length > 0 ? mode : preset.Id == "windowed" ? "  ·  Windowed" : "");
        }
        void SyncWeatherSettings(bool persist)
        {
            if (realWeatherCheck == null || weatherLocationBox == null) return;
            settings.MatchLocalWeather = realWeatherCheck.Checked;
            settings.WeatherLocation = weatherLocationBox.Text.Trim();
            if (persist && !busy) { try { settings.Save(paths.Settings); } catch { } }
        }
        void SetControls(bool enabled)
        {
            foreach (Control control in new Control[] {play, graphics, backup, restore, openSaves}) control.Enabled = enabled;
            if (realWeatherCheck != null) realWeatherCheck.Enabled = enabled;
            if (weatherLocationBox != null) weatherLocationBox.Enabled = enabled && realWeatherCheck != null && realWeatherCheck.Checked;
            if (testWeatherButton != null) testWeatherButton.Enabled = enabled && realWeatherCheck != null && realWeatherCheck.Checked && !checkingWeather;
        }
        void RestoreSessionSettings()
        {
            if (displayOutput != null) {
                if (!displayOutput.Restore()) sessionCleanupNotice = "Unable to restore the previous display size in dxwrapper.ini.";
                displayOutput = null;
            }
            if (hardwareSelectors != null) {
                SelectorRestoreResult result = hardwareSelectors.Restore(); hardwareSelectors = null;
                if (!result.Success) sessionCleanupNotice = result.Message;
            }
            if (sessionCleanupNotice != null) status.Text = sessionCleanupNotice;
        }
        void ReportSessionFailure(string phase, Exception error)
        {
            if (sessionFailures.Add(phase)) paths.Log(GameSessionLifecycle.FailureLabel(phase, error));
        }
        bool ObserveGameRunning()
        {
            gameStateUnknown = false;
            return GameSessionLifecycle.RunningOrUnknown(GameSession.IsRunning, error => {
                gameStateUnknown = true; ReportSessionFailure("process-list", error);
            });
        }
        string largeAddressNotice;   // one line from the 4 GB switch when it could not switch (LargeAddress.cs)
        void PollGame()
        {
            if (busy) return;
            bool running = ObserveGameRunning();
            string startupMessage = null;
            if (session != null) {
                string phase = "process-exit";
                try {
                    double seconds = sessionClock.Elapsed.TotalSeconds;
                    if (session.HasExited) {
                        int? exit = GameSessionLifecycle.FinishExited(RestoreSessionSettings, () => session.ExitCode, () => {
                            Process finished = session; session = null; finished.Dispose();
                        }, error => ReportSessionFailure("exit-cleanup", error));
                        phase = "exit-feedback";
                        sessionClock.Stop();
                        paths.Log("Process exited: code=" + (exit.HasValue ? exit.Value.ToString() : "unknown") + ", seconds=" + seconds.ToString("F1", System.Globalization.CultureInfo.InvariantCulture) +
                            ". Session closure does not establish gameplay verification.");
                        status.Text = startup != null ? startup.Observe(startupPid, seconds, true, exit, message => paths.Log(message)) :
                            !exit.HasValue ? "The game ended, but its exit status could not be read." :
                            exit.Value != 0 || seconds < 12 ? "The game closed early. The Windowed preset is a useful fallback." :
                            "Your session has ended. Welcome back.";
                        startup = null;
                        if (WindowState == FormWindowState.Minimized) WindowState = FormWindowState.Normal;
                    } else {
                        phase = "startup";
                        if (startup != null)
                            startupMessage = startup.Observe(startupPid, seconds, false, null, message => paths.Log(message));
                        phase = "display";
                        DisplayChoice screen = SelectedScreen;
                        phase = "presentation";
                        if (screen != null)
                            WindowPresentation.Apply(session, GraphicsPreset.Find(settings.PresetId), screen.Bounds, message => paths.Log(message), settings.FullscreenScale);
                        if (paths.Enhanced && settings.MatchLocalWeather && (DateTime.UtcNow - lastWeatherRefreshUtc).TotalMinutes >= 30.0) {
                            lastWeatherRefreshUtc = DateTime.UtcNow;
                            RealWeatherService.TriggerRefreshAsync(paths, settings.WeatherLocation);
                        }
                    }
                } catch (Exception error) {
                    // Keep the owned process and its selectors until exit is confirmed.
                    ReportSessionFailure(phase, error);
                }
            }
            running = running || session != null;
            SetControls(!running);
            if (gameStateUnknown) status.Text = "Unable to confirm the game state. Try again shortly.";
            else if (running) status.Text = startupMessage ?? largeAddressNotice ?? (paths.Enhanced ? "Black & White is running." : "Black & White is running. Enjoy your world.");
            else if (sessionCleanupNotice != null) status.Text = sessionCleanupNotice;
            play.Text = running ? (gameStateUnknown ? "Checking game state" : "Black & White is running") : "Play Black & White";
        }
        void Error(Exception error)
        {
            paths.Log(error.ToString());
            MessageBox.Show(this, error.Message, "Black & White", MessageBoxButtons.OK, MessageBoxIcon.Information);
        }
        void ExportDisplayReport()
        {
            try {
                DisplayChoice screen = SelectedScreen;
                if (screen == null)
                    throw new InvalidOperationException("Choose an available display and resolution in Graphics before exporting a report.");
                GraphicsPreset output = GraphicsPreset.Find(settings.PresetId);
                string report = HardwareReport.Describe(typeof(MainForm).Assembly.GetName().Version.ToString(), HardwareReport.Adapter(screen.DeviceName),
                    screen.Bounds.Width, screen.Bounds.Height, output.Width, output.Height, settings.RtxPreset, HardwareReport.InstalledRelease(paths.Package));
                report += "DLSS quality " + DlssChoice.Find(settings.Dlss) + Environment.NewLine;
                report += settings.Options.Describe(settings.RtxPreset);
                report += "Fullscreen scaling " + (settings.FullscreenScale ? "On" : "Off") + Environment.NewLine;
                report += "Cursor lock " + (settings.LockCursor ? "On" : "Off") + Environment.NewLine;
                report += "Local real-world weather " + (settings.MatchLocalWeather ? "On" : "Off") + Environment.NewLine;
                report += "Weather location " + (String.IsNullOrWhiteSpace(settings.WeatherLocation) ? "Auto (IP)" : settings.WeatherLocation) + Environment.NewLine;
                using (SaveFileDialog dialog = new SaveFileDialog { Title = "Save a local display report", DefaultExt = "txt",
                    FileName = "Black-White-display.txt", Filter = "Text files (*.txt)|*.txt", AddExtension = true,
                    OverwritePrompt = true, RestoreDirectory = true }) {
                    if (dialog.ShowDialog(this) != DialogResult.OK) return;
                    if (!String.Equals(Path.GetExtension(dialog.FileName), ".txt", StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("Choose a text file ending in .txt.");
                    LauncherPaths.RejectLink(dialog.FileName);
                    File.WriteAllText(dialog.FileName, report);
                    status.Text = "Display report saved locally. Nothing was sent.";
                }
            } catch (Exception error) { Error(error); }
        }
        void StartGame()
        {
            try {
                if (GameSession.IsRunning()) { PollGame(); return; }
                GraphicsPreset preset = GraphicsPreset.Find(settings.PresetId);
                DisplayChoice screen = SelectedScreen;
                if (screen == null) {
                    MessageBox.Show(this, "The selected display or resolution is unavailable. Choose a display and output size in Graphics.",
                        "Check your display", MessageBoxButtons.OK, MessageBoxIcon.Information);
                    SelectGraphics(); return;
                }
                SyncWeatherSettings(false);
                settings.Save(paths.Settings);
                SetControls(false);
                sessionFailures.Clear(); sessionCleanupNotice = null;
                status.Text = "Opening Black & White…";
                status.Refresh();
                startup = paths.Enhanced ? new EnhancedStartup(paths.Game) : null;
                if (paths.Enhanced && settings.MatchLocalWeather) {
                    lastWeatherRefreshUtc = DateTime.UtcNow;
                    RealWeatherService.TriggerRefreshAsync(paths, settings.WeatherLocation);
                }
                largeAddressNotice = null;
                session = GameSession.Start(paths, preset, (preset.Id == "4k" || settings.FullscreenScale) ? screen.Bounds : screen.WorkingArea, out hardwareSelectors, out displayOutput, settings.RtxPreset, settings.ResetRtxPreset, settings.Dlss, settings.FullscreenScale, settings.Options, settings.LockCursor, settings.MatchLocalWeather,
                    paths.Enhanced ? (bool?)settings.LargeAddress : null, line => largeAddressNotice = line);
                sessionClock.Restart();
                startupPid = session.Id;
                if (startup != null) paths.Log("Enhanced package ID=" + Path.GetFileNameWithoutExtension(paths.Settings) + " pid=" + startupPid);
                if (paths.Enhanced && settings.ResetRtxPreset) {
                    settings.ResetRtxPreset = false;
                    try { settings.Save(paths.Settings); } catch (Exception error) { paths.Log("RTX reset preference could not be saved: " + error.GetType().Name); }
                }
                SetControls(false);
            } catch (Exception error) {
                if (session == null) { startup = null; status.Text = "Could not start Black & White."; RestoreSessionSettings(); }
                Error(error); PollGame();
            }
        }
        void SelectGraphics()
        {
            SyncWeatherSettings(false);
            using (GraphicsForm dialog = new GraphicsForm(settings, paths.Edition)) {
                if (dialog.ShowDialog(this) != DialogResult.OK) return;
                try {
                    if (DisplayChoice.Resolve(DisplayChoice.Current(), dialog.Selection) == null)
                        throw new InvalidOperationException("The display changed. Reopen Graphics to review the output size.");
                    dialog.Selection.Save(paths.Settings); settings = dialog.Selection; UpdateSelection();
                    status.Text = "Graphics saved for your next session.";
                }
                catch (Exception error) { Error(error); }
            }
        }
        async Task BackUp()
        {
            busy = true; SetControls(false); status.Text = "Backing up your saves…";
            string file = null;
            try {
                file = await Task.Run(() => paths.RemixTrial ?
                    SaveService.Backup(paths.Saves, paths.Backups, GameSession.IsRunning, false) :
                    SaveService.Backup(paths, new WindowsProfileStore(), GameSession.IsRunning, false));
                paths.Log("Save backup created: " + file);
                status.Text = "Checking your backup…";
                string issue = await Task.Run(() => {
                    using (RestorePlan copy = SaveService.Stage(file, paths.Staging, GameSession.IsRunning))
                        return SaveService.CoverageProblem(copy);
                });
                bool complete = issue.Length == 0;
                status.Text = complete ? "Your saves have been backed up." : "Incomplete backup. Keep the original files.";
                MessageBox.Show(this, SaveMessages.BackupCreated(file, paths.Enhanced, issue),
                    complete ? "Backup created" : "Incomplete backup", MessageBoxButtons.OK,
                    complete ? MessageBoxIcon.Information : MessageBoxIcon.Warning);
            } catch (Exception error) {
                status.Text = file == null ? "Backup was not completed." : "Backup saved but verification failed.";
                Error(file == null ? error : new IOException("Keep your original files. The launcher could not verify the copy in " +
                    file + Environment.NewLine + error.Message, error));
            }
            finally { busy = false; PollGame(); }
        }
        async Task Restore()
        {
            using (OpenFileDialog choose = new OpenFileDialog { Title = "Choose a save backup", Filter = "Save backups (*.zip)|*.zip",
                CheckFileExists = true, InitialDirectory = Directory.Exists(paths.Backups) ? paths.Backups : paths.User }) {
                if (choose.ShowDialog(this) != DialogResult.OK) return;
                busy = true; SetControls(false); status.Text = "Checking your backup…";
                try {
                    using (RestorePlan plan = await Task.Run(() => SaveService.Stage(choose.FileName, paths.Staging, GameSession.IsRunning))) {
                        if (plan.Files.Length == 0 && (plan.Profiles == null || plan.Profiles.Profiles.Count == 0)) throw new InvalidDataException("There are no saves or profiles in this backup.");
                        if (paths.RemixTrial && plan.Profiles != null) throw new InvalidDataException("Restore this Classic profile backup through the Classic package.");
                        if (!paths.RemixTrial) await Task.Run(() => SaveService.Preflight(plan, paths, new WindowsProfileStore()));
                        int conflicts = SaveService.Conflicts(plan, paths.Saves);
                        string prompt = SaveMessages.RestorePrompt(choose.FileName, plan, conflicts, paths.Enhanced);
                        if (MessageBox.Show(this, prompt, "Restore your world", MessageBoxButtons.OKCancel,
                            MessageBoxIcon.Warning, SaveMessages.RestoreDefault) != DialogResult.OK) {
                            status.Text = "Restore cancelled. Your saves are unchanged."; return;
                        }
                        status.Text = "Restoring your saves…";
                        RestoreResult result = await Task.Run(() => paths.RemixTrial ?
                            SaveService.Restore(plan, paths.Saves, paths.Backups, GameSession.IsRunning) :
                            SaveService.Restore(plan, paths, new WindowsProfileStore(), GameSession.IsRunning));
                        paths.Log("Restored " + result.RestoredFiles + " files; previous saves: " + result.CurrentBackup);
                        status.Text = "Your backup has been restored.";
                        MessageBox.Show(this, SaveMessages.Restored(result), "Restore complete", MessageBoxButtons.OK, MessageBoxIcon.Information);
                    }
                } catch (Exception error) { status.Text = "Restore was not completed. Your backup is still available."; Error(error); }
                finally { busy = false; PollGame(); }
            }
        }
        void OpenSaveFolder()
        {
            try {
                LauncherPaths.RejectLink(paths.Saves); Directory.CreateDirectory(paths.Saves);
                Process.Start(new ProcessStartInfo { FileName = "explorer.exe", Arguments = "\"" + paths.Saves + "\"", UseShellExecute = true });
            } catch (Exception error) { Error(error); }
        }
    }

    internal sealed class DisplayChoice
    {
        internal readonly string DeviceName;
        internal readonly Rectangle Bounds, WorkingArea;
        internal readonly bool Primary;
        readonly int number;
        internal DisplayChoice(string name, Rectangle bounds, Rectangle work, bool primary, int index)
        { DeviceName = name; Bounds = bounds; WorkingArea = work; Primary = primary; number = index + 1; }

        internal static DisplayChoice[] Current()
        { return Screen.AllScreens.Select((s,i) => new DisplayChoice(s.DeviceName, s.Bounds, s.WorkingArea, s.Primary, i)).ToArray(); }

        internal static DisplayChoice Resolve(DisplayChoice[] screens, UserSettings settings)
        {
            GraphicsPreset output = GraphicsPreset.Find(settings.PresetId);
            return screens.FirstOrDefault(s => s.DeviceName == settings.Display && output != null && output.Fits(s.Bounds));
        }

        internal static DisplayChoice Preferred(DisplayChoice[] screens, string requested)
        {
            return screens.FirstOrDefault(s => s.DeviceName == requested) ??
                screens.OrderByDescending(s => s.Outputs().Length != 0)
                    .ThenByDescending(s => (long)s.Bounds.Width * s.Bounds.Height).FirstOrDefault();
        }

        internal GraphicsPreset[] Outputs()
        { return GraphicsPreset.All.Where(p => p.Fits(Bounds)).ToArray(); }

        internal bool SameAs(DisplayChoice other)
        { return DeviceName == other.DeviceName && Bounds == other.Bounds && WorkingArea == other.WorkingArea && Primary == other.Primary; }

        internal string Presentation(GraphicsPreset output, bool fullscreenScale = false)
        {
            if (output.Id == "4k") return "4K opens in a borderless window.";
            if (fullscreenScale)
                return output.Width < Bounds.Width || output.Height < Bounds.Height
                    ? "This resolution scales to fill the display fullscreen."
                    : "This resolution fills the display in borderless fullscreen.";
            if (output.Width >= WorkingArea.Width || output.Height + 40 > WorkingArea.Height)
                return "The taskbar may cover part of the window.";
            return "This resolution opens in a window.";
        }

        public override string ToString()
        { return "Display " + number + "  ·  " + Bounds.Width + " × " + Bounds.Height + (Primary ? "  ·  Main" : ""); }
    }

    internal sealed class GraphicsForm : Form
    {
        internal UserSettings Selection;
        internal GraphicsForm(UserSettings current, EnhancedEdition edition = null)
            : this(current, edition, DisplayChoice.Current) { }

        internal GraphicsForm(UserSettings current, EnhancedEdition edition, Func<DisplayChoice[]> enumerate, Size? workArea = null)
        {
            Text = "Graphics"; BackColor = Theme.Ink; ForeColor = Theme.Cream;
            Font = new Font("Segoe UI", 10); AutoScaleMode = AutoScaleMode.None;
            ClientSize = edition == null ? new Size(500, 386) : new Size(664, 614); FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false; MinimizeBox = false; StartPosition = FormStartPosition.CenterParent;
            TableLayoutPanel layout = new TableLayoutPanel { Dock = DockStyle.Fill, Padding = new Padding(28), ColumnCount = edition == null ? 1 : 2, RowCount = edition == null ? 8 : 13 };
            layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, edition == null ? 100 : 56));
            if (edition != null) layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 44));
            foreach (float height in edition == null ? new[] {32f, 42f, 32f, 42f, 34f, 62f, 12f, 44f} : new[] {26f, 39f, 26f, 39f, 32f, 26f, 39f, 33f, 48f, 38f, 152f, 4f, 56f}) layout.RowStyles.Add(new RowStyle(SizeType.Absolute, height));
            layout.Controls.Add(Theme.Label("Display", 10, Theme.Muted), 0, 0);
            ComboBox display = new ComboBox { Dock = DockStyle.Fill, DropDownStyle = ComboBoxStyle.DropDownList, BackColor = Theme.InputBg, ForeColor = Theme.InputFg };
            DisplayChoice[] screens = null;
            layout.Controls.Add(display, 0, 1);
            layout.Controls.Add(Theme.Label(edition == null ? "Picture size" : "Output resolution", 10, Theme.Muted), 0, 2);
            ComboBox preset = new ComboBox { Dock = DockStyle.Fill, DropDownStyle = ComboBoxStyle.DropDownList, BackColor = Theme.InputBg, ForeColor = Theme.InputFg };
            GraphicsPreset preferred = GraphicsPreset.Find(current.PresetId);
            layout.Controls.Add(preset, 0, 3);
            CheckBox scale = new CheckBox { Text = "Fill display at smaller resolutions", Checked = current.FullscreenScale, AutoSize = true, UseMnemonic = false, ForeColor = Theme.Cream };
            layout.Controls.Add(scale, 0, 4);
            CheckBox lockCursor = null;
            if (edition != null) {
                lockCursor = new CheckBox { Text = "Lock cursor to game window", Checked = current.LockCursor, AutoSize = true, UseMnemonic = false, ForeColor = Theme.Cream };
                layout.Controls.Add(lockCursor, 1, 4);
            }
            CheckBox largeAddress = null;
            if (edition != null) {
                largeAddress = new CheckBox { Text = "High terrain detail (4 GB address space)", Checked = current.LargeAddress,
                    AutoSize = true, UseMnemonic = false, ForeColor = Theme.Cream, Anchor = AnchorStyles.Left,
                    AccessibleDescription = "Enables finer peaks and rocky slopes. Turn off for standard terrain and 2 GB address space." };
                layout.Controls.Add(largeAddress, 0, 7);
                Label terrain = Theme.Label("", 10, Theme.Muted);
                terrain.Anchor = AnchorStyles.Left;
                Action describeTerrain = () => terrain.Text = largeAddress.Checked ? "Finer peaks and rocky slopes" : "Standard terrain (2 GB)";
                largeAddress.CheckedChanged += (s,e) => describeTerrain();
                describeTerrain();
                layout.Controls.Add(terrain, 1, 7);
            }
            ComboBox rtx = null, dlss = null;
            string activeRtxPreset = null;
            bool reset = current.ResetRtxPreset;
            Label summary = null, warning = null;
            Action explain = null;
            GraphicsOptions pending = current.Options.Clone();
            if (edition != null) {
                layout.Controls.Add(Theme.Label("RTX preset", 10, Theme.Muted), 0, 5);
                rtx = new ComboBox { Dock = DockStyle.Fill, DropDownStyle = ComboBoxStyle.DropDownList, BackColor = Theme.InputBg, ForeColor = Theme.InputFg };
                rtx.Items.AddRange(edition.Presets); rtx.SelectedItem = edition.Find(current.RtxPreset) ?? edition.Find(edition.DefaultPreset);
                activeRtxPreset = ((EnhancedPreset)rtx.SelectedItem).Id;
                layout.Controls.Add(rtx, 0, 6);
                layout.Controls.Add(Theme.Label("Upscaling quality", 10, Theme.Muted), 1, 5);
                dlss = new ComboBox { Dock = DockStyle.Fill, DropDownStyle = ComboBoxStyle.DropDownList, BackColor = Theme.InputBg, ForeColor = Theme.InputFg };
                dlss.Items.AddRange(DlssChoice.All);
                dlss.SelectedItem = DlssChoice.Find(current.Dlss) ?? DlssChoice.All[0];
                layout.Controls.Add(dlss, 1, 6);
                var advanced = Theme.Button("Advanced settings…", false);
                advanced.Name = "Advanced"; advanced.Dock = DockStyle.Fill; advanced.Margin = new Padding(3, 0, 12, 6);
                advanced.Click += (s,e) => {
                    using (var more = new AdvancedGraphicsForm(pending, ((EnhancedPreset)rtx.SelectedItem).Id, reset, Screen.FromControl(this).WorkingArea.Size)) {
                        if (more.ShowDialog(this) != DialogResult.OK) return;
                        pending = more.Selection;
                        reset = more.ResetFile;
                        explain();
                    }
                };
                layout.Controls.Add(advanced, 0, 8);
                summary = Theme.Label("", 10, Theme.Cream); summary.Dock = DockStyle.Fill;
                summary.AutoSize = false; summary.TextAlign = ContentAlignment.MiddleLeft;
                layout.Controls.Add(summary, 1, 8);
                warning = Theme.Label("", 10, AdvancedGraphicsForm.Amber); warning.Dock = DockStyle.Fill;
                warning.AutoSize = false; layout.Controls.Add(warning, 0, 9);
            }
            Label note = Theme.Label("4K uses a borderless window. Smaller sizes open in a window.", 10, Theme.Muted);
            note.AutoSize = false; note.Dock = DockStyle.Fill; layout.Controls.Add(note, 0, edition == null ? 5 : 10);
            FlowLayoutPanel buttons = new FlowLayoutPanel { Dock = DockStyle.Fill, FlowDirection = FlowDirection.RightToLeft };
            Button save = Theme.Button("Save", true); save.Width = 120;
            Button cancel = Theme.Button("Cancel", false); cancel.Width = 120;
            bool updating = false;
            string notice = "";
            explain = () => {
                DisplayChoice choice = display.SelectedItem as DisplayChoice;
                GraphicsPreset output = preset.SelectedItem as GraphicsPreset;
                save.Enabled = choice != null && output != null && output.Fits(choice.Bounds);
                if (!save.Enabled) {
                    note.Text = choice == null ? "Connect a display to continue." :
                        "Choose a display with at least 1280 × 720 pixels.";
                    return;
                }
                if (edition != null) {
                    var profile = ((EnhancedPreset)rtx.SelectedItem).Id;
                    int count = pending.RiskCount(profile);
                    int mode = ((DlssChoice)dlss.SelectedItem).Profile;
                    summary.Text = pending.Changed + " changed   ·   " + GraphicsOptions.WarningsText(count);
                    summary.ForeColor = count > 0 ? AdvancedGraphicsForm.Amber : Theme.Cream;
                    warning.Text = reset ? "Manual user.conf edits will be backed up and discarded on next Play." :
                        mode == 0 || mode == 1 ? "Upscaling " + dlss.SelectedItem + " can soften detail and increase shimmer." :
                        profile == "ultra" ? "Ultra increases GPU load and may reduce frame rate substantially." :
                        count > 0 ? "Review Warnings in Advanced settings before you play." :
                        profile == "lite-rt" ? "Lite RT uses direct shadows, live sky/interior fill, contact AO and water reflections for higher FPS." :
                        "Advanced includes Lite RT, XeSS/TAAU upscaling, frame generation and the FPS counter.";
                    warning.ForeColor = reset || mode == 0 || mode == 1 || count > 0 || profile == "ultra" ?
                        AdvancedGraphicsForm.Amber : Theme.Muted;
                }
                string adapter = edition == null ? "" : HardwareReport.Adapter(choice.DeviceName);
                bool nonNvidia = edition != null && !String.IsNullOrWhiteSpace(adapter) &&
                    adapter.IndexOf("NVIDIA", StringComparison.OrdinalIgnoreCase) < 0 &&
                    adapter.IndexOf("Unknown", StringComparison.OrdinalIgnoreCase) < 0;
                note.Text = notice + (edition == null ? "" : "Adapter   " + adapter + "\n") +
                    choice.Presentation(output, scale.Checked) + (edition == null ? "" :
                    "\n" + (((DlssChoice)dlss.SelectedItem).Profile == -1 ? "Upscaling follows the RTX preset." :
                    "Changing the RTX preset resets preset-governed lighting, post-processing and upscaling quality to match.") +
                    (nonNvidia ? "\nNon-NVIDIA GPU detected — uses Intel XeSS / TAAU upscaling and NRD denoising." :
                    (pending.Generation ? "\n2× frame generation requested where supported." : "\nFrame generation off.")));
            };
            Action selectSizes = () => {
                updating = true;
                DisplayChoice choice = display.SelectedItem as DisplayChoice;
                preset.Items.Clear();
                if (choice != null) preset.Items.AddRange(choice.Outputs());
                preset.Enabled = preset.Items.Count > 0;
                if (preset.Enabled) preset.SelectedIndex = preferred == null ? 0 : Math.Max(0, preset.Items.IndexOf(preferred));
                updating = false;
                explain();
            };
            Func<bool> refresh = () => {
                DisplayChoice[] next = enumerate();
                if (screens != null && screens.Length == next.Length && screens.Select((s,i) => s.SameAs(next[i])).All(x => x))
                    return false;
                DisplayChoice old = display.SelectedItem as DisplayChoice;
                string name = old == null ? current.Display : old.DeviceName;
                DisplayChoice selected = DisplayChoice.Preferred(next, name);
                bool changed = screens != null || selected == null || selected.DeviceName != name ||
                    preferred == null || !preferred.Fits(selected.Bounds);
                notice = changed ? "Display changed. Check the new settings.\n" : "";
                screens = next;
                updating = true;
                display.Items.Clear();
                display.Items.AddRange(screens);
                display.SelectedItem = selected;
                selectSizes();
                return true;
            };
            display.SelectedIndexChanged += (s,e) => { if (!updating) { notice = ""; selectSizes(); } };
            preset.SelectedIndexChanged += (s,e) => {
                if (!updating) { preferred = preset.SelectedItem as GraphicsPreset; notice = ""; explain(); }
            };
            if (dlss != null) dlss.SelectedIndexChanged += (s,e) => explain();
            if (rtx != null) rtx.SelectedIndexChanged += (s,e) => {
                var chosen = rtx.SelectedItem as EnhancedPreset;
                if (!updating && chosen != null && chosen.Id != activeRtxPreset) {
                    activeRtxPreset = chosen.Id;
                    pending.ResetPresetSettings();
                    if (dlss != null) dlss.SelectedIndex = 0;
                }
                explain();
            };
            scale.CheckedChanged += (s,e) => explain();
            refresh();
            System.Windows.Forms.Timer changes = new System.Windows.Forms.Timer { Interval = 1000 };
            changes.Tick += (s,e) => refresh();
            Shown += (s,e) => changes.Start();
            Disposed += (s,e) => changes.Dispose();
            save.Click += (s, e) => {
                // A monitor may have disappeared since the last UI update. Require another explicit Save.
                if (refresh() || !save.Enabled) return;
                Selection = new UserSettings { PresetId = ((GraphicsPreset)preset.SelectedItem).Id,
                    Display = ((DisplayChoice)display.SelectedItem).DeviceName,
                    RtxPreset = edition == null ? current.RtxPreset : ((EnhancedPreset)rtx.SelectedItem).Id,
                    Dlss = edition == null ? current.Dlss : ((DlssChoice)dlss.SelectedItem).Profile,
                    ResetRtxPreset = edition != null && reset,
                    FullscreenScale = scale.Checked,
                    LockCursor = lockCursor == null ? current.LockCursor : lockCursor.Checked,
                    LargeAddress = largeAddress == null ? current.LargeAddress : largeAddress.Checked,
                    MatchLocalWeather = current.MatchLocalWeather,
                    WeatherLocation = current.WeatherLocation,
                    Alignment = current.Alignment,
                    Options = pending };
                DialogResult = DialogResult.OK; Close();
            };
            cancel.Click += (s, e) => { DialogResult = DialogResult.Cancel; Close(); };
            buttons.Controls.AddRange(new Control[] {save, cancel}); layout.Controls.Add(buttons, 0, edition == null ? 7 : 12);
            if (edition != null)
                foreach (Control control in layout.Controls) {
                    int row = layout.GetRow(control);
                    if (row < 4 || row >= 9) layout.SetColumnSpan(control, 2);
                }
            AcceptButton = save; CancelButton = cancel; Controls.Add(layout);
            Theme.FitDialog(this, workArea);
        }
    }
}
