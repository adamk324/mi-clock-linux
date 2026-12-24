# Use the clock with this PC's mouse and keyboard, over the USB cable. Started by
# clock-control.bat. ui/clock-remote.c is the other end, and describes the lines.
#   -Program <path>	the receiver, if it is not the installed one
#   -Test		no window: moves the pointer in a square and holds a key, then ends
param([string]$Program = '/clock-remote', [switch]$Test)
$ErrorActionPreference = 'Stop'
Write-Host 'Looking for the clock on USB...'
. "$PSScriptRoot\serial.ps1"
try { $clock = Open-Clock -Wait 30 } catch {
    if ("$_" -match 'not on USB') { Write-Host 'The clock was not found. Is it on, and plugged into this PC with its USB cable?' -ForegroundColor Yellow }
    else { Write-Host 'The connection is in use. Close other windows that are connected to the clock.' -ForegroundColor Yellow }
    exit 1
}
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type -ReferencedAssemblies System.Windows.Forms, System.Drawing -TypeDefinition @'
using System; using System.Collections.Generic; using System.Drawing; using System.Linq; using System.Text; using System.Windows.Forms;
public class ClockControl : Form, IMessageFilter {
    public Action<string> Send; public Func<string> Take;
    readonly HashSet<int> keys = new HashSet<int>(); readonly Timer timer = new Timer();
    bool desktop, known, caught; int buttons, wheel, x, y, dx, dy; string last = "", got = ""; int sent, heard;
    // Codes of the keys with an E0 prefix; the others have the same numbers in Linux.
    static readonly Dictionary<int,int> extended = new Dictionary<int,int> { {0x1c,96},{0x1d,97},{0x35,98},{0x37,99},{0x38,100},{0x47,102},
        {0x48,103},{0x49,104},{0x4b,105},{0x4d,106},{0x4f,107},{0x50,108},{0x51,109},{0x52,110},{0x53,111},{0x5b,125},{0x5c,126},{0x5d,127} };
    const int Release = 88; // F12
    public ClockControl() {
        Text = "Mi Smart Clock"; ClientSize = new Size(800, 480); FormBorderStyle = FormBorderStyle.FixedSingle; MaximizeBox = false;
        BackColor = Color.FromArgb(28, 39, 51); ForeColor = Color.White; Font = new Font("Segoe UI", 15); DoubleBuffered = true;
        StartPosition = FormStartPosition.CenterScreen; heard = sent = Environment.TickCount;
        timer.Interval = 10; timer.Tick += (s, e) => Step();
        Shown += (s, e) => { Application.AddMessageFilter(this); timer.Start(); Activate(); };
        FormClosing += (s, e) => { LetGo(); timer.Stop(); Application.RemoveMessageFilter(this); };
        Deactivate += (s, e) => LetGo();
    }
    void Catch() { if (caught) return; caught = true; Cursor.Hide(); Cursor.Clip = RectangleToScreen(ClientRectangle); Centre(); buttons = 0; Invalidate(); }
    void LetGo() { keys.Clear(); buttons = 0; if (caught) { caught = false; Cursor.Clip = Rectangle.Empty; Cursor.Show(); } Invalidate(); }
    Point Middle { get { return PointToScreen(new Point(ClientSize.Width / 2, ClientSize.Height / 2)); } }
    void Centre() { Cursor.Position = Middle; }
    public bool PreFilterMessage(ref Message m) {
        if (m.Msg >= 0x100 && m.Msg <= 0x105 && m.Msg != 0x102 && m.Msg != 0x103) {
            long l = m.LParam.ToInt64(); int scan = (int)(l >> 16) & 0xff; bool up = (m.Msg & 1) == 1; int code = scan;
            if ((l >> 24 & 1) == 1 && !extended.TryGetValue(scan, out code)) return caught;
            if (code == Release) { if (!up) LetGo(); return true; }
            if (!caught) return false;
            if (up) keys.Remove(code); else if (code > 0 && code < 128) keys.Add(code);
            return true;
        }
        if (m.Msg == 0x102 || m.Msg == 0x106) return caught;
        return false;
    }
    static int Bit(MouseButtons b) { return b == MouseButtons.Left ? 1 : b == MouseButtons.Right ? 2 : b == MouseButtons.Middle ? 4 : 0; }
    protected override void OnMouseDown(MouseEventArgs e) { Place(e); if (desktop && !caught) { Catch(); return; } buttons |= Bit(e.Button); }
    protected override void OnMouseUp(MouseEventArgs e) { Place(e); buttons &= ~Bit(e.Button); }
    protected override void OnMouseMove(MouseEventArgs e) { Place(e); }
    protected override void OnMouseWheel(MouseEventArgs e) { wheel += e.Delta / 120; }
    void Place(MouseEventArgs e) { x = e.X * 800 / ClientSize.Width; y = e.Y * 480 / ClientSize.Height; }
    public static string Line(int x, int y, int dx, int dy, int wheel, int buttons, IEnumerable<int> keys) {
        string s = "S" + x + "," + y + "," + dx + "," + dy + "," + wheel + "," + buttons + "," + string.Join(".", keys);
        int sum = 0; foreach (char c in s) sum += c; return s + "*" + (sum & 255).ToString("x") + "\n";
    }
    void Step() {
        try {
            got += Take(); int at;
            while ((at = got.IndexOf('\n')) >= 0) {
                string l = got.Substring(0, at).Trim(); got = got.Substring(at + 1);
                if (!l.EndsWith("@D") && !l.EndsWith("@T")) continue;
                heard = Environment.TickCount; bool now = l.EndsWith("@D");
                if (now != desktop || !known) { desktop = now; known = true; LetGo(); }
            }
            if (got.Length > 4000) got = "";
            if (known && Environment.TickCount - heard > 4000) { known = false; LetGo(); }
            if (caught) { Point p = Cursor.Position, c = Middle; dx += p.X - c.X; dy += p.Y - c.Y; if (p != c) Centre(); }
            string s = Line(x, y, dx, dy, wheel, buttons, keys.OrderBy(k => k));
            if (s == last && dx == 0 && dy == 0 && wheel == 0 && Environment.TickCount - sent < 150) return;
            Send(s); last = s; sent = Environment.TickCount; dx = dy = wheel = 0;
        } catch (Exception e) { timer.Stop(); LetGo(); MessageBox.Show("The connection ended: " + e.Message, Text); Close(); }
    }
    protected override void OnPaint(PaintEventArgs e) {
        string s = !known ? "Waiting for the clock..." :
            caught ? "Your mouse and keyboard are on the clock.\n\nF12 brings them back." :
            desktop ? "Click here to use your mouse and keyboard on the clock.\n\nF12 brings them back." :
            "The clock face: click where you would tap on the clock's screen.\nHold the button and move to swipe.\n\nOpen a desktop to use the mouse and keyboard.";
        using (var f = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
        using (var b = new SolidBrush(caught ? Color.FromArgb(120, 220, 140) : Color.White))
            e.Graphics.DrawString(s, Font, b, ClientRectangle, f);
        if (known && !desktop) using (var pen = new Pen(Color.FromArgb(90, 110, 130), 3))    // where the menu's button is
            for (int i = 0; i < 3; i++) e.Graphics.DrawLine(pen, 35, 38 + i * 13, 75, 38 + i * 13);
    }
}
'@
$clock.Port.WriteTimeout = 2000
try {
    $clock.Write([string][char]3 + "`r"); Start-Sleep -Milliseconds 300; $null = $clock.TakeText()
    $clock.Write("stty raw -echo; $Program; stty sane`r"); Start-Sleep -Milliseconds 500
    if ($Test) {
        $say = { param($dx, $dy, $keys) $clock.Write([ClockControl]::Line(0, 0, $dx, $dy, 0, 0, [int[]]$keys)); Start-Sleep -Milliseconds 15 }
        foreach ($d in @(4, 0), @(0, 4), @(-4, 0), @(0, -4)) { 1..40 | ForEach-Object { & $say $d[0] $d[1] @() } }
        1..80 | ForEach-Object { & $say 0 0 @(42) }    # Shift, held for more than a second
        & $say 0 0 @()
        Write-Host "answer: $(($clock.TakeText() -creplace '[^@DT]', '') -creplace '(@[DT])+', '$1')"
    } else {
        $w = New-Object ClockControl
        $w.Send = [Action[string]] { param($s) if ($clock.Error) { throw $clock.Error }; $clock.Write($s) }
        $w.Take = [Func[string]] { $clock.TakeText() }
        [Windows.Forms.Application]::EnableVisualStyles()
        [Windows.Forms.Application]::Run($w)
    }
} finally { try { $clock.Write("Q`n"); Start-Sleep -Milliseconds 300 } catch {}; $clock.Dispose() }
