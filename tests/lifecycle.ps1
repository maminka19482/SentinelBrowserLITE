param(
    [string]$Exe = "$PSScriptRoot/../build-release/SentinelBrowserLITE.exe",
    [int]$IdleDelayMs = 10000,
    [int]$SuspendTimeoutMs = 35000
)
# Unattended lifecycle check: a live page is hidden behind a native tab, must
# really suspend (tab button reads "Sleeping: ..."), then resume when selected.
# Everything is driven by posted messages and WM_GETTEXT on child windows; no
# foreground input, no global keystrokes.
$ErrorActionPreference = 'Stop'
if (!(Test-Path -LiteralPath $Exe)) { throw 'Browser executable is missing.' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
. "$PSScriptRoot/site.ps1"
Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class SblLife {
  public const uint WM_GETTEXT = 0xD, BM_CLICK = 0xF5, WM_COMMAND = 0x111;
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr hwnd, int id);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint message, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr hwnd);
  [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
  public static extern IntPtr SendMessageTimeout(IntPtr hwnd, uint msg, IntPtr w, StringBuilder l, uint flags, uint timeout, out IntPtr result);
}
'@

$NewTab = 102
$ReadPage = 107
$Bookmark = 108
$TabBase = 1000
$proc = $null

function Control([int]$id) { [SblLife]::GetDlgItem($proc.MainWindowHandle, $id) }

function Get-ControlText([int]$id) {
    $hwnd = Control $id
    if (!$hwnd) { return '' }
    $buffer = [Text.StringBuilder]::new(640)
    $result = [IntPtr]::Zero
    $sent = [SblLife]::SendMessageTimeout($hwnd, [SblLife]::WM_GETTEXT, [IntPtr]640, $buffer, 3, 2000, [ref]$result)
    if ($sent -eq [IntPtr]::Zero) { throw "WM_GETTEXT timed out for control $id." }
    return $buffer.ToString()
}

function TabLabel([int]$index) { Get-ControlText ($TabBase + $index) }

function Wait-For([scriptblock]$condition, [string]$label, [int]$TimeoutMs = 15000) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    do {
        $proc.Refresh()
        if ($proc.HasExited) { throw "Browser exited while checking $label ($($proc.ExitCode))" }
        if (& $condition) { return }
        Start-Sleep -Milliseconds 45
    } while ($watch.ElapsedMilliseconds -lt $TimeoutMs)
    $tabs = ''
    try { $tabs = " Tab0='$(TabLabel 0)' Tab1='$(TabLabel 1)'" } catch { }
    throw "Timed out: $label. Window: '$($proc.MainWindowTitle)'$tabs"
}
function Title([string]$pattern) {
    Wait-For { $proc.MainWindowTitle -match $pattern } "window title /$pattern/"
    Write-Host "Observed: $($proc.MainWindowTitle)"
}
function Button([int]$id) {
    $btn = Control $id
    if (!$btn -or ![SblLife]::IsWindowEnabled($btn)) { throw "Button $id is unavailable" }
    if (![SblLife]::PostMessage($btn, [SblLife]::BM_CLICK, 0, 0)) { throw "Button $id failed" }
}
function SelectTab([int]$index) {
    $btn = Control ($TabBase + $index)
    if (!$btn) { throw "Tab $index is missing" }
    if (![SblLife]::PostMessage($btn, [SblLife]::BM_CLICK, 0, 0)) { throw "Tab $index failed" }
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
function PageRequests { @(Receive-Job $site.Job -Keep | Where-Object { $_ -eq '/' }).Count }

$profileDir = Join-Path ([IO.Path]::GetTempPath()) "Sbl-lifecycle-$([guid]::NewGuid())"
$bookmarks = Join-Path $profileDir 'bookmarks.txt'
$site = Start-TestSite
try {
    Launch @("$($site.Url)/hide-edit")
    Title '^Before hiding '
    Button $NewTab
    Title '^New tab '
    Wait-For { (TabLabel 0) -like 'Settled *' } 'visibility handler to finish' 4000
    if ((TabLabel 0) -ne 'Settled hidden 1') { throw "A control write woke the outgoing tab: $(TabLabel 0)" }
    Wait-For { (TabLabel 0) -eq 'Sleeping: Settled hidden 1' } 'suspension after a hidden control write' $SuspendTimeoutMs
    SelectTab 0
    Title '^Resumed 2 '
    Quit

    $storyUrl = "$($site.Url)/"
    Launch @($storyUrl)
    Title '^JavaScript ready'
    Write-Host "Live tab loaded from $storyUrl (requests: $(PageRequests))."

    Write-Host 'Hiding the live tab behind a native new tab.'
    $watch = [Diagnostics.Stopwatch]::StartNew()
    Button $NewTab
    Title '^New tab'
    Wait-For { (TabLabel 0) -match '^Sleeping: JavaScript ready$' } 'background suspension' $SuspendTimeoutMs
    $sleepMs = $watch.ElapsedMilliseconds
    Write-Host "Background tab suspended after $sleepMs ms (idle delay $IdleDelayMs ms)."
    if ($sleepMs -lt ($IdleDelayMs - 1000)) { throw "Background tab slept too early ($sleepMs ms)." }
    if ((PageRequests) -ne 1) { throw 'Suspending reloaded the page.' }

    Write-Host 'Selecting the sleeping tab.'
    SelectTab 0
    Title '^JavaScript ready'
    if ((TabLabel 0) -ne 'JavaScript ready') { throw 'Tab still reports Sleeping after selection.' }
    Wait-For { [SblLife]::IsWindowEnabled((Control $ReadPage)) } 'reader available'
    Button $ReadPage
    Title '^Reader: JavaScript ready'
    Wait-For { (TabLabel 0) -match '^Reader: JavaScript ready$' } 'tab awake in reader'
    # The hidden live document can pause its timers; the visible Reader is still in use.
    Start-Sleep -Milliseconds ($IdleDelayMs + 600)
    if ((TabLabel 0) -ne 'Reader: JavaScript ready') { throw "Active Reader was renamed: $(TabLabel 0)" }
    SelectTab 1
    Title '^New tab'
    SelectTab 0
    Title '^Reader: JavaScript ready'
    if ((TabLabel 0) -ne 'Reader: JavaScript ready') { throw 'Reader still reports Sleeping after selection.' }
    Button $ReadPage
    Title '^JavaScript ready'

    Wait-For { [SblLife]::IsWindowEnabled((Control $Bookmark)) } 'bookmark available'
    Button $Bookmark
    Wait-For { (Get-ControlText $Bookmark) -eq 'Remove bookmark' } 'bookmark recorded'
    Wait-For {
        (Test-Path -LiteralPath $bookmarks) -and
        ((Get-Content -LiteralPath $bookmarks -Raw -ErrorAction SilentlyContinue) -match [regex]::Escape($storyUrl))
    } 'bookmark persisted to disk'

    Write-Host 'Switching to the native tab and back.'
    SelectTab 1
    Title '^New tab'
    SelectTab 0
    Title '^JavaScript ready'
    Wait-For { (TabLabel 0) -notmatch '^(Sleeping|Playing): ' } 'tab awake after switching'
    if ((PageRequests) -ne 1) { throw 'Resuming reloaded the page.' }
    Quit
    Write-Host 'Lifecycle test passed.'
} finally {
    Stop-TestSite $site
    Quit
    for ($i = 0; $i -lt 20 -and (Test-Path -LiteralPath $profileDir); $i++) {
        Remove-Item -Recurse -Force -LiteralPath $profileDir -ErrorAction SilentlyContinue
        if (Test-Path -LiteralPath $profileDir) { Start-Sleep -Milliseconds 150 }
    }
    if (Test-Path -LiteralPath $profileDir) { Write-Warning "Left temp profile behind: $profileDir" }
}
