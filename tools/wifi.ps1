# Connect the clock to Wi-Fi. Asks for the network and its password, and sends them
# to the clock over the USB cable. Nothing is saved on the PC.
#   powershell -ExecutionPolicy Bypass -File tools\wifi.ps1
$ssid = Read-Host 'Network name'
$secure = Read-Host 'Password (empty for an open network)' -AsSecureString
$pass = [Runtime.InteropServices.Marshal]::PtrToStringBSTR([Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure))
$b = { param($s) [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($s)) }
Write-Host 'Connecting, up to a minute...'
& "$PSScriptRoot\clock.ps1" "/wifi-connect '$(& $b $ssid)' '$(& $b $pass)'" -Seconds 60
