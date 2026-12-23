param([string]$Exe = "$PSScriptRoot/../build-release/SentinelBrowserLITE.exe")
# Unattended third-party blocking check. The top-level page is served from
# 127.0.0.1 and pulls a script, HTML and CSS images and a frame from localhost, which the
# profile's block-domains.txt lists. A second, independent loopback server stands
# in for "foreign": it must see no probe request until blocking is switched off
# with command 131, and the switched-off state must survive a restart. The same
# host's /ordinary.js must keep loading in both states, so the page title
# distinguishes Filtered (probe script blocked) from Broken (ordinary.js never
# ran). All input is a posted message; there is no foreground or global input.
$ErrorActionPreference = 'Stop'
if (!(Test-Path -LiteralPath $Exe)) { throw 'Browser executable is missing.' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
. "$PSScriptRoot/site.ps1"
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class SblBlock {
  public const uint WM_SETTEXT = 0xC, WM_KEYDOWN = 0x100, WM_COMMAND = 0x111;
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr hwnd, int id);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessage(IntPtr hwnd, uint msg, IntPtr w, string text);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint message, IntPtr w, IntPtr l);
}
'@

$BlockingCommand = 131
$AddressBar = 101
$proc = $null

function Requests($site) { @(Receive-Job $site.Job -Keep | Where-Object { $_ -is [string] -and $_ }) }
function Hits($site, [string]$pattern) { @((Requests $site) | Where-Object { $_ -like $pattern }).Count }

function Wait-For([scriptblock]$condition, [string]$label, [int]$TimeoutMs = 15000) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    do {
        $proc.Refresh()
        if ($proc.HasExited) { throw "Browser exited while checking $label ($($proc.ExitCode))" }
        if (& $condition) { return }
        Start-Sleep -Milliseconds 45
    } while ($watch.ElapsedMilliseconds -lt $TimeoutMs)
    throw "Timed out: $label. Window: '$($proc.MainWindowTitle)'"
}
function Title([string]$pattern, [int]$TimeoutMs = 20000) {
    Wait-For {
        $current = $proc.MainWindowTitle
        if ($current -match 'Broken') { throw "Page title reads '$current': the same-host ordinary.js never ran." }
        $current -match $pattern
    } "window title /$pattern/" $TimeoutMs
    Write-Host "Observed: $($proc.MainWindowTitle)"
}
function Command([int]$id) {
    if (![SblBlock]::PostMessage($proc.MainWindowHandle, [SblBlock]::WM_COMMAND, $id, 0)) { throw "Command $id failed" }
}
function Navigate([string]$url) {
    $bar = [SblBlock]::GetDlgItem($proc.MainWindowHandle, $AddressBar)
    if (![SblBlock]::SendMessage($bar, [SblBlock]::WM_SETTEXT, 0, $url)) { throw 'Could not set the address field' }
    if (![SblBlock]::PostMessage($bar, [SblBlock]::WM_KEYDOWN, 13, 1)) { throw 'Could not submit the address' }
}
function Launch([string[]]$extra) {
    $psi = [Diagnostics.ProcessStartInfo]::new($Exe)
    $psi.ArgumentList.Add('--profile')
    $psi.ArgumentList.Add($profileDir)
    foreach ($arg in $extra) { $psi.ArgumentList.Add($arg) }
    $script:proc = [Diagnostics.Process]::Start($psi)
    Wait-For { $proc.MainWindowHandle -ne 0 } 'native window'
}
function Quit {
    if ($proc -and !$proc.HasExited) {
        [void]$proc.CloseMainWindow()
        if (!$proc.WaitForExit(6000)) { $proc.Kill($true); throw 'Browser failed to close.' }
    }
}

$profileDir = Join-Path ([IO.Path]::GetTempPath()) "Sbl-blocking-$([guid]::NewGuid())"
$blockList = Join-Path $profileDir 'block-domains.txt'
$first = $null
$second = $null
New-Item -ItemType Directory -Force -Path $profileDir | Out-Null
Set-Content -LiteralPath $blockList -Value 'localhost' -Encoding ascii
try {
    $first = Start-TestSite
    $second = Start-TestSite
    $firstPort = $first.Listener.LocalEndpoint.Port
    $secondPort = $second.Listener.LocalEndpoint.Port
    $pageUrl = "http://127.0.0.1:$firstPort/blocking?port=$secondPort"
    Write-Host "Top-level page $pageUrl; blocked probes point at port $secondPort."

    Write-Host 'First launch with localhost blocked.'
    Launch @($pageUrl)
    Title '^Filtered'
    Wait-For { (Hits $first '/blocking*') -ge 1 } 'first site to serve the blocking page'
    Wait-For { (Hits $first '/ordinary.js*') -ge 1 } 'first site to serve ordinary.js'
    $secondRequests = Requests $second
    if ((@($secondRequests | Where-Object { $_ -like '/probe*' })).Count -ne 0) {
        throw "The blocked page reached the second site: $($secondRequests -join ', ')"
    }
    Write-Host 'Blocked: ordinary.js loaded and the second site received no probes.'

    Write-Host "Switching blocking off with command $BlockingCommand."
    Command $BlockingCommand
    Title '^Allowed'
    Wait-For { (Hits $second '/probe*') -ge 4 } 'the four probes on the second site' 15000
    $hits = Requests $second
    foreach ($probe in '/probe.js', '/probe.png', '/probe-frame', '/probe-css.png') {
        if (($hits | Where-Object { $_ -like "$probe*" }).Count -lt 1) {
            throw "The second site never received $probe. Requests: $($hits -join ', ')"
        }
    }
    $probeBaseline = Hits $second '/probe*'
    Write-Host "Allowed: second site received $probeBaseline probe requests, including all four paths."

    Write-Host 'Restarting on the same profile.'
    Quit
    Launch @($pageUrl)
    Title '^Allowed'
    Wait-For { (Hits $second '/probe*') -ge ($probeBaseline+4) } 'all probes after restart'
    $probeBaseline = Hits $second '/probe*'
    Write-Host 'The switched-off state survived the restart.'

    Write-Host "Re-enabling blocking with command $BlockingCommand."
    Command $BlockingCommand
    Title '^Filtered'
    Start-Sleep -Milliseconds 1500
    $probeNow = Hits $second '/probe*'
    if ($probeNow -ne $probeBaseline) {
        throw "Blocking was re-enabled but the probes still ran: $probeBaseline -> $probeNow."
    }
    Write-Host "Re-enabled: still $probeNow probe requests after the reload."

    Write-Host "Navigating to the blocked host directly: http://localhost:$secondPort/next"
    Navigate "http://localhost:$secondPort/next"
    Title '^Next page'
    if ((Hits $second '/probe*') -ne $probeBaseline) {
        throw 'The top-level localhost page retried the blocked probes.'
    }
    Quit
    Write-Host 'Blocking test passed.'
} finally {
    if ($first) { Stop-TestSite $first }
    if ($second) { Stop-TestSite $second }
    Quit
    for ($i = 0; $i -lt 20 -and (Test-Path -LiteralPath $profileDir); $i++) {
        Remove-Item -Recurse -Force -LiteralPath $profileDir -ErrorAction SilentlyContinue
        if (Test-Path -LiteralPath $profileDir) { Start-Sleep -Milliseconds 150 }
    }
    if (Test-Path -LiteralPath $profileDir) { Write-Warning "Left temp profile behind: $profileDir" }
}
