param([string]$Exe = "$PSScriptRoot/../build-next/SentinelBrowserLITE.exe")
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/site.ps1"
. "$PSScriptRoot/desktop.ps1"
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class VideoEvidence {
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int left,top,right,bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd,out Rect r);
    [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr hwnd,int x,int y,int w,int h,bool repaint);
    public static Rect Bounds(IntPtr hwnd) { Rect r; if(!GetWindowRect(hwnd,out r)) throw new Exception("Missing player window"); return r; }
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr GetProp(IntPtr hwnd,string name);
}
'@
function Metric([string]$key) { [VideoEvidence]::GetProp((Player),"Sentinel.Video.$key").ToInt64() }
function Check-Fit {
    $outer=[VideoEvidence]::Bounds((Player))
    $inner=[VideoEvidence]::Bounds([SblDesktop]::GetDlgItem((Player),5))
    $slider=[VideoEvidence]::Bounds([SblDesktop]::GetDlgItem((Player),6))
    if ([Math]::Abs($inner.left+$inner.right-$outer.left-$outer.right) -gt 2 -or
        [Math]::Abs($inner.top+$inner.bottom-$outer.top-$slider.top) -gt 12 -or
        $inner.left -lt $outer.left -or $inner.top -lt $outer.top -or $inner.bottom -gt $slider.top -or
        [Math]::Abs(3*($inner.right-$inner.left)-5*($inner.bottom-$inner.top)) -gt 6) { throw 'Video canvas is not centered at 5:3.' }
}

function Hits([string]$path) { @(Receive-Job $site.Job -Keep | Where-Object { $_ -eq $path }).Count }
function Player { [SblDesktop]::FindWindowEx($page,0,'SentinelVideo','Video player') }
function Status { [SblDesktop]::Text([SblDesktop]::GetDlgItem((Player),4)) }
function Expect-Status([string]$pattern) {
    try {
        Wait-Sentinel {
            $label = Status
            if ($label -like 'Video unavailable*' -and $label -notmatch $pattern) { throw $label }
            $label -match $pattern
        } "video status $pattern" 14000
    } catch {
        Write-Host "Last status: $(Status), position: $(Metric 'PositionMs') ms, rendered: $(Metric 'Rendered'), seeks: $(Metric 'Seeks')"
        throw
    }
    Write-Host "Player: $(Status)"
}
function Activate-Video {
    Send-Key $page 9
    Send-Key $page 13
}
function Click-Video([int]$id) {
    $button = [SblDesktop]::GetDlgItem((Player),$id)
    if ($button -eq [IntPtr]::Zero -or ![SblDesktop]::PostMessage($button,0xf5,0,0)) { throw "Button $id unavailable" }
}

$profileDir = Join-Path ([IO.Path]::GetTempPath()) "Sbl-video-$([guid]::NewGuid())"
$proc = $null
$site = Start-TestSite
try {
    Start-Sentinel "$($site.Url)/video"
    Expect-Title 'Video fixture'
    $page = [SblDesktop]::FindWindowEx($window,0,'SentinelReader','Reading area')
    if ($page -eq [IntPtr]::Zero) { throw 'No page view.' }
    if ((Hits '/clips/sample.mp4') -or (Player) -ne [IntPtr]::Zero) { throw 'Autoplay bypassed user activation.' }
    Activate-Video
    Wait-Sentinel { (Hits '/clips/sample.mp4') -eq 1 } 'one user-initiated video request' 3500
    Expect-Status '^Playing 0:0[1-3] / 0:04'
    Check-Fit
    Wait-Sentinel { (Metric 'Rendered') -ge 2 } 'Media Foundation rendered at least two frames' 2500
    Write-Host "MF rendered frames: $(Metric 'Rendered')"
    if ([SblDesktop]::Text([SblDesktop]::GetDlgItem((Player),2)) -ne 'Unmute') { throw 'Muted attribute was ignored.' }
    Click-Video 1
    Expect-Status '^Paused'
    if (![VideoEvidence]::MoveWindow($window,40,40,750,680,$true)) { throw 'Resize failed.' }
    Check-Fit
    $slider=[SblDesktop]::GetDlgItem((Player),6)
    $before=Metric 'PositionMs'
    Send-Key $slider 36 # Home
    Wait-Sentinel { (Metric 'Seeks') -gt 0 -and (Metric 'PositionMs') -lt 250 } 'completed seek to start' 3000
    if ($before -lt 900) { throw 'Initial position too early to prove seek movement.' }
    $count=Metric 'Seeks'
    Send-Key $slider 39 # Right arrow
    Wait-Sentinel { (Metric 'Seeks') -gt $count -and (Metric 'PositionMs') -ge 800 -and (Metric 'PositionMs') -le 1500 } 'completed one-second keyboard seek forward' 3000
    Write-Host "Paused seek: $before ms to start, then $(Metric 'PositionMs') ms"
    Click-Video 2
    Wait-Sentinel { [SblDesktop]::Text([SblDesktop]::GetDlgItem((Player),2)) -eq 'Mute' } 'unmute'
    Click-Video 1
    Expect-Status '^Playing'
    Expect-Status '^Ended'
    Click-Video 1
    Expect-Status '^Playing'
    Send-Key ([SblDesktop]::GetDlgItem((Player),1)) 27
    Wait-Sentinel { (Player) -eq [IntPtr]::Zero } 'Escape to close video'
    Go-To "$($site.Url)/video/sources"
    Expect-Title 'Video sources'
    Activate-Video
    Expect-Status '^Playing'
    if ((Hits '/redirect-clip') -ne 1 -or (Hits '/clips/sample.mp4') -ne 2 -or (Hits '/wrong.playlist') -or (Hits '/clips/wrong.mp4')) { throw 'Source selection or redirects failed.' }
    Send-Command 102
    Expect-Title 'New tab'
    if ((Player) -ne [IntPtr]::Zero) { throw 'Video survived a tab switch.' }
    Send-Command 103
    Expect-Title 'Video sources'
    Go-To "$($site.Url)/video/prevent"
    Expect-Title 'Cancel video'
    Activate-Video
    Expect-Title 'Prevented'
    foreach ($case in @(@('drop','Drop source','Dropped source'),@('remove','Remove video','Removed video'))) {
        Go-To "$($site.Url)/video/$($case[0])"
        Expect-Title $case[1]
        Activate-Video
        Expect-Title $case[2]
        if ((Player) -ne [IntPtr]::Zero -or (Hits '/wrong.mp4')) { throw 'Removed video or source still activated.' }
    }
    Go-To "$($site.Url)/video/change"
    Expect-Title 'Change video'
    Activate-Video
    Expect-Title 'Changed clip'
    Expect-Status '^Playing'
    if ((Hits '/clips/sample.mp4') -ne 3 -or (Hits '/wrong.mp4') -or [SblDesktop]::Text([SblDesktop]::GetDlgItem((Player),2)) -ne 'Unmute' -or !(Metric 'Loop')) { throw 'Video property changes did not take effect.' }
    Click-Video 3
    Wait-Sentinel { (Player) -eq [IntPtr]::Zero } 'close changed video'
    Go-To "$($site.Url)/video/error"
    Expect-Title 'Bad video'
    Activate-Video
    Expect-Status '^Video unavailable'
    if ((Hits '/wrong.mp4') -or (Hits '/bad.mp4') -ne 1) { throw 'Invalid or prevented request count.' }
    Click-Video 3
    Wait-Sentinel { (Player) -eq [IntPtr]::Zero } 'Close button'
    Go-To "$($site.Url)/video/wait"
    Expect-Title 'Slow video'
    Activate-Video
    Wait-Sentinel { (Hits '/wait.mp4') -eq 1 } 'stalled clip'
    $timer = [Diagnostics.Stopwatch]::StartNew()
    Stop-Sentinel
    if ($timer.ElapsedMilliseconds -gt 1500) { throw 'Video held the browser open.' }
    Write-Host "Stalled video closed in $($timer.ElapsedMilliseconds) ms."
    Write-Host 'Video test passed.'
} finally {
    Stop-TestSite $site
    Stop-Sentinel
    if (Test-Path -LiteralPath $profileDir) { Remove-Item -LiteralPath $profileDir -Force -Recurse }
}
