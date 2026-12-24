# Run a command on the clock over its USB serial port (image 3) and print the output.
#   powershell -ExecutionPolicy Bypass -File tools\clock.ps1 "uname -a"
param([Parameter(Mandatory)][string]$Command, [int]$Seconds = 20)
. "$PSScriptRoot\serial.ps1"
try { $clock = Open-Clock } catch { Write-Error $_.Exception.Message; exit 1 }
$id = Get-Random -Minimum 100000 -Maximum 999999
try {
    $clock.Port.WriteTimeout = 3000
    # Ctrl-C ends whatever an interrupted command left behind.
    $clock.Write([string][char]3 + "`r"); Start-Sleep -Milliseconds 200; $null = $clock.TakeText()
    # The markers are split in the command, so its echo does not match them.
    $clock.Write("`rstty -echo; echo 'BEG''IN$id'; $Command`recho 'E''ND$id' `$?; stty echo`r")
    $text = New-Object Text.StringBuilder; $tail = ''; $end = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $end -and $tail -notmatch "END$id \d+\s" -and -not $clock.Error) {
        $new = $clock.TakeText()
        if ($new) {
            $null = $text.Append($new); $tail += $new
            if ($tail.Length -gt 200) { $tail = $tail.Substring($tail.Length - 200) }
        } else { Start-Sleep -Milliseconds 10 }
    }
} finally { $clock.Dispose() }
$text = $text.ToString()
$done = $text -match "(?s)BEGIN$id\r?\n(.*?)(/[^\r\n]* # (\x1b\[6n)?)?END$id (\d+)"
if (-not $done) { Write-Output $text; Write-Error 'No complete answer in time.'; exit 1 }
Write-Output $matches[1].TrimEnd()
exit [int]$matches[4]
