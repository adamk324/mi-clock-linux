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
$data = $ms.ToArray()
$limit = 10 + [int]($data.Length / 500KB)	# seconds; ends a transfer that got stuck
$port = New-Object IO.Ports.SerialPort $com, 115200
$port.DtrEnable = $true; $port.RtsEnable = $true; $port.WriteTimeout = 1000 * $limit
try {
    $port.Open()
    $port.Write([string][char]3 + "`r"); Start-Sleep -Milliseconds 200; $null = $port.ReadExisting()
    # Raw mode: in its line mode the terminal gets stuck on a lot of data. The word
    # is split in the command, so its echo does not match.
    $port.Write("stty raw -echo; echo RE''ADY; timeout $limit head -c $($data.Length) > /tmp/push.gz; stty sane`r")
    $text = ''; $end = (Get-Date).AddSeconds(5)
    while ($text -notmatch 'READY' -and (Get-Date) -lt $end) { $text += $port.ReadExisting(); Start-Sleep -Milliseconds 10 }
    if ($text -notmatch 'READY') { Write-Error 'The clock does not answer.'; exit 1 }
    for ($i = 0; $i -lt $data.Length; $i += 16384) { $port.Write($data, $i, [Math]::Min(16384, $data.Length - $i)) }
    Start-Sleep -Milliseconds 300; $null = $port.ReadExisting()
} finally { $port.Close() }
# Write a new file and move it over the old one, which may be running.
$q = "gunzip -c /tmp/push.gz > '$To.new' && chmod $Mode '$To.new' && mv '$To.new' '$To'; rm -f /tmp/push.gz; sha256sum < '$To'"
$got = & powershell -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\clock.ps1" $q -Seconds $limit
if ("$got" -notmatch $sum) { Write-Error "The copy differs: $got"; exit 1 }
"$To`: $($bytes.Length) bytes, checksum matches"
