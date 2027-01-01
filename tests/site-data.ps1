param([string]$Exe = "$PSScriptRoot/../build-next/SentinelBrowserLITE.exe")
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/site.ps1"
. "$PSScriptRoot/desktop.ps1"

function Clear-Data([int]$answer) {
    Send-Command 133
    Wait-Sentinel {
        $popup = [SblDesktop]::GetWindow($window,6)
        $popup -ne [IntPtr]::Zero -and [SblDesktop]::GetWindow($popup,4) -eq $window -and
            [SblDesktop]::Text($popup) -ceq 'Clear site data' -and
            [SblDesktop]::Text([SblDesktop]::GetDlgItem($popup,65535)).Contains($first.Url)
    } 'clear-data confirmation for the first origin'
    $dialog = [SblDesktop]::GetWindow($window,6)
    if ([SblDesktop]::Text($dialog) -cne 'Clear site data' -or [SblDesktop]::GetWindow($dialog,4) -ne $window) { throw 'Unexpected confirmation window.' }
    if (![SblDesktop]::Text([SblDesktop]::GetDlgItem($dialog,65535)).Contains($first.Url)) { throw 'Confirmation omitted the exact origin.' }
    if (![SblDesktop]::PostMessage($dialog,0x111,$answer,0)) { throw 'Could not dismiss the test dialog.' }
    Wait-Sentinel { ![SblDesktop]::IsWindow($dialog) } 'confirmation to close'
}

$profileDir = Join-Path ([IO.Path]::GetTempPath()) "Sbl-data-$([guid]::NewGuid())"
$proc = $first = $second = $null
try {
    $first = Start-TestSite
    $second = Start-TestSite
    $second.Url = $second.Url.Replace('127.0.0.1','localhost')
    $a = $first.Url
    $b = $second.Url
    $port = $first.Listener.LocalEndpoint.Port
    $cookiesA = 'transient=A,visible=A server=A,transient=A,visible=A'
    $persistentA = 'visible=A server=A,visible=A'
    $persistentB = 'visible=B server=B,visible=B'
    Start-Sentinel "$a/store/seed/A"
    Expect-Title 'Seeded A'
    Go-To "$a/store/read/reload"
    Expect-Title "reload A A 1 $cookiesA"
    Send-Command 106
    Expect-Title "reload A A 2 $cookiesA"
    Go-To "$b/store/seed/B"
    Expect-Title 'Seeded B'
    Go-To "$b/store/embed?port=$port"
    Expect-Title 'Isolated embed'
    Go-To "$b/store/redirect?port=$port"
    Expect-Title "redirected A A 2 $cookiesA"
    Go-To "$b/store/read/returned"
    Expect-Title 'returned B B - hop=B,transient=B,visible=B hop=B,server=B,transient=B,visible=B'
    Send-Command 102
    Expect-Title 'New tab'
    Go-To "$a/store/read/newtab"
    Expect-Title "newtab A N - $cookiesA"
    Send-Command 103
    Expect-Title 'returned B B - hop=B,transient=B,visible=B hop=B,server=B,transient=B,visible=B'
    Send-Command 123
    Expect-Title "newtab A N - $cookiesA"
    Stop-Sentinel

    Start-Sentinel "$b/store/read/restart"
    Expect-Title "restart B - - $persistentB"
    Send-Command 102
    Expect-Title 'New tab'
    Go-To "$a/store/read/newtab"
    Expect-Title "newtab A N - $persistentA"
    Clear-Data 2
    Go-To "$a/store/read/cancelled"
    Expect-Title "cancelled A N - $persistentA"
    Clear-Data 1
    Go-To "$a/store/read/cleared"
    Expect-Title 'cleared - - - - -'
    Send-Command 103
    Expect-Title "restart B - - $persistentB"
    Go-To "$b/store/read/preserved"
    Expect-Title "preserved B - - $persistentB"
    Stop-Sentinel
    Start-Sentinel "$a/store/read/empty"
    Expect-Title 'empty - - - - -'
    Go-To "$b/store/read/final"
    Expect-Title "final B - - $persistentB"
    Stop-Sentinel
    Write-Host 'Site data test passed.'
} finally {
    if ($first) { Stop-TestSite $first }
    if ($second) { Stop-TestSite $second }
    Stop-Sentinel
    if (Test-Path -LiteralPath $profileDir) { Remove-Item -LiteralPath $profileDir -Force -Recurse }
}
