#requires -Version 7.0
# Controls check: one throwaway profile, every step posted to this app's own child windows.
# Covers the Go button, the invalid-address guard, the zoom and theme commands, opening and
# closing tabs, per-tab draft memory, and the tab overflow button at a small and a normal
# window size, plus a geometry audit (every visible control inside the client area, no two
# overlapping). No menus, dialogs, keystrokes or foreground activation are used: buttons get
# BM_CLICK, commands get a posted WM_COMMAND (LOWORD is the id and HIWORD is BN_CLICKED == 0,
# which is exactly what the window proc tests), and WM_SETTEXT goes through SendMessageTimeout.
#
# Zoom is observed through the Reader's document height, which the shell publishes as the
# reading area's vertical scroll range (nMax == Reader::height() - 1): a bigger font on the
# same page is a taller document. The theme is observed through theme.txt in the profile.
param(
    [string]$Exe = "$PSScriptRoot/../build-release/SentinelBrowserLITE.exe"
)
$ErrorActionPreference = 'Stop'
if (!(Test-Path -LiteralPath $Exe)) { throw 'Browser executable is missing.' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
. "$PSScriptRoot/site.ps1"

Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public static class SblControls {
  public const uint WM_SETTEXT = 0xC, WM_GETTEXT = 0xD, BM_CLICK = 0xF5, WM_COMMAND = 0x111;
  const uint GW_CHILD = 5, GW_HWNDNEXT = 2;
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
  [StructLayout(LayoutKind.Sequential)] struct POINT { public int X, Y; }
  [StructLayout(LayoutKind.Sequential)] struct SCROLLINFO {
    public uint cbSize, fMask; public int nMin, nMax; public uint nPage; public int nPos, nTrackPos;
  }
  [DllImport("user32.dll")] static extern IntPtr GetDlgItem(IntPtr parent, int id);
  [DllImport("user32.dll")] static extern IntPtr GetWindow(IntPtr hwnd, uint command);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindowExW(IntPtr parent, IntPtr after, string cls, string title);
  [DllImport("user32.dll")] static extern int GetDlgCtrlID(IntPtr hwnd);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint msg, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
  [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr hwnd);
  [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr hwnd, out RECT rect);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
  [DllImport("user32.dll")] static extern bool ScreenToClient(IntPtr hwnd, ref POINT point);
  [DllImport("user32.dll")] static extern bool GetScrollInfo(IntPtr hwnd, int bar, ref SCROLLINFO info);
  [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr hwnd, int x, int y, int w, int h, bool repaint);
  [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr hwnd);
  [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
  [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
  public static extern IntPtr SendMessageTimeout(IntPtr hwnd, uint msg, IntPtr w, string text, uint flags, uint timeout, out IntPtr result);
  [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
  public static extern IntPtr SendMessageTimeout(IntPtr hwnd, uint msg, IntPtr w, StringBuilder text, uint flags, uint timeout, out IntPtr result);

  public static IntPtr Control(IntPtr parent, int id) { return GetDlgItem(parent, id); }
  public static int Id(IntPtr hwnd) { return GetDlgCtrlID(hwnd); }
  public static IntPtr Classed(IntPtr parent, string cls) { return FindWindowExW(parent, IntPtr.Zero, cls, null); }
  public static int[] Client(IntPtr hwnd) {
    RECT r; if (!GetClientRect(hwnd, out r)) return new[] { 0, 0 };
    return new[] { r.Right, r.Bottom };
  }
  // Child rect in the client coordinates of its parent, whatever DPI each side has.
  public static int[] InParent(IntPtr parent, IntPtr child) {
    RECT r; if (!GetWindowRect(child, out r)) return new[] { 0, 0, 0, 0 };
    POINT a = new POINT { X = r.Left, Y = r.Top }, b = new POINT { X = r.Right, Y = r.Bottom };
    ScreenToClient(parent, ref a); ScreenToClient(parent, ref b);
    return new[] { a.X, a.Y, b.X, b.Y };
  }
  public static IntPtr[] Children(IntPtr parent) {
    var list = new List<IntPtr>();
    for (IntPtr h = GetWindow(parent, GW_CHILD); h != IntPtr.Zero; h = GetWindow(h, GW_HWNDNEXT)) list.Add(h);
    return list.ToArray();
  }
  public static int ScrollMax(IntPtr hwnd) {
    SCROLLINFO si = new SCROLLINFO();
    si.cbSize = (uint)Marshal.SizeOf(typeof(SCROLLINFO));
    si.fMask = 1; // SIF_RANGE
    return GetScrollInfo(hwnd, 1 /* SB_VERT */, ref si) ? si.nMax : -1;
  }
}
'@

# Own thread, own DPI context: the window rects below must not be virtualised differently
# from the app's per-monitor aware ones.
if ([SblControls]::SetThreadDpiAwarenessContext([IntPtr](-4)) -eq [IntPtr]::Zero) {
    Write-Warning 'This thread could not become per-monitor DPI aware; sizes and rects may be virtualised.'
}

$Address = 101; $NewTab = 102; $CloseTab = 103; $ReadPage = 107
$Menu = 109; $Go = 110; $ShowBookmarks = 114; $ShowHistory = 115; $OpenFile = 116
$ZoomIn = 118; $ZoomOut = 119; $ZoomReset = 120; $Theme = 121; $MoreTabs = 130; $TabBase = 1000

$proc = $null
$script:dpi = 96
$script:page = [IntPtr]::Zero

function Control([int]$id) {
    if (!$proc -or $proc.HasExited) { return [IntPtr]::Zero }
    [SblControls]::Control($proc.MainWindowHandle, $id)
}
# Same rounding as the app's px(): MulDiv, i.e. halves away from zero.
function Px([int]$value) { [int][Math]::Floor($value * $script:dpi / 96.0 + 0.5) }

function Get-Text([int]$id) {
    $hwnd = Control $id
    if ($hwnd -eq [IntPtr]::Zero) { return '' }
    $buffer = [Text.StringBuilder]::new(1024)
    $result = [IntPtr]::Zero
    $sent = [SblControls]::SendMessageTimeout($hwnd, [SblControls]::WM_GETTEXT, [IntPtr]1024, $buffer, 3, 2000, [ref]$result)
    if ($sent -eq [IntPtr]::Zero) { throw "WM_GETTEXT timed out for control $id." }
    return $buffer.ToString()
}

function Set-Text([int]$id, [string]$value) {
    $hwnd = Control $id
    if ($hwnd -eq [IntPtr]::Zero) { throw "Control $id is missing." }
    $result = [IntPtr]::Zero
    $sent = [SblControls]::SendMessageTimeout($hwnd, [SblControls]::WM_SETTEXT, [IntPtr]::Zero, $value, 3, 2000, [ref]$result)
    if ($sent -eq [IntPtr]::Zero -or $result -eq [IntPtr]::Zero) { throw "Control $id refused the text '$value'." }
    if ((Get-Text $id) -ne $value) { throw "Control $id kept '$((Get-Text $id))' instead of '$value'." }
}

function State {
    $tabs = try { @(Get-TabIndexes) -join ',' } catch { '?' }
    $address = try { Get-Text $Address } catch { '?' }
    $window = try { $proc.MainWindowTitle } catch { '?' }
    "window '$window', tabs $tabs, address '$address'"
}

function Wait-For([scriptblock]$condition, [string]$label, [int]$TimeoutMs = 15000) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    do {
        $proc.Refresh()
        if ($proc.HasExited) { throw "Browser exited while waiting for $label (exit code $($proc.ExitCode))." }
        if (& $condition) { return }
        Start-Sleep -Milliseconds 45
    } while ($watch.ElapsedMilliseconds -lt $TimeoutMs)
    throw "Timed out after $TimeoutMs ms waiting for $label. $(State)"
}

function Title([string]$pattern) {
    Wait-For { $proc.MainWindowTitle -match $pattern } "window title /$pattern/"
    Write-Host "Observed: $($proc.MainWindowTitle)"
}

function Button([int]$id) {
    $hwnd = Control $id
    if ($hwnd -eq [IntPtr]::Zero) { throw "Button $id is missing." }
    if (![SblControls]::IsWindowEnabled($hwnd)) { throw "Button $id is disabled." }
    if (![SblControls]::PostMessage($hwnd, [SblControls]::BM_CLICK, 0, 0)) { throw "Button $id rejected the click." }
}

# Posted commands arrive as BN_CLICKED, the only notification the window proc forwards.
function Command([int]$id) {
    if (![SblControls]::PostMessage($proc.MainWindowHandle, [SblControls]::WM_COMMAND, $id, 0)) {
        throw "Command $id was not accepted."
    }
}

function Get-TabIndexes {
    foreach ($hwnd in [SblControls]::Children($proc.MainWindowHandle)) {
        $id = [SblControls]::Id($hwnd)
        if ($id -ge $TabBase -and $id -lt ($TabBase + 256)) { $id - $TabBase }
    }
}

function Visible-ShellControls {
    foreach ($hwnd in [SblControls]::Children($proc.MainWindowHandle)) {
        $id = [SblControls]::Id($hwnd)
        $shell = ($id -ge $Address -and $id -le $MoreTabs) -or ($id -ge $TabBase -and $id -lt ($TabBase + 256))
        if (!$shell -or ![SblControls]::IsWindowVisible($hwnd)) { continue }
        $rect = [SblControls]::InParent($proc.MainWindowHandle, $hwnd)
        [pscustomobject]@{
            Id = $id; L = $rect[0]; T = $rect[1]; R = $rect[2]; B = $rect[3]
            Enabled = [SblControls]::IsWindowEnabled($hwnd)
        }
    }
}

# Every visible shell control must sit inside the client area, and no two may overlap.
function Assert-Layout([string]$label, [int[]]$required = @()) {
    $client = [SblControls]::Client($proc.MainWindowHandle)
    $items = @(Visible-ShellControls)
    if ($items.Count -lt 4) { throw "Layout ${label}: only $($items.Count) shell controls are visible." }
    $problems = @()
    foreach ($item in $items) {
        $place = "$($item.L),$($item.T)-$($item.R),$($item.B)"
        if ($item.R -le $item.L -or $item.B -le $item.T) {
            $problems += "control $($item.Id) has an empty rect $place"
        } elseif ($item.L -lt 0 -or $item.T -lt 0 -or $item.R -gt $client[0] -or $item.B -gt $client[1]) {
            $problems += "control $($item.Id) at $place leaves the $($client[0])x$($client[1]) client area"
        }
    }
    for ($i = 0; $i -lt $items.Count; $i++) {
        for ($j = $i + 1; $j -lt $items.Count; $j++) {
            $a = $items[$i]; $b = $items[$j]
            $overlapX = [Math]::Min($a.R, $b.R) - [Math]::Max($a.L, $b.L)
            $overlapY = [Math]::Min($a.B, $b.B) - [Math]::Max($a.T, $b.T)
            if ($overlapX -gt 0 -and $overlapY -gt 0) {
                $problems += "control $($a.Id) overlaps control $($b.Id)"
            }
        }
    }
    foreach ($id in $required) {
        $item = @($items | Where-Object { $_.Id -eq $id })
        if (!$item.Count) { $problems += "control $id is not visible" }
        elseif (!$item[0].Enabled) { $problems += "control $id is disabled" }
    }
    if ($problems) { throw "Layout $label is wrong: $($problems -join '; ')." }
    Write-Host "Layout ${label}: $($items.Count) visible controls inside $($client[0])x$($client[1]), no overlap."
}

# MoveWindow, then wait until the shell has laid out for the new width: the Menu button is
# always pinned to the right edge of the client area, whichever tab is current.
function Move-Size([int]$width, [int]$height) {
    $w = Px $width; $h = Px $height
    if (![SblControls]::MoveWindow($proc.MainWindowHandle, (Px 30), (Px 30), $w, $h, $true)) {
        throw "Could not size the window to ${width}x$height."
    }
    Wait-For {
        $client = [SblControls]::Client($proc.MainWindowHandle)
        $menu = [SblControls]::InParent($proc.MainWindowHandle, (Control $Menu))
        ($client[0] -gt (Px 200)) -and ($client[0] -lt $w) -and
        ($menu[2] -eq ($client[0] - (Px 10))) -and
        ($menu[1] -eq (Px 3)) -and ($menu[3] -eq ((Px 3) + (Px 34)))
    } "the layout at ${width}x$height"
}

function Quit {
    if ($proc -and !$proc.HasExited) {
        [void]$proc.CloseMainWindow()
        if (!$proc.WaitForExit(6000)) { $proc.Kill($true); throw 'Browser failed to close.' }
    }
}

$profileDir = Join-Path ([IO.Path]::GetTempPath()) "Sbl-controls-$([guid]::NewGuid())"
$themeFile = Join-Path $profileDir 'theme.txt'
$site = Start-TestSite
$url = "$($site.Url)/"
try {
    $psi = [Diagnostics.ProcessStartInfo]::new($Exe)
    $psi.ArgumentList.Add('--profile'); $psi.ArgumentList.Add($profileDir)
    $script:proc = [Diagnostics.Process]::Start($psi)
    Wait-For { $proc.MainWindowHandle -ne 0 } 'native window'
    $script:dpi = [SblControls]::GetDpiForWindow($proc.MainWindowHandle)
    if (!$script:dpi) { $script:dpi = 96 }
    Write-Host "Window runs at $($script:dpi) DPI."
    Title '^New tab'

    # --- Home layout, small and normal -------------------------------------------------
    Write-Host 'Auditing the home layout at a small window.'
    Move-Size 560 460
    Assert-Layout 'home, small' @($Address, $NewTab, $Menu, $Go, $ShowBookmarks, $ShowHistory, $OpenFile)
    if ([SblControls]::IsWindowVisible((Control $MoreTabs))) { throw 'The All tabs button is shown for a single tab.' }
    Write-Host 'Auditing the home layout at a normal window.'
    Move-Size 1100 760
    Assert-Layout 'home, normal' @($Address, $NewTab, $Menu, $Go)

    # --- The Go button ----------------------------------------------------------------
    Write-Host "Typing $url and pressing Go."
    Set-Text $Address $url
    Button $Go
    Title '^JavaScript ready'
    Wait-For { (Get-Text $TabBase) -eq 'JavaScript ready' } 'the first tab label'
    Wait-For { [SblControls]::IsWindowEnabled((Control $ReadPage)) } 'Reader to become available'
    Assert-Layout 'live page, normal' @($Address, $NewTab, $Menu, $Go, $ReadPage)

    # WM_SYSKEYDOWN records Alt in its context bit. No system keyboard input is needed.
    Set-Text $Address "$($site.Url)/next"
    if (![SblControls]::PostMessage((Control $Address),0x104,13,0x20000001)) { throw 'Alt+Enter was refused.' }
    Title '^Next page'
    if (@(Get-TabIndexes).Count -ne 2 -or (Get-Text $TabBase) -ne 'JavaScript ready' -or
        (Get-Text ($TabBase+1)) -ne 'Next page') { throw 'Alt+Enter did not open the address in a separate tab.' }
    Set-Text $Address "$($site.Url)/sections"
    Button $Go
    Title '^Section \[\]'
    if (@(Get-TabIndexes).Count -ne 2 -or (Get-Text ($TabBase+1)) -ne 'Section []') { throw 'Go changed the tab count.' }
    Command $CloseTab
    Title '^JavaScript ready'
    Set-Text $Address $url
    Write-Host 'Alt+Enter opened one new tab. Go reused it.'

    # --- A typed draft belongs to its own tab -----------------------------------------
    Write-Host 'Typing a draft in a second tab and switching tabs around it.'
    Command $NewTab
    Wait-For { (Control ($TabBase + 1)) -ne [IntPtr]::Zero } 'a second tab'
    Wait-For { (Get-Text $Address) -eq '' } 'the new tab to start with an empty address box'
    Set-Text $Address 'draft two'
    Command $TabBase
    Wait-For { (Get-Text $Address) -like "$($site.Url)*" } 'the first tab to show its address'
    Title '^JavaScript ready'
    Command ($TabBase + 1)
    Wait-For { (Get-Text $Address) -eq 'draft two' } 'the draft to come back with the second tab'
    Title '^New tab'

    # --- The invalid address guard ----------------------------------------------------
    Write-Host 'Submitting an empty and a hostless address; neither may navigate.'
    $homeField = [SblControls]::InParent($proc.MainWindowHandle, (Control $Address))
    foreach ($invalid in @('   ', 'https://')) {
        Set-Text $Address $invalid
        Button $Go
        Start-Sleep -Milliseconds 600    # the guard is synchronous; this only catches a late navigation
        $proc.Refresh()
        if ($proc.HasExited) { throw "The browser exited after submitting '$invalid'." }
        if ($proc.MainWindowTitle -notmatch '^New tab') {
            throw "Submitting '$invalid' moved the tab to '$($proc.MainWindowTitle)'."
        }
        if ((Control ($TabBase + 2)) -ne [IntPtr]::Zero) { throw "Submitting '$invalid' opened another tab." }
        if ((Get-Text $Address) -ne $invalid) {
            throw "Submitting '$invalid' rewrote the address box to '$((Get-Text $Address))'."
        }
        $now = [SblControls]::InParent($proc.MainWindowHandle, (Control $Address))
        if (($now -join ',') -ne ($homeField -join ',')) {
            throw "Submitting '$invalid' moved the address box out of the home layout ($($homeField -join ',') -> $($now -join ','))."
        }
    }
    Write-Host 'The empty and hostless addresses were refused without navigating.'

    # --- Zoom commands, observed through the Reader document height -------------------
    Write-Host 'Opening Reader on the first tab to watch the zoom commands.'
    Command $TabBase
    Wait-For { (Get-Text $Address) -like "$($site.Url)*" } 'the first tab to come back'
    Title '^JavaScript ready'
    Wait-For { [SblControls]::IsWindowEnabled((Control $ReadPage)) } 'Reader to become available'
    Button $ReadPage
    Title '^Reader: JavaScript ready'
    $script:page = [SblControls]::Classed($proc.MainWindowHandle, 'SentinelReader')
    if ($script:page -eq [IntPtr]::Zero) { throw 'The reading area window is missing.' }
    Wait-For { [SblControls]::ScrollMax($script:page) -gt 0 } 'the Reader to lay out its document'
    $base = [SblControls]::ScrollMax($script:page)
    Command $ZoomIn
    Wait-For { [SblControls]::ScrollMax($script:page) -gt $base } "Zoom in to grow the document past $base"
    $zoomed = [SblControls]::ScrollMax($script:page)
    Command $ZoomReset
    Wait-For { [SblControls]::ScrollMax($script:page) -eq $base } "Zoom reset to return to $base"
    Command $ZoomOut
    Wait-For { [SblControls]::ScrollMax($script:page) -lt $base } "Zoom out to shrink the document below $base"
    $shrunk = [SblControls]::ScrollMax($script:page)
    Command $ZoomReset
    Wait-For { [SblControls]::ScrollMax($script:page) -eq $base } "the second Zoom reset to return to $base"
    Write-Host "Reader zoom: $base -> $zoomed -> $base -> $shrunk -> $base document pixels."
    Move-Size 560 460
    $narrow = [SblControls]::ScrollMax($script:page)
    $height = $narrow
    foreach ($step in 1..10) {
        Command $ZoomIn
        Wait-For { [SblControls]::ScrollMax($script:page) -gt $height } "Reader zoom step $step to increase height"
        $height = [SblControls]::ScrollMax($script:page)
    }
    Assert-Layout 'Reader at 200%, small' @($Address, $NewTab, $Menu, $Go, $ReadPage)
    Write-Host "Narrow Reader 100% to 200%: $narrow to $height document pixels."
    Command $ZoomReset
    Wait-For { [SblControls]::ScrollMax($script:page) -eq $narrow } 'narrow Reader to restore its original layout'
    Move-Size 1100 760
    Wait-For { [SblControls]::ScrollMax($script:page) -eq $base } 'Reader to restore wide layout'
    Button $ReadPage
    Title '^JavaScript ready'

    # --- Theme roundtrip --------------------------------------------------------------
    Write-Host 'Toggling the theme twice and watching theme.txt.'
    if (Test-Path -LiteralPath $themeFile) { throw "The scratch profile already holds theme.txt: $themeFile" }
    $proc.Refresh()
    $title = $proc.MainWindowTitle
    $tabCount = @(Get-TabIndexes).Count
    Command $Theme
    Wait-For { (Get-Content -LiteralPath $themeFile -Raw -ErrorAction SilentlyContinue) -eq '1' } 'the dark theme to be stored'
    if ($proc.MainWindowTitle -ne $title) { throw "The theme toggle renamed the window to '$($proc.MainWindowTitle)'." }
    if (@(Get-TabIndexes).Count -ne $tabCount) { throw 'The theme toggle changed the tab count.' }
    Command $Theme
    Wait-For { (Get-Content -LiteralPath $themeFile -Raw -ErrorAction SilentlyContinue) -eq '0' } 'the light theme to be stored'
    if ($proc.MainWindowTitle -ne $title) { throw "The second theme toggle renamed the window to '$($proc.MainWindowTitle)'." }
    Write-Host 'Theme roundtrip stored 1 then 0 and left the window alone.'

    # --- Many tabs, overflow button ---------------------------------------------------
    Write-Host 'Filling the tab strip with drafts to force the overflow button.'
    foreach ($index in 2..5) {
        Command $NewTab
        Wait-For { (Control ($TabBase + $index)) -ne [IntPtr]::Zero } "tab $index to appear"
        Wait-For { (Get-Text $Address) -eq '' } "tab $index to become current with an empty address box"
        Set-Text $Address "t$index"
    }
    if (@(Get-TabIndexes).Count -ne 6) { throw "Expected 6 tabs, found $(@(Get-TabIndexes).Count)." }

    Move-Size 560 460
    Wait-For { [SblControls]::IsWindowVisible((Control $MoreTabs)) } 'the All tabs button in the narrow window'
    Command ($TabBase + 5)
    Wait-For { (Get-Text $Address) -eq 't5' } 'the last tab to be selected'
    Assert-Layout 'six tabs, last selected, small' @($Address, $MoreTabs, $NewTab)
    Command $TabBase
    Wait-For { (Get-Text $Address) -like "$($site.Url)*" } 'the first tab to be selected'
    Title '^JavaScript ready'
    Assert-Layout 'six tabs, first selected, small' @($Address, $MoreTabs, $NewTab, $Go)
    Write-Host 'Switching to the far end of the strip and back at the small size.'
    Command ($TabBase + 5)
    Wait-For { (Get-Text $Address) -eq 't5' } 'the last tab to be selected again'
    Command $TabBase
    Wait-For { (Get-Text $Address) -like "$($site.Url)*" } 'the first tab to be selected again'

    Move-Size 1100 760
    Wait-For { ![SblControls]::IsWindowVisible((Control $MoreTabs)) } 'the All tabs button to go away in the wide window'
    Assert-Layout 'six tabs, normal' @($Address, $NewTab, $Menu, $Go, $ReadPage)

    # --- Closing tabs -----------------------------------------------------------------
    Write-Host 'Closing the four overflow tabs from the strip.'
    for ($index = 5; $index -ge 2; $index--) {
        $draft = "t$index"
        Command ($TabBase + $index)
        Wait-For { (Get-Text $Address) -eq $draft } "tab $index to be selected before it is closed"
        $before = @(Get-TabIndexes).Count
        Command $CloseTab
        Wait-For { @(Get-TabIndexes).Count -eq ($before - 1) } "tab $index to close"
    }
    Command ($TabBase + 1)
    Wait-For { (Get-Text $Address) -eq 'https://' } 'the guarded tab to be selected before it is closed'
    Command $CloseTab
    Wait-For { @(Get-TabIndexes).Count -eq 1 } 'the last extra tab to close'
    Title '^JavaScript ready'
    Wait-For { (Get-Text $TabBase) -eq 'JavaScript ready' } 'the surviving tab label'

    Set-Text $Address "$($site.Url)/style"
    Button $Go
    Title '^Styled page'
    Wait-For { [SblControls]::IsWindowVisible($script:page) -and [SblControls]::ScrollMax($script:page) -ge 1599 } 'external CSS to size the live document'
    Wait-For { (Receive-Job $site.Job -Keep) -contains '/pixel.png' } 'image request'
    Write-Host 'External CSS applied and the page requested its image.'

    Set-Text $Address "$($site.Url)/imports"
    Button $Go
    Title '^Imported styles'
    Wait-For { [SblControls]::ScrollMax($script:page) -ge 2949 } 'nested CSS imports to size the document' 5000
    Wait-For { (Receive-Job $site.Job -Keep) -contains '/assets/nested/mark.svg' } 'image relative to the imported stylesheet'
    Move-Size 600 510
    Move-Size 1100 760
    $requests = @(Receive-Job $site.Job -Keep)
    foreach ($path in '/start.css','/assets/base.css','/assets/nested/one.css','/assets/nested/two.css','/assets/nested/wrong.css','/assets/nested/mark.svg') {
        if (@($requests | Where-Object { $_ -ceq $path }).Count -ne 1) { throw "Import count mismatch for $path. Requests: $requests" }
    }
    Write-Host 'The print and screen imports shared a request. Nested screen styles and a relative SVG applied through redirects, cycles and a failed import.'

    Set-Text $Address "$($site.Url)/picture-test"
    Button $Go
    Title '^Picture sources'
    Wait-For { (Receive-Job $site.Job -Keep) -contains '/theme/icon.png' } 'background relative to the redirected stylesheet' 4000
    Wait-For { [SblControls]::ScrollMax($script:page) -ge 2599 } 'script-created image to change document height' 4000
    if ((Receive-Job $site.Job -Keep) -contains '/theme/small.png') { throw 'The portrait image loaded in landscape.' }
    Move-Size 500 780
    Wait-For { (Receive-Job $site.Job -Keep) -contains '/theme/small.png' } 'portrait background on resize' 4000
    Move-Size 1100 760
    Set-Text $Address "$($site.Url)/picture-cap"
    Button $Go
    Title '^Picture budget'
    Wait-For { (Receive-Job $site.Job -Keep) -contains '/last.png' } 'last available image reference' 4000

    Set-Text $Address "$($site.Url)/viewport"
    Button $Go
    Title '^Initial '
    $size = [SblControls]::Client($script:page)
    $report = @($size[0],$size[1],$size[0],$size[1],$script:dpi) -join ':'
    if (!$proc.MainWindowTitle.StartsWith("Initial $report ")) { throw "Incorrect initial script viewport, expected $report, observed $($proc.MainWindowTitle)" }
    Move-Size 640 510
    $size = [SblControls]::Client($script:page)
    $report = @($size[0],$size[1],$size[0],$size[1],$script:dpi) -join ':'
    Title "^Resized $report "
    $requests = @(Receive-Job $site.Job -Keep)
    foreach ($path in '/article/icon.png','/theme/icon.png','/article/story.bmp','/theme/small.png','/shared.png','/last.png') {
        $hits = @($requests | Where-Object { $_ -eq $path }).Count
        if ($hits -ne 1) { throw "Expected one request for $path, saw $hits. Requests: $requests" }
    }
    if ($requests -match '/(unused|over)\.png$') { throw "Unexpected image requests: $requests" }
    Write-Host 'CSS, resize and scripted image requests used the expected URLs once and respected the shared limit.'

    Set-Text $Address "$($site.Url)/resize-navigation"
    Button $Go
    Title '^Waiting for resize '
    Move-Size 900 680
    Title '^Next page '
    if ((Get-Text $Address) -ne "$($site.Url)/next") { throw 'A resize navigation left the previous address visible.' }

    Quit
    Write-Host 'Controls test passed.'
} finally {
    Stop-TestSite $site
    Quit
    for ($i = 0; $i -lt 20 -and (Test-Path -LiteralPath $profileDir); $i++) {
        Remove-Item -Recurse -Force -LiteralPath $profileDir -ErrorAction SilentlyContinue
        if (Test-Path -LiteralPath $profileDir) { Start-Sleep -Milliseconds 150 }
    }
    if (Test-Path -LiteralPath $profileDir) { Write-Warning "Left temp profile behind: $profileDir" }
}
