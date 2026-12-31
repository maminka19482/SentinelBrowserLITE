# Measure how long a window message waits while several pages share the UI thread.
param([string]$Exe = "$PSScriptRoot/../build-release/SentinelBrowserLITE.exe")
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/site.ps1"
. "$PSScriptRoot/desktop.ps1"

function Measure-Startups([int]$count) {
    $buttons = @()
    $site.Release.Reset()
    try {
        for ($i = 0; $i -lt $count; ++$i) {
            if ($i) {
                Send-Command 102
                Expect-Title 'New tab'
            }
            Go-To "$($site.Url)/busy/$i"
            Wait-Sentinel { [SblDesktop]::Text($window) -like 'Loading*' } "navigation $i"
            $buttons += [SblDesktop]::GetDlgItem($window,1000+$i)
        }
    } finally { $site.Release.Set() }

    $elapsed = [Diagnostics.Stopwatch]::StartNew()
    $state = @{ peak=0; concurrent=0; done=@{} }
    Wait-Sentinel {
        $busy = 0
        for ($i = 0; $i -lt $count; ++$i) {
            $before = $elapsed.ElapsedMilliseconds
            $label = [SblDesktop]::Text($buttons[$i])
            $after = $elapsed.ElapsedMilliseconds
            $state.peak = [Math]::Max([long]$state.peak, $after-$before)
            if ($label -eq "Busy $i") { ++$busy }
            if ($label -eq "Done $i" -and !$state.done.ContainsKey($i)) { $state.done[$i]=$after }
        }
        $state.concurrent = [Math]::Max($busy, $state.concurrent)
        $state.done.Count -eq $count
    } "$count productive startups" 15000
    $times = 0..($count-1) | ForEach-Object { $state.done[$_] }
    Write-Host "$count tabs: $($state.concurrent) busy, longest caption read $($state.peak) ms, finished at $($times -join ', ') ms."
    if ($state.concurrent -ne $count) { throw 'The fixture failed to overlap the starts.' }
    for ($i=$count-1; $i -gt 0; --$i) {
        Send-Command 103
        Expect-Title "Done $($i-1)"
    }
    return $state.peak
}

$profileDir = Join-Path ([IO.Path]::GetTempPath()) "Sbl-startup-$([guid]::NewGuid())"
$site = Start-TestSite
$proc = $null
try {
    Start-Sentinel "$($site.Url)/next"
    Expect-Title 'Next page'
    $peaks = foreach ($count in 1,4,8) { Measure-Startups $count }
    # Leave room for desktop scheduling and layout jitter over an 8 ms turn,
    # while still detecting a return to full 120 ms script dispatches.
    if (($peaks | Measure-Object -Maximum).Maximum -gt 100) { throw "Startup blocked message delivery: $peaks ms." }
} finally {
    $site.Release.Set()
    try { Stop-Sentinel } finally {
        Stop-TestSite $site
        if (Test-Path -LiteralPath $profileDir) { Remove-Item -LiteralPath $profileDir -Force -Recurse }
    }
}
