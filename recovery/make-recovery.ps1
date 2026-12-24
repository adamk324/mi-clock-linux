# Makes a Linux image for the clock's recovery partition from recovery.gz, which is next to
# this file, and a backup of your own clock's recovery partition. The bootloader wants a few
# parts of Xiaomi's image; they are not in the download. Nothing is sent anywhere, and the
# backup is only read. boot/clock-boot.c and tools/mkboot.py do the same.
param([string]$Backup, [string]$Out)
$ErrorActionPreference = 'Stop'
function Stop-With($text) { Write-Host "`n$text" -ForegroundColor Yellow; exit 1 }
$payloadFile = Join-Path $PSScriptRoot 'recovery.gz'
if (-not (Test-Path $payloadFile)) { Stop-With 'recovery.gz is missing. Unpack the whole download into one folder first.' }
if (-not $Backup) {
    Write-Host 'Drag the backup of your clock''s RECOVERY partition (16 MB) into this window and press Enter.'
    $Backup = (Read-Host 'Backup').Trim().Trim('"').Trim("'")
}
if (-not (Test-Path -LiteralPath $Backup -PathType Leaf)) { Stop-With "There is no file $Backup" }
$old = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $Backup).ProviderPath)
$payload = [IO.File]::ReadAllBytes($payloadFile)

function U32($at) { [long][BitConverter]::ToUInt32($old, $at) }
if ($old.Length -lt 4096 -or [Text.Encoding]::ASCII.GetString($old, 0, 8) -ne 'ANDROID!' -or (U32 40) -ne 2) {
    Stop-With 'This is not a backup of the recovery partition: it is no Android boot image of version 2.' }
$page = U32 36; if ($page -ne 2048) { Stop-With "Unexpected page size $page" }
function Pad($n) { [long]([Math]::Ceiling($n / $page) * $page) }
$at = $page + (Pad (U32 8)) + (Pad (U32 16)) + (Pad (U32 24))
$overlaySize = U32 1632; $treeSize = U32 1648
if ($overlaySize -eq 0) { Stop-With 'This looks like the BOOT partition. Please use the backup of the RECOVERY partition.' }
if ($at + (Pad $overlaySize) + $treeSize -gt $old.Length) { Stop-With 'The backup is not complete.' }
$overlay = New-Object byte[] $overlaySize; [Array]::Copy($old, $at, $overlay, 0, $overlaySize)
$tree = New-Object byte[] $treeSize; [Array]::Copy($old, $at + (Pad $overlaySize), $tree, 0, $treeSize)
if ([Text.Encoding]::ASCII.GetString($tree).IndexOf('mediatek,mt8167') -lt 0) {
    Stop-With 'This backup is not from a Mi Smart Clock (X04G) or another MT8167 device. Do not use it.' }

# The bootloader wants to see some ramdisk; Linux has its own in the payload. An empty archive:
$ramdisk = New-Object byte[] $page
$empty = [byte[]](0x1f,0x8b,8,0,0,0,0,0,0,3) + (& {
    $m = New-Object IO.MemoryStream; $d = New-Object IO.Compression.DeflateStream $m, ([IO.Compression.CompressionMode]::Compress), $true
    $cpio = [Text.Encoding]::ASCII.GetBytes('070701' + ('0' * 8) * 4 + '00000001' + ('0' * 8) * 6 + '0000000B' + '00000000' + 'TRAILER!!!') + (New-Object byte[] 4)
    $d.Write($cpio, 0, $cpio.Length); $d.Dispose(); $m.ToArray()
    # the CRC and the length, which gzip has at the end
    $crc = [uint32]::MaxValue; foreach ($b in $cpio) { $crc = $crc -bxor $b; 1..8 | ForEach-Object { $crc = if ($crc -band 1) { ($crc -shr 1) -bxor 0xEDB88320L } else { $crc -shr 1 } } }
    [BitConverter]::GetBytes([uint32]($crc -bxor [uint32]::MaxValue)); [BitConverter]::GetBytes([uint32]$cpio.Length) })
[Array]::Copy([byte[]]$empty, $ramdisk, $empty.Length)

$parts = $payload, $ramdisk, (New-Object byte[] 0), $overlay, $tree
$sha = [Security.Cryptography.SHA1]::Create()
foreach ($p in $parts) { $null = $sha.TransformBlock($p, 0, $p.Length, $null, 0); $n = [BitConverter]::GetBytes([uint32]$p.Length); $null = $sha.TransformBlock($n, 0, 4, $null, 0) }
$null = $sha.TransformFinalBlock((New-Object byte[] 0), 0, 0)

$head = New-Object byte[] $page
[Array]::Copy($old, 0, $head, 0, 48)
function Put($at, $value, $bytes = 4) { [Array]::Copy([BitConverter]::GetBytes([uint64]$value), 0, $head, $at, $bytes) }
Put 8 $payload.Length; Put 12 0x40080000; Put 16 $ramdisk.Length; Put 24 0
$line = [Text.Encoding]::ASCII.GetBytes('bootopt=64S3,32N2,64N2'); [Array]::Copy($line, 0, $head, 64, $line.Length)
[Array]::Copy($sha.Hash, 0, $head, 576, 20)
Put 1632 $overlaySize; Put 1636 ($page + (Pad $payload.Length) + $ramdisk.Length) 8; Put 1644 1660; Put 1648 $treeSize
[Array]::Copy($old, 32, $head, 1652, 4)     # the tree's address: that of the tags, as in the original

$file = New-Object IO.MemoryStream
foreach ($p in (, $head) + $parts) { $file.Write($p, 0, $p.Length); $rest = (Pad $p.Length) - $p.Length; if ($rest) { $file.Write((New-Object byte[] $rest), 0, $rest) } }
if ($file.Length -gt 16MB) { Stop-With 'The image is too big for the partition.' }
if (-not $Out) { $Out = Join-Path $PSScriptRoot 'recovery-linux.img' }
[IO.File]::WriteAllBytes($Out, $file.ToArray())
Write-Host "`nDone: $Out ($($file.Length) bytes)" -ForegroundColor Green
Write-Host "`nWith the clock in fastboot mode:`n  fastboot flash recovery recovery-linux.img`nKeep your backup: it is the way back."
