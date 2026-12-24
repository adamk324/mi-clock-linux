# Copy a file to the clock over its USB serial port.
#   powershell -ExecutionPolicy Bypass -File tools\push.ps1 out\kernel\clock-wifi /clock-wifi
param([Parameter(Mandatory)][string]$File, [Parameter(Mandatory)][string]$To, [string]$Mode = '755')
. "$PSScriptRoot\serial.ps1"
try { $clock = Open-Clock } catch { Write-Error $_.Exception.Message; exit 1 }
$bytes = [IO.File]::ReadAllBytes((Resolve-Path $File))
$sum = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($bytes)).Replace('-', '').ToLower()
$ms = New-Object IO.MemoryStream
$gz = New-Object IO.Compression.GZipStream $ms, ([IO.Compression.CompressionLevel]::Optimal)
$gz.Write($bytes, 0, $bytes.Length); $gz.Close()
$data = $ms.ToArray()
$block = 8192
$blocks = [int][Math]::Ceiling($data.Length / $block)
$last = $data.Length - ($blocks - 1) * $block
# Now and then a packet of 512 bytes gets lost on the way. So the clock confirms
# every block (k), or asks for it again (n), and nothing is sent before it does. That
# also means that no data is ever left over, which the clock's shell would run.
# Raw mode: in its line mode the terminal gets stuck on a lot of data.
$receive = "stty raw -echo; : > /tmp/push.gz; i=0; bad=0; echo RE''ADY; while [ `$i -lt $blocks ] && [ `$bad -lt 20 ]; do " +
    "s=$block; [ `$i -lt $($blocks - 1) ] || s=$last; timeout 1 head -c `$s > /tmp/push.b 2>/dev/null; " +
    "if [ `$(wc -c < /tmp/push.b) = `$s ]; then cat /tmp/push.b >> /tmp/push.gz; i=`$((i+1)); printf k; " +
    "else bad=`$((bad+1)); printf n; fi; done; stty sane; rm -f /tmp/push.b`r"
function Answer([int]$ms) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    while ($watch.ElapsedMilliseconds -lt $ms) {
        $t = $clock.TakeText()
        if ($t) { return $t }
        [Threading.Thread]::Sleep(0)
    }
    ''
}
$again = 0; $ok = $false
try {
    $clock.Port.WriteTimeout = 3000
    $clock.Write([string][char]3 + "`r"); Start-Sleep -Milliseconds 200; $null = $clock.TakeText()
    $clock.Write($receive)
    $text = ''; $end = (Get-Date).AddSeconds(5)
    while ($text -notmatch 'READY\r?\n' -and (Get-Date) -lt $end) { $text += $clock.TakeText(); Start-Sleep -Milliseconds 5 }
    if ($text -notmatch 'READY') { Write-Error 'The clock does not answer.'; exit 1 }
    for ($i = 0; $i -lt $blocks -and $again -lt 20;) {
        $clock.Write($data, $i * $block, $(if ($i -eq $blocks - 1) { $last } else { $block }))
        $t = Answer 4000
        if ($t -match 'k') { $i++ } elseif ($t -match 'n') { $again++ } else { break }
    }
    $ok = $i -eq $blocks
    Start-Sleep -Milliseconds 100; $null = $clock.TakeText()
} finally { $clock.Dispose() }
if (-not $ok) { Write-Error "The connection is too bad: stopped at block $i of $blocks."; exit 1 }
# Write a new file and move it over the old one, which may be running.
$q = "gunzip -c /tmp/push.gz > '$To.new' && chmod $Mode '$To.new' && mv '$To.new' '$To'; rm -f /tmp/push.gz; sha256sum < '$To'"
$got = & powershell -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\clock.ps1" $q -Seconds 60
if ("$got" -notmatch $sum) { Write-Error "The copy differs: $got"; exit 1 }
"$To`: $($bytes.Length) bytes, checksum matches$(if ($again) { ", $again blocks sent again" })"
