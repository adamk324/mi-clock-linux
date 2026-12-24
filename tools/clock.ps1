# Run a command on the clock over its USB serial port (image 3) and print the output.
#   powershell -ExecutionPolicy Bypass -File tools\clock.ps1 "uname -a"
param([Parameter(Mandatory)][string]$Command, [int]$Seconds = 20)
$dev = Get-CimInstance Win32_PnPEntity -Filter "DeviceID LIKE 'USB%VID_1D6B&PID_0104%'" |
    Where-Object { $_.Name -match '\((COM\d+)\)' } | Select-Object -First 1
if (-not $dev) { Write-Error 'The clock is not on USB.'; exit 1 }
$null = $dev.Name -match '\((COM\d+)\)'
$port = New-Object IO.Ports.SerialPort $matches[1], 115200
$port.ReadBufferSize = 4MB; $port.DtrEnable = $true; $port.RtsEnable = $true; $port.WriteTimeout = 3000
$id = Get-Random -Minimum 100000 -Maximum 999999
try {
    $port.Open()
    # Ctrl-C ends whatever an interrupted command left behind.
    $port.Write([string][char]3 + "`r"); Start-Sleep -Milliseconds 200; $null = $port.ReadExisting()
    # The markers are split in the command, so its echo does not match them.
    $port.Write("`rstty -echo; echo 'BEG''IN$id'; $Command`recho 'E''ND$id' `$?; stty echo`r")
    $text = ''; $end = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $end -and $text -notmatch "END$id (\d+)") {
        $text += $port.ReadExisting(); Start-Sleep -Milliseconds 50
    }
} finally { $port.Close() }
$done = $text -match "(?s)BEGIN$id\r?\n(.*?)(/[^\r\n]* # (\x1b\[6n)?)?END$id (\d+)"
if (-not $done) { Write-Output $text; Write-Error 'No complete answer in time.'; exit 1 }
Write-Output $matches[1].TrimEnd()
exit [int]$matches[4]
