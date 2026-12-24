# An interactive command line on the clock, over its USB cable. Started by
# clock-terminal.bat. An argument is typed as the first command.
param([string]$First = '')
$ErrorActionPreference = 'Stop'
$Host.UI.RawUI.WindowTitle = 'Mi Smart Clock'
Write-Host 'Looking for the clock on USB...'
$com = $null; $end = (Get-Date).AddSeconds(60)
while (-not $com -and (Get-Date) -lt $end) {
    $dev = Get-CimInstance Win32_PnPEntity -Filter "DeviceID LIKE 'USB%VID_1D6B&PID_0104%'" |
        Where-Object { $_.Name -match '\((COM\d+)\)' } | Select-Object -First 1
    if ($dev -and $dev.Name -match '\((COM\d+)\)') { $com = $matches[1] } else { Start-Sleep 1 }
}
if (-not $com) { Write-Host 'The clock was not found. Is it on, and plugged into this PC with its USB cable?' -ForegroundColor Yellow; exit 1 }

# Show colours and cursor movement also in the old console window.
Add-Type -Namespace Win -Name Con -MemberDefinition @'
[DllImport("kernel32.dll")] public static extern IntPtr GetStdHandle(int n);
[DllImport("kernel32.dll")] public static extern bool GetConsoleMode(IntPtr h, out uint m);
[DllImport("kernel32.dll")] public static extern bool SetConsoleMode(IntPtr h, uint m);
'@
$h = [Win.Con]::GetStdHandle(-11); $m = 0
if ([Win.Con]::GetConsoleMode($h, [ref]$m)) { $null = [Win.Con]::SetConsoleMode($h, $m -bor 4) }
[Console]::OutputEncoding = New-Object Text.UTF8Encoding $false

$esc = [string][char]27
$keys = @{ UpArrow = "$esc[A"; DownArrow = "$esc[B"; RightArrow = "$esc[C"; LeftArrow = "$esc[D"; Home = "$esc[H"
    End = "$esc[F"; Insert = "$esc[2~"; Delete = "$esc[3~"; PageUp = "$esc[5~"; PageDown = "$esc[6~"
    F1 = "${esc}OP"; F2 = "${esc}OQ"; F3 = "${esc}OR"; F4 = "${esc}OS"; F5 = "$esc[15~"; F6 = "$esc[17~"
    F7 = "$esc[18~"; F8 = "$esc[19~"; F9 = "$esc[20~"; F10 = "$esc[21~"; Backspace = [string][char]127 }

$port = New-Object IO.Ports.SerialPort $com, 115200
$port.Encoding = New-Object Text.UTF8Encoding $false
$port.ReadBufferSize = 1MB; $port.WriteTimeout = 3000; $port.DtrEnable = $true; $port.RtsEnable = $true
try { $port.Open() } catch {
    Write-Host "$com is in use. Close other windows that are connected to the clock." -ForegroundColor Yellow; exit 1 }
try {
    [Console]::TreatControlCAsInput = $true
    Write-Host "Connected ($com). You are root, so be careful. Close with Ctrl+Q or the window's X." -ForegroundColor Green
    $port.Write([string][char]3 + "`r"); Start-Sleep -Milliseconds 300; $null = $port.ReadExisting()
    $size = $Host.UI.RawUI.WindowSize
    $port.Write("stty sane rows $($size.Height) cols $($size.Width); export TERM=xterm-256color; cd; clear`r")
    if ($First) { Start-Sleep -Milliseconds 500; $port.Write("$First`r") }
    while ($true) {
        $busy = $false
        if ($port.BytesToRead) { [Console]::Write($port.ReadExisting()); $busy = $true }
        $out = ''
        while ([Console]::KeyAvailable) {
            $k = [Console]::ReadKey($true)
            if ($k.Key -eq 'Q' -and $k.Modifiers -eq 'Control') { return }
            $s = $keys["$($k.Key)"]
            $out += if ($s) { $s } elseif ($k.KeyChar -ne 0) { [string]$k.KeyChar } else { '' }
        }
        if ($out) {	# in small parts: a big paste would overrun the clock
            for ($i = 0; $i -lt $out.Length; $i += 64) { $port.Write($out.Substring($i, [Math]::Min(64, $out.Length - $i))) }
            $busy = $true
        }
        if (-not $busy) { Start-Sleep -Milliseconds 15 }
    }
} catch { Write-Host "`nThe connection ended: $($_.Exception.Message)" -ForegroundColor Yellow
} finally { [Console]::TreatControlCAsInput = $false; try { $port.Close() } catch {} }
