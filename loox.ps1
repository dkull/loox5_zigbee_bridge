<#
.SYNOPSIS
Sends one command to the Loox5 bridge over USB serial.

.EXAMPLE
.\loox.ps1 50

.EXAMPLE
.\loox.ps1 off -Port COM12

.EXAMPLE
.\loox.ps1 scene recall 1 2
#>
param(
    # Further words join the command.
    [Parameter(Mandatory, Position = 0, ValueFromRemainingArguments)]
    [string[]] $Command,
    [string] $Port = '',
    [int] $TimeoutSeconds = 30
)

$ErrorActionPreference = 'Stop'
# The bridge answers from this log module.
$looxReply = 'loox_bridge:'
# Silence that ends an answer.
$looxQuietMs = 300

if (-not $Port) {
    $looxPorts = @(Get-CimInstance Win32_SerialPort | Where-Object PNPDeviceID -like 'USB\*')
    if ($looxPorts.Count -ne 1) {
        throw "Found $($looxPorts.Count) USB serial ports. Pass -Port."
    }
    $Port = $looxPorts[0].DeviceID
}

$looxSerial = [System.IO.Ports.SerialPort]::new($Port, 115200)
$looxSerial.DtrEnable = $true
$looxSerial.Open()
try {
    # Drop log lines queued before this command.
    Start-Sleep -Milliseconds 300
    $looxSerial.DiscardInBuffer()
    $looxSerial.Write("$($Command -join ' ')`r")

    $looxText = ''
    $looxDeadline = (Get-Date).AddSeconds($TimeoutSeconds)
    $looxQuiet = [Diagnostics.Stopwatch]::StartNew()
    # A list answers in several lines.
    while ($looxText -notmatch "$([regex]::Escape($looxReply)).*\n" -or $looxQuiet.ElapsedMilliseconds -lt $looxQuietMs) {
        if ((Get-Date) -gt $looxDeadline) {
            if ($looxText -match [regex]::Escape($looxReply)) { break }
            throw "No answer from the bridge on $Port."
        }
        Start-Sleep -Milliseconds 100
        $looxChunk = $looxSerial.ReadExisting()
        if ($looxChunk) { Write-Host -NoNewline $looxChunk; $looxQuiet.Restart() }
        $looxText += $looxChunk
    }
} finally {
    $looxSerial.Close()
}
