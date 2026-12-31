param([string]$Exe = "$PSScriptRoot/../build-next/SentinelBrowserLITE.exe")
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/site.ps1"
. "$PSScriptRoot/desktop.ps1"
Add-Type @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class PrintWindow {
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr w);
    [DllImport("user32.dll")] static extern int GetWindowThreadProcessId(IntPtr w,out int pid);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr w,StringBuilder buf,int len);
    public static int Pid(IntPtr w) { int pid; GetWindowThreadProcessId(w,out pid); return pid; }
    public static string Class(IntPtr w) { var s=new StringBuilder(80); GetClassName(w,s,80); return s.ToString(); }
}
'@

function Open-Print {
    Send-Command 125
    Wait-Sentinel {
        $popup = [SblDesktop]::GetWindow($window,6)
        $popup -ne [IntPtr]::Zero -and [SblDesktop]::GetWindow($popup,4) -eq $window -and
            ![SblDesktop]::IsWindowEnabled($window) -and [PrintWindow]::Pid($popup) -eq $proc.Id -and
            [PrintWindow]::Class($popup) -eq '#32770' -and [PrintWindow]::IsWindowVisible($popup) -and
            [SblDesktop]::GetDlgItem($popup,2) -ne [IntPtr]::Zero
    } 'the test process print dialog'
    [SblDesktop]::GetWindow($window,6)
}

function Cancel-Print([IntPtr]$dialog) {
    if ([PrintWindow]::Pid($dialog) -ne $proc.Id -or [SblDesktop]::GetWindow($dialog,4) -ne $window -or
        [SblDesktop]::IsWindowEnabled($window)) { throw 'Lost the modal dialog for the test window.' }
    $button = [SblDesktop]::GetDlgItem($dialog,2)
    if (!$button.ToInt64() -or ![SblDesktop]::PostMessage($button,0xf5,0,0)) { throw 'Missing Cancel button.' }
    Wait-Sentinel { ![SblDesktop]::IsWindow($dialog) -and [SblDesktop]::IsWindowEnabled($window) } 'print cancellation'
    Send-Command 102
    Expect-Title 'New tab'
    Send-Command 103
    Expect-Title 'Next page'
}

function Player { [SblDesktop]::FindWindowEx($page,0,'SentinelVideo','Video player') }
$profileDir = Join-Path ([IO.Path]::GetTempPath()) "Sbl-print-$([guid]::NewGuid())"
$proc = $null
$site = Start-TestSite
try {
    Start-Sentinel "$($site.Url)/next"
    Expect-Title 'Next page'
    Cancel-Print (Open-Print)
    Stop-Sentinel
    Write-Host 'Plain page closed after print cancellation.'
    Start-Sentinel "$($site.Url)/video/print"
    Expect-Title 'Print during playback'
    $page = [SblDesktop]::FindWindowEx($window,0,'SentinelReader','Reading area')
    Send-Key $page 9
    Send-Key $page 13
    Wait-Sentinel { [SblDesktop]::Text([SblDesktop]::GetDlgItem((Player),4)) -match '^Playing' } 'active playback'
    $playing = Player
    $dialog = Open-Print
    try {
        if (![SblDesktop]::IsWindow($playing)) { throw 'The video was gone before Print opened.' }
        Expect-Title 'Next page'
        if (![SblDesktop]::IsWindow($dialog) -or [SblDesktop]::IsWindowEnabled($window)) { throw 'Print closed before navigation.' }
        Write-Host "After navigation: old player exists=$([SblDesktop]::IsWindow($playing)), current player=$(Player)"
        if ([SblDesktop]::IsWindow($playing) -or (Player) -ne [IntPtr]::Zero) { throw 'The old player survived navigation during Print.' }
    } finally {
        Cancel-Print $dialog
    }
    Stop-Sentinel
    Write-Host 'Navigation removed the player while Print remained open. Print cancelled.'
} finally {
    Stop-TestSite $site
    try { Stop-Sentinel } finally {
        if (Test-Path -LiteralPath $profileDir) { Remove-Item -LiteralPath $profileDir -Force -Recurse }
    }
}
