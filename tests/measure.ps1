param(
    [string]$Exe = "$PSScriptRoot/../build/SentinelBrowserLITE.exe",
    [ValidateRange(1, 100)][int]$Runs = 3,
    [string]$Url = ''
)
$ErrorActionPreference = 'Stop'
if (!(Test-Path -LiteralPath $Exe)) { throw 'Browser executable is missing.' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
. "$PSScriptRoot/site.ps1"

function Wait-Ready([Diagnostics.Process]$target, [string]$pattern) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    do {
        $target.Refresh()
        if ($target.HasExited) { throw "Browser exited before the window was ready ($($target.ExitCode))" }
        if ($target.MainWindowHandle -ne 0 -and $target.MainWindowTitle -match $pattern) {
            return $watch.ElapsedMilliseconds
        }
        Start-Sleep -Milliseconds 50
    } while ($watch.ElapsedMilliseconds -lt 20000)
    throw "Timed out waiting for '$pattern'. Title: '$($target.MainWindowTitle)'"
}

function Get-TreeSample([int]$rootId) {
    $children = @{}
    foreach ($row in Get-CimInstance Win32_Process -Property ProcessId, ParentProcessId -ErrorAction SilentlyContinue) {
        $parent = [int]$row.ParentProcessId
        if (!$children.ContainsKey($parent)) { $children[$parent] = [Collections.Generic.List[int]]::new() }
        $children[$parent].Add([int]$row.ProcessId)
    }
    $ids = [Collections.Generic.List[int]]::new()
    $ids.Add($rootId)
    for ($i = 0; $i -lt $ids.Count; $i++) {
        foreach ($child in @($children[$ids[$i]])) {
            if ($child -and !$ids.Contains($child)) { $ids.Add($child) }
        }
    }
    $procs = @(Get-Process -Id $ids -ErrorAction SilentlyContinue)
    $private = 0L
    $working = 0L
    foreach ($p in $procs) {
        $private += $p.PrivateMemorySize64
        $working += $p.WorkingSet64
    }
    [pscustomobject]@{ Processes = $procs.Count; PrivateBytes = $private; WorkingSetBytes = $working }
}

function Close-App {
    if ($app -and !$app.HasExited) {
        [void]$app.CloseMainWindow()
        if (!$app.WaitForExit(4000)) { $app.Kill($true); [void]$app.WaitForExit(4000) }
    }
}

$story = Join-Path $PSScriptRoot 'fixtures/story.html'
$scratch = Join-Path ([IO.Path]::GetTempPath()) "Sbl-measure-$([guid]::NewGuid())"
New-Item -ItemType Directory -Path $scratch | Out-Null
$site = Start-TestSite
$app = $null

$scenarios = @(
    [pscustomobject]@{ Name = 'native'; Argument = @(); Title = 'New tab' }
    [pscustomobject]@{ Name = 'reader'; Argument = @('--reader', $story); Title = 'Reader.*story.html' }
    [pscustomobject]@{ Name = 'fixture'; Argument = @("$($site.Url)/"); Title = 'JavaScript ready' }
)
if ($Url) { $scenarios += [pscustomobject]@{ Name = 'live'; Argument = @($Url); Title = '.+' } }

$results = [Collections.Generic.List[object]]::new()
try {
    foreach ($run in 1..$Runs) {
        foreach ($scenario in $scenarios) {
            $profileDir = Join-Path $scratch "run$run-$($scenario.Name)"
            $psi = [Diagnostics.ProcessStartInfo]::new($Exe)
            $psi.ArgumentList.Add('--profile')
            $psi.ArgumentList.Add($profileDir)
            foreach ($extra in $scenario.Argument) { $psi.ArgumentList.Add($extra) }
            $app = [Diagnostics.Process]::Start($psi)
            $readyMs = Wait-Ready $app $scenario.Title
            Start-Sleep -Milliseconds 750
            $sample = Get-TreeSample $app.Id
            $results.Add([pscustomobject]@{
                Scenario           = $scenario.Name
                Run                = $run
                Timestamp          = (Get-Date).ToString('o')
                WindowReadyMs      = $readyMs
                Processes          = $sample.Processes
                PrivateMemorySize64 = $sample.PrivateBytes
                WorkingSet64       = $sample.WorkingSetBytes
            })
            Close-App
            $app = $null
        }
    }
    $results | Format-Table -AutoSize
    return $results
} finally {
    Close-App
    Stop-TestSite $site
    if (Test-Path -LiteralPath $scratch) { Remove-Item -Recurse -Force $scratch -ErrorAction SilentlyContinue }
}
