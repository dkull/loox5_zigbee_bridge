<#
.SYNOPSIS
Checks the built UF2 against the XIAO bootloader, then copies it over.

.DESCRIPTION
A running bridge restarts into its bootloader by itself.
If it does not answer, double-tap the reset button first.
Pass -CheckOnly to verify the image without touching the board.
#>
param(
    [string] $Image = '',
    [switch] $CheckOnly
)

$ErrorActionPreference = 'Stop'
# S140 v7 ends here; the app follows.
$looxAppStart = 0x27000
# The bootloader ignores blocks past this.
$looxWriteEnd = 0xEA000
$looxFamily = 0xADA52840L
$looxBoardId = 'Seeed_XIAO_nRF52840_Sense'
$looxSoftDevice = 'S140 version 7'

if (-not $Image) {
    $Image = Join-Path $PSScriptRoot '..\local\firmware\loox5-xiao-sense.uf2'
}
$looxBytes = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $Image).Path)
if ($looxBytes.Length -eq 0 -or $looxBytes.Length % 512) { throw 'Not a UF2 file.' }

$looxLow = [uint32]::MaxValue
$looxHigh = [uint32]0
for ($looxOffset = 0; $looxOffset -lt $looxBytes.Length; $looxOffset += 512) {
    $looxWords = 0, 4, 8, 12, 16, 28, 508 | ForEach-Object { [BitConverter]::ToUInt32($looxBytes, $looxOffset + $_) }
    $looxMagicStart, $looxMagicNext, $looxFlags, $looxAddress, $looxSize, $looxBlockFamily, $looxMagicEnd = $looxWords
    if ($looxMagicStart -ne 0x0A324655 -or $looxMagicNext -ne 0x9E5D5157L -or $looxMagicEnd -ne 0x0AB16F30) {
        throw "Bad UF2 block at offset $looxOffset."
    }
    if (-not ($looxFlags -band 0x2000) -or $looxBlockFamily -ne $looxFamily) {
        throw ('UF2 family is not 0x{0:X}.' -f $looxFamily)
    }
    $looxLow = [Math]::Min($looxLow, $looxAddress)
    $looxHigh = [Math]::Max($looxHigh, $looxAddress + $looxSize)
}
'Image spans 0x{0:X}-0x{1:X} ({2} KB).' -f $looxLow, $looxHigh, [Math]::Ceiling(($looxHigh - $looxLow) / 1KB)
if ($looxLow -ne $looxAppStart) { throw ('Image must start at 0x{0:X}.' -f $looxAppStart) }
if ($looxHigh -gt $looxWriteEnd) { throw ('Image runs past 0x{0:X}.' -f $looxWriteEnd) }
if ($CheckOnly) { return }

function Find-LooxDrive {
    @(Get-Volume | Where-Object { $_.DriveLetter -and (Test-Path "$($_.DriveLetter):\INFO_UF2.TXT") })
}

$looxDrives = @(Find-LooxDrive)
# A running bridge can restart itself.
for ($looxTry = 0; -not $looxDrives -and $looxTry -lt 40; $looxTry++) {
    try { & (Join-Path $PSScriptRoot '..\loox.ps1') bootloader -TimeoutSeconds 2 } catch { }
    Start-Sleep -Milliseconds 500
    $looxDrives = @(Find-LooxDrive)
}
if ($looxDrives.Count -ne 1) { throw "Found $($looxDrives.Count) UF2 drives. Double-tap reset." }
$looxDrive = "$($looxDrives[0].DriveLetter):\"
$looxInfo = Get-Content (Join-Path $looxDrive 'INFO_UF2.TXT') -Raw
if ($looxInfo -notmatch "Board-ID: $looxBoardId\b" -or $looxInfo -notmatch "SoftDevice: $looxSoftDevice") {
    throw "The drive $looxDrive is not the expected XIAO."
}

$looxCopies = 3
for ($looxCopy = 1; $looxCopy -le $looxCopies; $looxCopy++) {
    try {
        Copy-Item -LiteralPath $Image -Destination (Join-Path $looxDrive 'loox5.uf2')
        break
    } catch {
        # A freshly mounted drive can drop a copy.
        Start-Sleep -Seconds 2
        # The bootloader leaves once it has the image.
        if (-not (Find-LooxDrive)) { break }
        if ($looxCopy -eq $looxCopies) { throw }
    }
}
"Copied to $looxDrive. The board restarts by itself."
