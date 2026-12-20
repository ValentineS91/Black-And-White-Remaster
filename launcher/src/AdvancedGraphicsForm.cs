using System;
using System.Drawing;
using System.Linq;
using System.Windows.Forms;

namespace ReturnToEden
{
    internal sealed class AdvancedGraphicsForm : Form
    {
        internal static Color Amber { get { return Theme.Amber; } }
        static Color Surface { get { return Theme.Surface; } }
        static Color Accent { get { return Theme.Highlight; } }
        internal readonly GraphicsOptions Selection;
        internal bool ResetFile { get { return resetFile.Checked; } }
        readonly string preset;
        readonly ComboBox category = Picker("Category"), filter = Picker("Show"), value = Picker("Value");
        readonly TextBox search = new TextBox { Name = "Search", AccessibleName = "Search settings",
            Dock = DockStyle.Fill, BackColor = Theme.InputBg, ForeColor = Theme.InputFg, MaxLength = 100 };
        readonly ListBox results = new ListBox { Name = "Settings", AccessibleName = "Settings", Dock = DockStyle.Fill,
            BackColor = Surface, ForeColor = Theme.Cream, BorderStyle = BorderStyle.None, IntegralHeight = false,
            DrawMode = DrawMode.OwnerDrawFixed, ItemHeight = 30, Margin = new Padding(3, 0, 10, 0) };
        readonly Label group = Line("", 9, Accent), title = Line("", 13, Theme.Cream),
            help = Line("", 10, Theme.Cream), risk = Line("", 10, Amber), key = Line("", 9, Theme.Muted),
            summary = Line("", 9, Theme.Muted);
        readonly Button restore = ActionButton("Restore setting"), apply = ActionButton("Apply", true);
        readonly CheckBox resetFile = new CheckBox { Name = "ResetFile", AutoSize = true, UseMnemonic = false,
            Text = "Back up and clear manual user.conf edits on next Play", ForeColor = Theme.Muted };
        bool busy;

        static Label Line(string text, float size, Color colour)
        {
            var line = Theme.Label(text, size, colour);
            line.AutoSize = false; line.Dock = DockStyle.Fill; line.TextAlign = ContentAlignment.MiddleLeft;
            return line;
        }
        static ComboBox Picker(string name)
        {
            return new ComboBox { Name = name, AccessibleName = name, DropDownStyle = ComboBoxStyle.DropDownList,
                BackColor = Theme.InputBg, ForeColor = Theme.InputFg, Dock = DockStyle.Fill, MaxDropDownItems = 16 };
        }
        static Button ActionButton(string name, bool primary = false)
        {
            var b = Theme.Button(name, primary); b.Name = name; b.Dock = DockStyle.Fill;
            b.Margin = new Padding(3, 3, 3, 3); return b;
        }
        static TableLayoutPanel Grid(float[] columns, params float[] rows)
        {
            var panel = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = columns.Length,
                RowCount = rows.Length, Margin = Padding.Empty };
            foreach (var n in columns) panel.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, n));
            foreach (var n in rows) panel.RowStyles.Add(n == 0 ? new RowStyle(SizeType.Percent, 100) : new RowStyle(SizeType.Absolute, n));
            return panel;
        }
        internal AdvancedGraphicsForm(GraphicsOptions current, string presetId, bool discard, Size? workArea = null)
        {
            Selection = current.Clone(); preset = presetId; resetFile.Checked = discard;
            Text = "Advanced graphics"; BackColor = Theme.Ink; ForeColor = Theme.Cream;
            Font = new Font("Segoe UI", 10); AutoScaleMode = AutoScaleMode.None;
            ClientSize = new Size(834, 564); StartPosition = FormStartPosition.CenterParent;
            MinimizeBox = false;
            var root = Grid(new[] { 100f }, 30, 66, 0, 34, 46);
            root.Padding = new Padding(20, 12, 20, 16);
            root.Controls.Add(Line("Changing these settings can reduce frame rate or image quality. Review warnings before applying.", 10, Amber), 0, 0);

            var bar = Grid(new[] { 27f, 38f, 23f, 12f }, 24, 0);
            var clear = ActionButton("Clear"); clear.Margin = new Padding(7, 2, 3, 11);
            bar.Controls.Add(Line("Category", 9, Theme.Muted), 0, 0);
            bar.Controls.Add(Line("Search by name or key", 9, Theme.Muted), 1, 0);
            bar.Controls.Add(Line("Show", 9, Theme.Muted), 2, 0);
            bar.Controls.Add(category, 0, 1); bar.Controls.Add(search, 1, 1);
            bar.Controls.Add(filter, 2, 1); bar.Controls.Add(clear, 3, 1); root.Controls.Add(bar, 0, 1);
            category.Items.Add("All categories");
            category.Items.AddRange(GraphicsOptions.All.Select(o => o.Group).Distinct().ToArray());
            category.SelectedIndex = 0; filter.Items.AddRange(new[] { "All", "Changed", "Warnings" }); filter.SelectedIndex = 0;

            var body = Grid(new[] { 51f, 49f }, 0);
            var detail = Grid(new[] { 100f }, 23, 38, 40, 0, 72, 26, 42);
            detail.BackColor = Surface; detail.Padding = new Padding(15, 10, 15, 12);
            detail.Margin = new Padding(4, 0, 3, 0);
            detail.Controls.Add(group, 0, 0); detail.Controls.Add(title, 0, 1); detail.Controls.Add(value, 0, 2);
            help.TextAlign = risk.TextAlign = ContentAlignment.TopLeft;
            risk.Name = "Advice"; help.Name = "Description"; key.Name = "RendererKey";
            detail.Controls.Add(help, 0, 3); detail.Controls.Add(risk, 0, 4);
            detail.Controls.Add(key, 0, 5); detail.Controls.Add(restore, 0, 6);
            body.Controls.Add(results, 0, 0); body.Controls.Add(detail, 1, 0);
            root.Controls.Add(body, 0, 2);

            var info = Grid(new[] { 58f, 42f }, 0); resetFile.Anchor = AnchorStyles.Left;
            summary.TextAlign = ContentAlignment.MiddleRight;
            info.Controls.Add(resetFile, 0, 0); info.Controls.Add(summary, 1, 0); root.Controls.Add(info, 0, 3);
            var actions = Grid(new[] { 26f, 34f, 18f, 22f }, 0);
            var reset = ActionButton("Reset advanced"); var cancel = ActionButton("Cancel");
            actions.Controls.Add(reset, 0, 0); actions.Controls.Add(cancel, 2, 0); actions.Controls.Add(apply, 3, 0);
            root.Controls.Add(actions, 0, 4); Controls.Add(root);
            CancelButton = cancel; AcceptButton = apply;
            cancel.DialogResult = DialogResult.Cancel; apply.DialogResult = DialogResult.OK;
            results.DrawItem += DrawSetting;
            results.Resize += (s,e) => results.Invalidate();
            results.SelectedIndexChanged += (s,e) => { if (!busy) Describe(); };
            results.DoubleClick += (s,e) => { if (value.Enabled) { value.Focus(); value.DroppedDown = true; } };
            category.SelectedIndexChanged += (s,e) => UpdateList();
            search.TextChanged += (s,e) => UpdateList();
            filter.SelectedIndexChanged += (s,e) => UpdateList();
            clear.Click += (s,e) => ClearFilters();
            value.SelectedIndexChanged += (s,e) => {
                if (busy || Selected == null || value.SelectedIndex < 0) return;
                Selection.Select(Selected, value.SelectedIndex);
                UpdateList();
            };
            restore.Click += (s,e) => { if (Selected != null) { Selection.Select(Selected, 0); UpdateList(); } };
            reset.Click += (s,e) => {
                foreach (var o in GraphicsOptions.All) Selection.Select(o, 0);
                resetFile.Checked = false;
                ClearFilters();
            };
            resetFile.CheckedChanged += (s,e) => UpdateList();
            KeyDown += (s,e) => {
                if (e.Control && e.KeyCode == Keys.F) { search.Focus(); search.SelectAll(); e.SuppressKeyPress = true; }
            };
            Theme.FitDialog(this, workArea);
            MinimumSize = Size;
            results.ItemHeight = Math.Max(30, results.Font.Height + 13);
            KeyPreview = true; UpdateList();
        }

        GraphicsOption Selected { get { return results.SelectedItem as GraphicsOption; } }
        void ClearFilters()
        {
            busy = true;
            try { search.Clear(); category.SelectedIndex = 0; filter.SelectedIndex = 0; }
            finally { busy = false; }
            UpdateList();
        }
        void UpdateList()
        {
            if (busy) return;
            busy = true; results.BeginUpdate();
            try {
                var selection = Selected;
                int top = results.TopIndex, mode = filter.SelectedIndex;
                int warnings = Selection.RiskCount(preset), changed = Selection.Changed;
                filter.Items[0] = "All settings (" + GraphicsOptions.All.Length + ")";
                filter.Items[1] = "Changed (" + changed + ")";
                filter.Items[2] = "Warnings (" + warnings + ")";
                filter.SelectedIndex = mode;
                string[] words = search.Text.Trim().Split(new[] {' '}, StringSplitOptions.RemoveEmptyEntries);
                results.Items.Clear();
                foreach (var o in GraphicsOptions.All) {
                    if (category.SelectedIndex > 0 && (string)category.SelectedItem != o.Group) continue;
                    if ((mode == 1 && Selection.Index(o) == 0) || (mode == 2 && Selection.Warning(o, preset) == "")) continue;
                    var haystack = o.Caption + " " + o.Group + " " + o.Key + " " + o.EnvironmentKey + " " + o.Help;
                    if (words.All(w => haystack.IndexOf(w, StringComparison.OrdinalIgnoreCase) >= 0)) results.Items.Add(o);
                }
                if (selection != null && results.Items.Contains(selection)) {
                    results.TopIndex = Math.Min(top, results.Items.Count - 1);
                    results.SelectedItem = selection;
                } else if (results.Items.Count > 0) results.SelectedIndex = 0;
                summary.Text = results.Items.Count + " shown   ·   " + changed + " changed   ·   " + GraphicsOptions.WarningsText(warnings);
                bool caution = warnings != 0 || ResetFile;
                summary.ForeColor = caution ? Amber : Theme.Muted;
                resetFile.ForeColor = ResetFile ? Amber : Theme.Muted;
                apply.Text = caution ? "Apply anyway" : "Apply";
            } finally { results.EndUpdate(); busy = false; }
            Describe();
        }
        void Describe()
        {
            busy = true;
            try {
                var o = Selected;
                value.Items.Clear(); value.Enabled = restore.Enabled = false;
                group.Text = help.Text = key.Text = risk.Text = "";
                if (o == null) {
                    title.Text = "No matching settings"; help.Text = "Clear the search and filters to see all settings.";
                    return;
                }
                group.Text = o.Group; title.Text = o.Caption;
                key.Text = o.EnvironmentKey ?? o.Key;
                help.Text = o.Help;
                string reason = Selection.DisabledReason(o, preset);
                bool reflex = o.Key == "rtx.reflexMode" && Selection.Generation;
                var names = reflex ? o.Names.Take(2).ToArray() : o.Names;
                value.AccessibleName = o.Caption;
                value.Items.AddRange(names);
                value.SelectedIndex = reason != "" && o.Key == "rtx.enableVsync" ? Array.IndexOf(names, "Off") :
                    reflex && Selection.Value(o) == "0" ? 0 : Selection.Index(o);
                value.Enabled = reason == ""; restore.Enabled = Selection.Index(o) != 0;
                string warning = Selection.Warning(o, preset);
                risk.ForeColor = warning == "" ? Accent : Amber;
                risk.Text = warning != "" ? "Warning — " + warning : reason != "" ? reason :
                    reflex ? "Frame generation requires Reflex. Switch frame generation off to allow Off." :
                    "Default  ·  " + o.Names[0];
            } finally { busy = false; }
        }
        void DrawSetting(object sender, DrawItemEventArgs e)
        {
            if (e.Index < 0 || e.Index >= results.Items.Count) return;
            var o = (GraphicsOption)results.Items[e.Index];
            bool selected = (e.State & DrawItemState.Selected) != 0;
            bool warning = Selection.Warning(o, preset) != "";
            string state = Selection.Display(o, preset);
            Color colour = warning ? Amber : selected ? Theme.AccentFg : Selection.Index(o) == 0 ? Theme.Muted : Accent;
            using (var brush = new SolidBrush(selected ? Theme.Accent : Surface)) e.Graphics.FillRectangle(brush, e.Bounds);
            var line = Rectangle.Inflate(e.Bounds, -9, 0);
            var flags = TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix | TextFormatFlags.EndEllipsis;
            TextRenderer.DrawText(e.Graphics, state, e.Font, line, colour, flags | TextFormatFlags.Right);
            line.Width -= TextRenderer.MeasureText(state, e.Font).Width + 5;
            string prefix = warning ? "!  " : Selection.Index(o) != 0 ? "•  " : "";
            TextRenderer.DrawText(e.Graphics, prefix + o.Caption, e.Font, line, warning ? Amber : selected ? Theme.AccentFg : Theme.Cream, flags);
            e.DrawFocusRectangle();
        }
    }
}
