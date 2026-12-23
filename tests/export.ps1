<#
.SYNOPSIS
    Exercises the non-interactive WebP export switch of the browser.
.DESCRIPTION
    Runs "SentinelBrowserLITE.exe --webp <input.png> <output.webp> [max-edge-pixels]"
    and checks the contract: exit code 0 on success and non-zero on every rejection,
    no window, the destination is never overwritten, the input PNG is never touched,
    dimensions preserve aspect and respect the cap (default 1280, allowed 1..1536),
    small inputs are never upscaled, and no stray files appear next to the output.

    Scratch PNGs are built with System.Drawing in a unique temporary directory whose
    name carries Unicode characters and spaces, so the whole path is exercised. WebP
    dimensions are read from the RIFF container (VP8X canvas, or the VP8 / VP8L frame
    header) rather than trusting the encoder that produced the file.

    Every child process is bounded by an explicit timeout and its tree is killed when
    that expires. Arguments go through ProcessStartInfo.ArgumentList, never a shell.
.PARAMETER Exe
    Path to SentinelBrowserLITE.exe. Defaults to the debug build next to this script.
.PARAMETER TimeoutSeconds
    Upper bound for one export invocation. A run that exceeds it is killed and fails.
.EXAMPLE
    pwsh -File tests/export.ps1 -Exe build-release/SentinelBrowserLITE.exe
#>
#requires -Version 7.0
[CmdletBinding()]
param(
    [string]$Exe = "$PSScriptRoot/../build-release/SentinelBrowserLITE.exe",
    [ValidateRange(5, 300)][int]$TimeoutSeconds = 60
)
$ErrorActionPreference = 'Stop'

if (!(Test-Path -LiteralPath $Exe)) { throw 'Browser executable is missing.' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
if ($TimeoutSeconds -lt 5) { throw 'Timeout must allow the export to finish.' }

try { Add-Type -AssemblyName System.Drawing -ErrorAction Stop }
catch { throw "System.Drawing is required to build the PNG fixtures: $($_.Exception.Message)" }

$script:Checks = 0

function Assert-True([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw "Assertion failed: $Message" }
    $script:Checks++
}

# Mirrors fit_within() in src/image.cpp: cap the long edge, round half up, minimum 1,
# and leave anything already inside the cap at its original size.
function Get-ExpectedDims([int]$Width, [int]$Height, [int]$MaxEdge) {
    if ($Width -le $MaxEdge -and $Height -le $MaxEdge) { return @($Width, $Height) }
    $round = {
        param([long]$Numerator, [long]$Denominator)
        [int][Math]::Max(1, [long][Math]::Floor(($Numerator + [Math]::Floor($Denominator / 2)) / $Denominator))
    }
    if ($Width -ge $Height) {
        return @($MaxEdge, (& $round ([long]$Height * $MaxEdge) $Width))
    }
    return @((& $round ([long]$Width * $MaxEdge) $Height), $MaxEdge)
}

function New-TestPng {
    param([string]$Path, [int]$Width, [int]$Height, [switch]$WithAlpha)

    $bitmap = [System.Drawing.Bitmap]::new($Width, $Height, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    try {
        $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
        try {
            $graphics.Clear([System.Drawing.Color]::Transparent)
            $inset = [int][Math]::Max(1, [Math]::Min($Width, $Height) / 8)
            $inner = [System.Drawing.Rectangle]::new(
                $inset, $inset, [Math]::Max(1, $Width - 2 * $inset), [Math]::Max(1, $Height - 2 * $inset))
            $gradient = [System.Drawing.Drawing2D.LinearGradientBrush]::new(
                $inner,
                [System.Drawing.Color]::FromArgb(255, 210, 90, 40),
                [System.Drawing.Color]::FromArgb(255, 20, 120, 200),
                [single]45)
            try { $graphics.FillRectangle($gradient, $inner) } finally { $gradient.Dispose() }

            # Opaque fixtures cover the frame so the encoder can emit a simple VP8
            # stream; -WithAlpha leaves the corners transparent, which forces VP8X.
            if (!$WithAlpha) {
                $border = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(255, 24, 32, 40))
                try {
                    $graphics.FillRectangle($border, 0, 0, $Width, $inset)
                    $graphics.FillRectangle($border, 0, $Height - $inset, $Width, $inset)
                    $graphics.FillRectangle($border, 0, 0, $inset, $Height)
                    $graphics.FillRectangle($border, $Width - $inset, 0, $inset, $Height)
                } finally { $border.Dispose() }
            }

            $dot = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(255, 245, 245, 230))
            try {
                $radius = [int][Math]::Max(1, [Math]::Min($Width, $Height) / 10)
                $graphics.FillEllipse($dot, [int]($Width / 2 - $radius), [int]($Height / 2 - $radius),
                    2 * $radius, 2 * $radius)
            } finally { $dot.Dispose() }
        } finally { $graphics.Dispose() }
        $bitmap.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png)
    } finally { $bitmap.Dispose() }

    $length = (Get-Item -LiteralPath $Path).Length
    if ($length -le 64) { throw "PNG fixture $Path is implausibly small ($length bytes)." }
    return $length
}

function Get-Sha256([string]$Path) {
    $stream = [IO.File]::Open($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read,
        [IO.FileShare]::ReadWrite)
    try {
        $sha = [Security.Cryptography.SHA256]::Create()
        try { return [Convert]::ToHexString($sha.ComputeHash($stream)) } finally { $sha.Dispose() }
    } finally { $stream.Dispose() }
}

function Read-UInt32LE([byte[]]$Bytes, [int]$Offset) {
    return ([long]$Bytes[$Offset]) -bor
           ([long]$Bytes[$Offset + 1] -shl 8) -bor
           ([long]$Bytes[$Offset + 2] -shl 16) -bor
           ([long]$Bytes[$Offset + 3] -shl 24)
}

# Reads the canvas size out of the RIFF container. There is no need for a WebP codec
# here: VP8X stores the canvas, and the first frame header stores its own size, which
# must agree. Truncated or size-inconsistent files fail instead of passing silently.
function Read-WebpSize([string]$Path) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -lt 12) { throw "WebP file $Path is shorter than a RIFF header." }
    if ([Text.Encoding]::ASCII.GetString($bytes, 0, 4) -ne 'RIFF' -or
        [Text.Encoding]::ASCII.GetString($bytes, 8, 4) -ne 'WEBP') {
        throw "WebP file $Path does not carry the RIFF/WEBP tags."
    }
    $riffSize = Read-UInt32LE $bytes 4
    if ($riffSize + 8 -ne $bytes.Length) {
        throw "WebP file $Path declares $riffSize payload bytes but holds $($bytes.Length)."
    }

    $chunks = [Collections.Generic.List[string]]::new()
    $canvasWidth = 0; $canvasHeight = 0; $frameWidth = 0; $frameHeight = 0
    $position = 12
    while ($position -lt $bytes.Length) {
        if ($position + 8 -gt $bytes.Length) { throw "WebP chunk header at $position overruns the file." }
        $fourcc = [Text.Encoding]::ASCII.GetString($bytes, $position, 4)
        $size = [int](Read-UInt32LE $bytes ($position + 4))
        $start = $position + 8
        if ($size -lt 0 -or $start + $size -gt $bytes.Length) {
            throw "WebP chunk '$fourcc' at $position overruns the file."
        }
        $chunks.Add($fourcc.Trim())
        switch -CaseSensitive ($fourcc) {
            'VP8X' {
                if ($size -lt 10) { throw 'VP8X payload is too short.' }
                $canvasWidth = 1 + [int]$bytes[$start + 4] + ([int]$bytes[$start + 5] -shl 8) +
                               ([int]$bytes[$start + 6] -shl 16)
                $canvasHeight = 1 + [int]$bytes[$start + 7] + ([int]$bytes[$start + 8] -shl 8) +
                                ([int]$bytes[$start + 9] -shl 16)
            }
            'VP8 ' {
                if ($size -lt 10) { throw 'VP8 payload is too short.' }
                if ($bytes[$start + 3] -ne 0x9d -or $bytes[$start + 4] -ne 0x01 -or
                    $bytes[$start + 5] -ne 0x2a) {
                    throw 'VP8 frame start code is missing.'
                }
                $frameWidth = (([int]$bytes[$start + 6]) -bor (([int]$bytes[$start + 7]) -shl 8)) -band 0x3fff
                $frameHeight = (([int]$bytes[$start + 8]) -bor (([int]$bytes[$start + 9]) -shl 8)) -band 0x3fff
            }
            'VP8L' {
                if ($size -lt 5) { throw 'VP8L payload is too short.' }
                if ($bytes[$start] -ne 0x2f) { throw 'VP8L signature is missing.' }
                $bits = ([long]$bytes[$start + 1]) -bor ([long]$bytes[$start + 2] -shl 8) -bor
                        ([long]$bytes[$start + 3] -shl 16) -bor ([long]$bytes[$start + 4] -shl 24)
                $frameWidth = 1 + [int]($bits -band 0x3fff)
                $frameHeight = 1 + [int](($bits -shr 14) -band 0x3fff)
            }
            'ANIM' { throw 'Animated WebP output is not expected from a single PNG.' }
        }
        $position = $start + $size + ($size -band 1)
    }

    if ($canvasWidth -gt 0 -or $canvasHeight -gt 0) {
        Assert-True ($canvasWidth -gt 0 -and $canvasHeight -gt 0) 'VP8X canvas is not a valid size.'
        if ($frameWidth -gt 0) {
            Assert-True ($frameWidth -eq $canvasWidth -and $frameHeight -eq $canvasHeight) `
                "VP8X canvas ${canvasWidth}x${canvasHeight} disagrees with frame ${frameWidth}x${frameHeight}."
        }
        $width = $canvasWidth; $height = $canvasHeight
    } elseif ($frameWidth -gt 0) {
        $width = $frameWidth; $height = $frameHeight
    } else {
        throw "WebP file $Path holds no VP8X, VP8 or VP8L image chunk."
    }

    return [pscustomobject]@{
        Width  = $width
        Height = $height
        Format = ($chunks -join '+')
        Bytes  = $bytes.Length
    }
}

function Invoke-Export([string]$Label, [string[]]$Arguments) {
    $startInfo = [Diagnostics.ProcessStartInfo]::new($Exe)
    foreach ($argument in $Arguments) { $startInfo.ArgumentList.Add($argument) }
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    $startInfo.WorkingDirectory = $script:Scratch

    $process = [Diagnostics.Process]::new()
    $process.StartInfo = $startInfo
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $window = [IntPtr]::Zero
    try {
        if (!$process.Start()) { throw "Could not start the executable for '$Label'." }
        while (!$process.WaitForExit(50)) {
            if ($window -eq [IntPtr]::Zero) {
                try { $process.Refresh(); $window = $process.MainWindowHandle } catch { }
            }
            if ($watch.ElapsedMilliseconds -gt $TimeoutSeconds * 1000) {
                throw "'$Label' did not finish within $TimeoutSeconds s; the export must be non-interactive."
            }
        }
        $process.WaitForExit()
        return [pscustomobject]@{
            Label       = $Label
            ExitCode    = $process.ExitCode
            Milliseconds = $watch.ElapsedMilliseconds
            Window      = $window
        }
    } finally {
        try {
            if (!$process.HasExited) {
                try { $process.Kill($true) } catch { }
                try { [void]$process.WaitForExit(4000) } catch { }
            }
        } catch { }
        $process.Dispose()
    }
}

function Assert-NoWindow($Result) {
    Assert-True ($Result.Window -eq [IntPtr]::Zero) "'$($Result.Label)' opened a window; the switch must stay non-interactive."
}

function Assert-OutputTree([string]$Label) {
    $actual = @(Get-ChildItem -LiteralPath $script:OutDir -Force | ForEach-Object { $_.Name } | Sort-Object)
    $wanted = @($script:ExpectedOutputs | Sort-Object)
    Assert-True (($actual -join '|') -ceq ($wanted -join '|')) `
        "'$Label' left ($($actual -join ', ')) in the output directory instead of ($($wanted -join ', '))."
}

function Assert-InputsUnchanged([string]$Label) {
    foreach ($entry in $script:InputHashes.GetEnumerator()) {
        Assert-True ((Get-Sha256 $entry.Key) -ceq $entry.Value) "'$Label' modified the input $($entry.Key)."
    }
}

function Assert-ExportSucceeds {
    param(
        [string]$Label, [string]$Source, [string]$Destination, [int[]]$MaxEdge,
        [int]$ExpectedWidth, [int]$ExpectedHeight
    )
    # $Input and $Output are automatic variables, so the paths use names of their own.
    [string[]]$arguments = @('--webp', $Source, $Destination)
    if ($MaxEdge.Count -gt 0) { $arguments += [string]$MaxEdge[0] }

    $result = Invoke-Export $Label $arguments
    Assert-NoWindow $result
    Assert-True ($result.ExitCode -eq 0) "'$Label' failed with exit code $($result.ExitCode) instead of 0."
    Assert-True (Test-Path -LiteralPath $Destination) "'$Label' produced no file."

    $size = Read-WebpSize $Destination
    Assert-True ($size.Width -eq $ExpectedWidth -and $size.Height -eq $ExpectedHeight) `
        "'$Label' produced $($size.Width)x$($size.Height) instead of ${ExpectedWidth}x${ExpectedHeight}."
    Assert-True ($size.Bytes -gt 32) "'$Label' produced an implausibly small WebP ($($size.Bytes) bytes)."

    $script:ExpectedOutputs.Add([IO.Path]::GetFileName($Destination))
    Assert-OutputTree $Label
    Assert-InputsUnchanged $Label
    Write-Host ("  {0}: {1}x{2} in {3} ms ({4} bytes, {5})" -f $Label,
        $size.Width, $size.Height, $result.Milliseconds, $size.Bytes, $size.Format)
}

function Assert-ExportFails([string]$Label, [string[]]$Arguments) {
    $result = Invoke-Export $Label $Arguments
    Assert-NoWindow $result
    Assert-True ($result.ExitCode -ne 0) "'$Label' exited 0 but the export should have been rejected."
    Assert-OutputTree $Label
    Assert-InputsUnchanged $Label
    Write-Host ("  {0}: rejected with exit code {1} in {2} ms" -f $Label,
        $result.ExitCode, $result.Milliseconds)
}

# A unique directory so parallel runs cannot collide, deliberately with spaces and
# non-ASCII characters. Reconciled before use and removed only if it still looks
# exactly like the directory this run created.
$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$script:Scratch = Join-Path $tempRoot "Sbl-webp-$([guid]::NewGuid())"
if (Test-Path -LiteralPath $script:Scratch) { throw "Scratch directory already exists: $($script:Scratch)" }
New-Item -ItemType Directory -Path $script:Scratch | Out-Null

$inputDir = Join-Path $script:Scratch 'Quell Bilder – Ünïcode 测试'
$script:OutDir = Join-Path $script:Scratch 'Ziel Pfad mit Leerzeichen – Ünïcode 测试'
New-Item -ItemType Directory -Path $inputDir, $script:OutDir | Out-Null

$script:ExpectedOutputs = [Collections.Generic.List[string]]::new()
$script:InputHashes = @{}
$failure = $null
$cleanupFailure = $null

try {
    $widePng = Join-Path $inputDir 'Breites Bild – Ünïcode 测试.png'
    $tallPng = Join-Path $inputDir 'Hohes Bild – Ünïcode 测试.png'
    $cappedPng = Join-Path $inputDir 'Großes Bild – Ünïcode 测试.png'
    $smallPng = Join-Path $inputDir 'Kleines Bild – Ünïcode 测试.png'
    $alphaPng = Join-Path $inputDir 'Transparent – Ünïcode 测试.png'

    Write-Host 'Building PNG fixtures...'
    [void](New-TestPng -Path $widePng -Width 2400 -Height 1600)
    [void](New-TestPng -Path $tallPng -Width 1600 -Height 2400)
    [void](New-TestPng -Path $cappedPng -Width 3000 -Height 2000)
    [void](New-TestPng -Path $smallPng -Width 80 -Height 48)
    [void](New-TestPng -Path $alphaPng -Width 640 -Height 480 -WithAlpha)

    $truncatedPng = Join-Path $inputDir 'Abgeschnitten – Ünïcode 测试.png'
    $wideBytes = [IO.File]::ReadAllBytes($widePng)
    [IO.File]::WriteAllBytes($truncatedPng, [byte[]]$wideBytes[0..39])
    $junkPng = Join-Path $inputDir 'Kein PNG – Ünïcode 测试.png'
    [IO.File]::WriteAllBytes($junkPng, [Text.Encoding]::UTF8.GetBytes("not a png at all`n"))

    foreach ($fixture in @($widePng, $tallPng, $cappedPng, $smallPng, $alphaPng, $truncatedPng, $junkPng)) {
        $script:InputHashes[$fixture] = Get-Sha256 $fixture
    }

    Write-Host 'Running export checks...'
    $wideOut = Join-Path $script:OutDir 'Breit – Ergebnis 测试.webp'
    Assert-ExportSucceeds -Label 'wide default cap' -Source $widePng -Destination $wideOut -MaxEdge @() `
        -ExpectedWidth 1280 -ExpectedHeight 853
    # The default must be exactly 1280, not "some value below 1536".
    $defaultSize = Read-WebpSize $wideOut
    Assert-True ($defaultSize.Width -eq 1280) "The default cap did not produce a 1280 px long edge ($($defaultSize.Width))."
    $aspect = [double]$defaultSize.Width / $defaultSize.Height
    $sourceAspect = 2400.0 / 1600.0
    Assert-True ([Math]::Abs($aspect - $sourceAspect) -lt 0.01) "Default export changed the 3:2 aspect ($aspect)."

    $wideOut600 = Join-Path $script:OutDir 'Breit 600 – Ergebnis 测试.webp'
    Assert-ExportSucceeds -Label 'wide cap 600' -Source $widePng -Destination $wideOut600 -MaxEdge @(600) `
        -ExpectedWidth 600 -ExpectedHeight 400

    $tallOut = Join-Path $script:OutDir 'Hoch 1000 – Ergebnis 测试.webp'
    Assert-ExportSucceeds -Label 'portrait cap 1000' -Source $tallPng -Destination $tallOut -MaxEdge @(1000) `
        -ExpectedWidth 667 -ExpectedHeight 1000

    $cappedOut = Join-Path $script:OutDir 'Groß 1536 – Ergebnis 测试.webp'
    Assert-ExportSucceeds -Label 'upper bound 1536' -Source $cappedPng -Destination $cappedOut -MaxEdge @(1536) `
        -ExpectedWidth 1536 -ExpectedHeight 1024

    $smallOut = Join-Path $script:OutDir 'Klein – Ergebnis 测试.webp'
    Assert-ExportSucceeds -Label 'small input not upscaled' -Source $smallPng -Destination $smallOut -MaxEdge @() `
        -ExpectedWidth 80 -ExpectedHeight 48

    $smallOut1 = Join-Path $script:OutDir 'Klein 1px – Ergebnis 测试.webp'
    Assert-ExportSucceeds -Label 'lower bound 1' -Source $smallPng -Destination $smallOut1 -MaxEdge @(1) `
        -ExpectedWidth 1 -ExpectedHeight 1

    $alphaOut = Join-Path $script:OutDir 'Transparent 320 – Ergebnis 测试.webp'
    Assert-ExportSucceeds -Label 'transparent cap 320' -Source $alphaPng -Destination $alphaOut -MaxEdge @(320) `
        -ExpectedWidth 320 -ExpectedHeight 240
    $alphaSize = Read-WebpSize $alphaOut
    Assert-True ($alphaSize.Format -match 'VP8X') "A transparent PNG produced a plain WebP ($($alphaSize.Format)); the alpha path is untested."

    Assert-ExportFails -Label 'max edge 1537' -Arguments @('--webp', $widePng,
        (Join-Path $script:OutDir 'Über 1536 – verworfen.webp'), '1537')
    Assert-ExportFails -Label 'max edge 0' -Arguments @('--webp', $widePng,
        (Join-Path $script:OutDir 'Null – verworfen.webp'), '0')
    Assert-ExportFails -Label 'max edge not numeric' -Arguments @('--webp', $widePng,
        (Join-Path $script:OutDir 'Text – verworfen.webp'), 'breit')
    Assert-ExportFails -Label 'truncated png' -Arguments @('--webp', $truncatedPng,
        (Join-Path $script:OutDir 'Abgeschnitten – verworfen.webp'))
    Assert-ExportFails -Label 'not a png' -Arguments @('--webp', $junkPng,
        (Join-Path $script:OutDir 'Kein PNG – verworfen.webp'))
    Assert-ExportFails -Label 'missing input' -Arguments @('--webp',
        (Join-Path $inputDir 'Fehlt – Ünïcode 测试.png'),
        (Join-Path $script:OutDir 'Fehlt – verworfen.webp'))

    # An existing destination is never replaced, even for an otherwise valid export.
    $occupied = Join-Path $script:OutDir 'Belegt – Ergebnis 测试.webp'
    $sentinel = [Text.Encoding]::UTF8.GetBytes('keep this existing file')
    [IO.File]::WriteAllBytes($occupied, $sentinel)
    $occupiedHash = Get-Sha256 $occupied
    $script:ExpectedOutputs.Add([IO.Path]::GetFileName($occupied))
    $result = Invoke-Export 'existing destination' @('--webp', $widePng, $occupied, '640')
    Assert-NoWindow $result
    Assert-True ($result.ExitCode -ne 0) "'existing destination' exited 0 although the output already exists."
    Assert-True ((Get-Sha256 $occupied) -ceq $occupiedHash) "'existing destination' overwrote the existing file."
    Assert-True (([IO.File]::ReadAllBytes($occupied).Length) -eq $sentinel.Length) `
        "'existing destination' changed the length of the existing file."
    Assert-OutputTree 'existing destination'
    Assert-InputsUnchanged 'existing destination'
    Write-Host ("  existing destination: refused with exit code {0}" -f $result.ExitCode)

    Assert-OutputTree 'final'
    Assert-InputsUnchanged 'final'
} catch {
    $failure = $_
} finally {
    # Bounded cleanup: delete only a directory this run created under the temp root.
    try {
        if (Test-Path -LiteralPath $script:Scratch) {
            $full = [IO.Path]::GetFullPath($script:Scratch)
            $looksOurs = $full.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase) -and
                         ([IO.Path]::GetFileName($full) -match '^Sbl-webp-[0-9a-f]{8}-')
            if (!$looksOurs) {
                $cleanupFailure = "Refusing to delete unexpected directory $full."
            } else {
                Remove-Item -LiteralPath $full -Recurse -Force -ErrorAction Stop
                if (Test-Path -LiteralPath $full) { $cleanupFailure = "Scratch directory survived cleanup: $full" }
            }
            $script:ExpectedOutputs = $null
            $script:InputHashes = $null
        }
    } catch {
        $cleanupFailure = "Scratch cleanup failed: $($_.Exception.Message)"
    }
}

if ($failure) {
    if ($cleanupFailure) { Write-Warning $cleanupFailure }
    throw $failure
}
if ($cleanupFailure) { throw $cleanupFailure }

Write-Host "WebP export passed ($script:Checks checks)."
