param([string]$Exe = "$PSScriptRoot/../build/SentinelBrowserLITE.exe")
$ErrorActionPreference = 'Stop'
if (!(Test-Path -LiteralPath $Exe)) { throw 'Browser executable is missing.' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
. "$PSScriptRoot/site.ps1"
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class SblTest {
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr hwnd, int id);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern bool SetWindowText(IntPtr hwnd, string text);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint message, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr hwnd, int x, int y, int width, int height, bool repaint);
  [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr hwnd);
}
'@

function Wait-For([scriptblock]$condition, $label) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    do {
        $proc.Refresh()
        if ($proc.HasExited) { throw "Browser exited while checking $label ($($proc.ExitCode))" }
        if (& $condition) { return }
        Start-Sleep -Milliseconds 45
    } while ($watch.ElapsedMilliseconds -lt 15000)
    throw "Timed out: $label. Window: $($proc.MainWindowTitle)"
}
function Title($pattern) {
    Wait-For { $proc.MainWindowTitle -match $pattern } $pattern
    Write-Host "Observed: $($proc.MainWindowTitle)"
}
function Command([int]$id) {
    if (![SblTest]::PostMessage($proc.MainWindowHandle, 0x111, $id, 0)) { throw "Command $id failed" }
}
function Button([int]$id) {
    $btn = [SblTest]::GetDlgItem($proc.MainWindowHandle, $id)
    if (!$btn -or ![SblTest]::IsWindowEnabled($btn)) { throw "Button $id is unavailable" }
    if (![SblTest]::PostMessage($btn, 0xf5, 0, 0)) { throw "Button $id failed" }
}
function Navigate($url) {
    $bar = [SblTest]::GetDlgItem($proc.MainWindowHandle, 101)
    if (![SblTest]::SetWindowText($bar,$url)) { throw 'Missing address field' }
    [void][SblTest]::PostMessage($bar, 0x100, 13, 1)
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
        if (!$proc.WaitForExit(4000)) { $proc.Kill($true); throw 'Browser failed to close.' }
    }
}
function NativeOnly {
    if (Test-Path (Join-Path $profileDir 'WebView2')) { throw 'Started web runtime for native page.' }
    if (Get-CimInstance Win32_Process -Filter "ParentProcessId=$($proc.Id) AND Name='msedgewebview2.exe'") { throw 'Unexpected web process.' }
    Write-Host "Native only: $($proc.PrivateMemorySize64) private bytes"
}

$profileDir = Join-Path ([IO.Path]::GetTempPath()) "Sbl-test-$([guid]::NewGuid())"
$site = Start-TestSite
try {
    Launch @('--reader',"$PSScriptRoot/fixtures/story.html")
    Title 'Reader.*story.html'
    NativeOnly
    Command 121
    [void][SblTest]::MoveWindow($proc.MainWindowHandle, 30, 30, 560, 460, $true)
    Button 102
    Title 'New tab'
    Button 103
    Title 'Reader.*story.html'
    Quit
    Launch @()
    Title 'New tab'
    NativeOnly
    Navigate "$($site.Url)/"
    Title 'JavaScript ready'
    Wait-For { [SblTest]::IsWindowEnabled([SblTest]::GetDlgItem($proc.MainWindowHandle,107)) } 'reader available'
    Button 107
    Title 'Reader.*JavaScript ready'
    Button 107
    Title '^JavaScript ready'
    if (@(Receive-Job $site.Job -Keep | Where-Object { $_ -eq '/' }).Count -ne 1) { throw 'Reader reloaded the site.' }
    Button 108
    Navigate "$($site.Url)/next"
    Title 'Next page'
    Button 104
    Title 'JavaScript ready'
    Button 105
    Title 'Next page'
    Button 106
    Button 102
    Title 'New tab'
    Navigate "$($site.Url)/slow"
    Button 103
    Title 'Next page'
    Button 102
    Title 'New tab'
    Command 112
    Title 'Next page'
    Command 112
    Title 'New tab'
    Button 103
    Title 'Next page'
    Navigate "$($site.Url)/empty"
    Title 'Empty document'
    Wait-For { [SblTest]::IsWindowEnabled([SblTest]::GetDlgItem($proc.MainWindowHandle,107)) } 'reader enabled'
    Button 107
    Title 'Reader unavailable'
    Button 104
    Title 'Next page'
    Quit
    Write-Host 'Desktop smoke passed.'
} finally {
    Stop-TestSite $site
    Quit
    if (Test-Path $profileDir) { Remove-Item -Recurse -Force $profileDir -ErrorAction SilentlyContinue }
}
