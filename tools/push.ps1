# Copy a file to the clock over its USB serial port.
#   powershell -ExecutionPolicy Bypass -File tools\push.ps1 out\kernel\clock-wifi /clock-wifi
param([Parameter(Mandatory)][string]$File, [Parameter(Mandatory)][string]$To, [string]$Mode = '755')
$dev = Get-CimInstance Win32_PnPEntity -Filter "DeviceID LIKE 'USB%VID_1D6B&PID_0104%'" |
    Where-Object { $_.Name -match '\((COM\d+)\)' } | Select-Object -First 1
if (-not $dev) { Write-Error 'The clock is not on USB.'; exit 1 }
$null = $dev.Name -match '\((COM\d+)\)'; $com = $matches[1]
$bytes = [IO.File]::ReadAllBytes((Resolve-Path $File))
$sum = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($bytes)).Replace('-', '').ToLower()
$ms = New-Object IO.MemoryStream
$gz = New-Object IO.Compression.GZipStream $ms, ([IO.Compression.CompressionLevel]::Optimal)
$gz.Write($bytes, 0, $bytes.Length); $gz.Close()
$text = [Convert]::ToBase64String($ms.ToArray(), 'InsertLineBreaks').Replace("`r`n", "`n") + "`n"
$port = New-Object IO.Ports.SerialPort $com, 115200
$port.DtrEnable = $true; $port.RtsEnable = $true; $port.WriteTimeout = 20000
try {
    $port.Open()
    # Read by a program, not by the shell: its line editor is slow and echoes.
    $port.Write([string][char]3 + "`r"); Start-Sleep -Milliseconds 200
    $port.Write("`rstty -echo; head -c $($text.Length) > /tmp/push.b64; stty echo`r"); Start-Sleep -Milliseconds 700
    for ($i = 0; $i -lt $text.Length; $i += 2048) {
        $port.Write($text.Substring($i, [Math]::Min(2048, $text.Length - $i))); $null = $port.ReadExisting()
    }
    Start-Sleep -Milliseconds 500; $null = $port.ReadExisting()
} finally { $port.Close() }
# Write a new file and move it over the old one, which may be running.
$q = "base64 -d /tmp/push.b64 | gunzip -c > '$To.new' && chmod $Mode '$To.new' && mv '$To.new' '$To'; rm /tmp/push.b64; sha256sum < '$To'"
$got = & powershell -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\clock.ps1" $q
if ("$got" -notmatch $sum) { Write-Error "The copy differs: $got"; exit 1 }
"$To`: $($bytes.Length) bytes, checksum matches"
