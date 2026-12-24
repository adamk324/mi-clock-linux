# The clock's USB serial port, for the other tools: . tools\serial.ps1; $clock = Open-Clock
#
# Windows' driver keeps only 16 KB. When a program does not read for a few
# milliseconds, it overflows and loses 512 bytes. So a thread of its own reads all
# the time, and the tools take what it has collected.
Add-Type -TypeDefinition @'
using System; using System.IO.Ports; using System.Text; using System.Threading;
public class ClockPort : IDisposable {
    public readonly SerialPort Port; readonly object gate = new object();
    byte[] data = new byte[1 << 20]; int len, taken; Thread thread; volatile bool stop; public volatile string Error;
    public ClockPort(string name) {
        Port = new SerialPort(name, 115200); Port.DtrEnable = true; Port.RtsEnable = true;
        Port.ReadBufferSize = 1 << 20; Port.Open();
        thread = new Thread(Run); thread.IsBackground = true; thread.Priority = ThreadPriority.Highest; thread.Start();
    }
    void Run() {
        byte[] b = new byte[1 << 16]; Port.ReadTimeout = 200;
        while (!stop) {
            int n = 0;
            try { n = Port.Read(b, 0, b.Length); } catch (TimeoutException) { continue; }
            catch (Exception e) { if (!stop) Error = e.Message; return; }
            lock (gate) {
                if (taken == len) taken = len = 0;
                if (len + n > data.Length) Array.Resize(ref data, Math.Max(2 * data.Length, len + n));
                Buffer.BlockCopy(b, 0, data, len, n); len += n;
            }
        }
    }
    public int Waiting { get { lock (gate) return len - taken; } }
    public byte[] Take() { lock (gate) { var r = new byte[len - taken]; Buffer.BlockCopy(data, taken, r, 0, r.Length); taken = len; return r; } }
    readonly Decoder utf8 = new UTF8Encoding(false).GetDecoder();
    public string TakeText() { var b = Take(); var c = new char[b.Length + 4]; return new string(c, 0, utf8.GetChars(b, 0, b.Length, c, 0)); }
    public void Write(byte[] b, int at, int n) { Port.Write(b, at, n); }
    public void Write(string s) { var b = Encoding.UTF8.GetBytes(s); Port.Write(b, 0, b.Length); }
    public void Dispose() { stop = true; try { thread.Join(500); } catch {} try { Port.Close(); } catch {} }
}
'@
function Open-Clock([int]$Wait = 0) {
    $end = (Get-Date).AddSeconds($Wait)
    do {
        $dev = Get-CimInstance Win32_PnPEntity -Filter "DeviceID LIKE 'USB%VID_1D6B&PID_0104%'" |
            Where-Object { $_.Name -match '\((COM\d+)\)' } | Select-Object -First 1
        if ($dev -and $dev.Name -match '\((COM\d+)\)') { return New-Object ClockPort $matches[1] }
        if ($Wait) { Start-Sleep 1 }
    } while ((Get-Date) -lt $end)
    throw 'The clock is not on USB.'
}
