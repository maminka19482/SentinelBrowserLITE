<#
.SYNOPSIS
    Measures startup, memory and process count for each browser scenario.
.DESCRIPTION
    Launches the browser once per scenario with a throwaway profile, waits for the
    window to reach a settled state, samples the process tree and returns one object
    per measurement. The browser is a single native process - WinHTTP, QuickJS and GDI
    all run in it - so every sample must show one process, zero descendants and no web
    engine module or engine profile; anything else fails. Every run must also exit
    cleanly when its window is closed. Without -Url only the off-line scenarios run.
.PARAMETER Url
    Address for an extra live scenario. The wait requires a settled document title
    (not "New tab", "Loading", "Unable to open page" or a bare address) and a
    successful history entry for that address in the run's own profile.
.PARAMETER ExpectedTitle
    Regular expression the live document title must match. Requires -Url.
#>
#requires -Version 7.0
[CmdletBinding()]
param(
    [string]$Exe = "$PSScriptRoot/../build-release/SentinelBrowserLITE.exe",
    [ValidateRange(1, 100)][int]$Runs = 3,
    [string]$Url = '',
    [string]$ExpectedTitle = '',
    [ValidateRange(1000, 120000)][int]$ReadyTimeoutMs = 20000,
    [ValidateRange(0, 10000)][int]$SettleMs = 750
)
$ErrorActionPreference = 'Stop'

if (!(Test-Path -LiteralPath $Exe)) { throw 'Browser executable is missing.' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
if ($Url -match '^\s*--') { throw '-Url must be an address, not a browser switch.' }
if ($ExpectedTitle) {
    if (!$Url) { throw '-ExpectedTitle checks the live page, so -Url is required.' }
    try { $null = [regex]::new($ExpectedTitle) }
    catch { throw "-ExpectedTitle is not a valid regular expression: $($_.Exception.Message)" }
}
. "$PSScriptRoot/site.ps1"

$story = Join-Path $PSScriptRoot 'fixtures/story.html'
if (!(Test-Path -LiteralPath $story)) { throw "Fixture is missing: $story" }

$titleSuffix = ' - Sentinel Browser Lite'
$titlesThatAreNotReady = @('^New tab$', '^Loading', '^Preparing Reader', '^Unable to open page$',
                           '^Reader unavailable$', '^https?://')
$engineModules = '^(WebView2Loader|libcef|electron|msedgewebview2)'
$engineProcesses = '^(msedgewebview2|msedge|electron|chrome|libcef)'

function Get-DocumentTitle([string]$windowTitle) {
    if ($windowTitle -and $windowTitle.EndsWith($titleSuffix, [StringComparison]::Ordinal)) {
        return $windowTitle.Substring(0, $windowTitle.Length - $titleSuffix.Length)
    }
    return $windowTitle
}

# A settled title belongs to a page that actually rendered: placeholders, failures
# and the address-bar fallback for a titleless document are all rejected.
function Test-SettledTitle([string]$title) {
    if ([string]::IsNullOrWhiteSpace($title)) { return $false }
    foreach ($pattern in $titlesThatAreNotReady) {
        if ($title -match $pattern) { return $false }
    }
    return $true
}

function Get-WindowState([Diagnostics.Process]$target) {
    try { $target.Refresh() } catch { throw "Browser process is no longer available: $($_.Exception.Message)" }
    if ($target.HasExited) { throw "Browser exited before the page was ready (exit code $($target.ExitCode))." }
    try {
        [pscustomobject]@{
            Handle = $target.MainWindowHandle
            Window = $target.MainWindowTitle
            Title  = (Get-DocumentTitle $target.MainWindowTitle)
        }
    } catch {
        throw "Browser window state is unavailable: $($_.Exception.Message)"
    }
}

function Wait-Ready([Diagnostics.Process]$target, [string]$pattern, [int]$timeoutMs) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $note = 'no window yet'
    while ($watch.ElapsedMilliseconds -lt $timeoutMs) {
        $state = Get-WindowState $target
        if ($state.Handle -ne 0) {
            if ($state.Title -match $pattern) {
                return [pscustomobject]@{ Milliseconds = $watch.ElapsedMilliseconds; WindowTitle = $state.Window;
                                          Title = $state.Title; HistoryTitle = $null }
            }
            $note = "window title '$($state.Window)' does not match '$pattern'"
        }
        Start-Sleep -Milliseconds 50
    }
    throw "Timed out after $timeoutMs ms waiting for '$pattern'. Last note: $note"
}

function Get-NormalizedUrl([string]$value) {
    if ([string]::IsNullOrWhiteSpace($value)) { return '' }
    $text = $value.Trim()
    $fragment = $text.IndexOf('#')
    if ($fragment -ge 0) { $text = $text.Substring(0, $fragment) }
    $scheme = $text.IndexOf('://')
    if ($scheme -ge 0) {
        $start = $scheme + 3
        $slash = $text.IndexOf('/', $start)
        if ($slash -lt 0) { $slash = $text.Length }
        $text = $text.Substring(0, $start) + $text.Substring($start, $slash - $start).ToLowerInvariant() + $text.Substring($slash)
    }
    return $text.TrimEnd('/')
}

function Read-HistoryEntries([string]$path) {
    $items = [Collections.Generic.List[object]]::new()
    if (!(Test-Path -LiteralPath $path)) { return ,$items }
    $share = [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete
    $stream = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, $share)
    try {
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8, $true)
        $text = $reader.ReadToEnd()
    } finally { $stream.Dispose() }
    foreach ($line in ($text -split "`r?`n")) {
        if ([string]::IsNullOrWhiteSpace($line)) { continue }
        $tab = $line.IndexOf("`t")
        if ($tab -lt 0) { $entryUrl = $line; $entryTitle = '' }
        else { $entryUrl = $line.Substring(0, $tab); $entryTitle = $line.Substring($tab + 1) }
        $items.Add([pscustomobject]@{ Url = $entryUrl.Trim(); Title = $entryTitle.Trim() })
    }
    return ,$items
}

function Find-HistoryEntry($entries, [string]$url) {
    $wanted = Get-NormalizedUrl $url
    if (!$wanted) { return $null }
    foreach ($entry in $entries) {
        if ((Get-NormalizedUrl $entry.Url) -eq $wanted) { return $entry }
    }
    return $null
}

function Wait-LiveReady([Diagnostics.Process]$target, [string]$url, [string]$pattern, [string]$profileDir, [int]$timeoutMs) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $historyPath = Join-Path $profileDir 'history.txt'
    $note = 'no window yet'
    while ($watch.ElapsedMilliseconds -lt $timeoutMs) {
        $state = Get-WindowState $target
        if ($state.Handle -ne 0) {
            if (!(Test-SettledTitle $state.Title)) {
                $note = "title is not settled: '$($state.Window)'"
            } elseif ($state.Title -notmatch $pattern) {
                $note = "title does not match '$pattern': '$($state.Window)'"
            } else {
                try {
                    $entries = Read-HistoryEntries $historyPath
                    $entry = Find-HistoryEntry $entries $url
                    if (!$entry) {
                        $note = "history has no entry for $url yet ($(@($entries).Count) recorded)"
                    } elseif (!(Test-SettledTitle $entry.Title)) {
                        $note = "history entry for $url has no page title yet: '$($entry.Title)'"
                    } else {
                        return [pscustomobject]@{ Milliseconds = $watch.ElapsedMilliseconds; WindowTitle = $state.Window;
                                                  Title = $state.Title; HistoryTitle = $entry.Title }
                    }
                } catch {
                    $note = "history is unreadable: $($_.Exception.Message)"
                }
            }
        }
        Start-Sleep -Milliseconds 100
    }
    throw "Timed out after $timeoutMs ms waiting for a live page at $url matching '$pattern'. Last note: $note"
}

# A failed enumeration must not look like a process tree without children, so errors
# are retried once and then rethrown with the reason attached.
function Get-ChildMap {
    $failure = $null
    foreach ($attempt in 1..2) {
        try {
            $rows = @(Get-CimInstance Win32_Process -Property ProcessId, ParentProcessId -ErrorAction Stop)
            if ($rows.Count -eq 0) { throw 'Win32_Process returned no processes at all.' }
            $children = @{}
            foreach ($row in $rows) {
                $childId = [int]$row.ProcessId
                if ($childId -le 0) { continue }
                $parentId = [int]$row.ParentProcessId
                if (!$children.ContainsKey($parentId)) { $children[$parentId] = [Collections.Generic.List[int]]::new() }
                $children[$parentId].Add($childId)
            }
            return $children
        } catch {
            $failure = $_
            if ($attempt -lt 2) { Start-Sleep -Milliseconds 150 }
        }
    }
    throw "Could not enumerate the process tree, so children would be missing from the sample: $($failure.Exception.Message)"
}

function Measure-Tree([int]$rootId) {
    $children = Get-ChildMap
    $ids = [Collections.Generic.List[int]]::new()
    $seen = [Collections.Generic.HashSet[int]]::new()
    $ids.Add($rootId)
    [void]$seen.Add($rootId)
    for ($i = 0; $i -lt $ids.Count; $i++) {
        if ($ids.Count -gt 4096) { throw "Process tree under $rootId is implausibly large ($($ids.Count) entries); refusing to sample." }
        if (!$children.ContainsKey($ids[$i])) { continue }
        foreach ($childId in $children[$ids[$i]]) {
            if ($seen.Add($childId)) { $ids.Add($childId) }
        }
    }

    $private = 0L
    $working = 0L
    $count = 0
    $rootAlive = $false
    $descendants = [Collections.Generic.List[object]]::new()
    foreach ($processId in $ids) {
        $proc = Get-Process -Id $processId -ErrorAction Ignore
        if (!$proc) {
            if ($processId -ne $rootId) { $descendants.Add([pscustomobject]@{ Id = $processId; Name = 'exited' }) }
            continue
        }
        try {
            $private += $proc.PrivateMemorySize64
            $working += $proc.WorkingSet64
        } catch {
            $proc.Dispose()
            continue
        }
        $count++
        if ($processId -eq $rootId) { $rootAlive = $true }
        else { $descendants.Add([pscustomobject]@{ Id = $processId; Name = $proc.ProcessName }) }
        $proc.Dispose()
    }
    if (!$rootAlive) { return $null }
    [pscustomobject]@{
        TreeIds         = $ids.Count
        Processes       = $count
        Vanished        = $ids.Count - $count
        Descendants     = $descendants.Count
        DescendantList  = $descendants
        PrivateBytes    = $private
        WorkingSetBytes = $working
    }
}

function Get-ProcessSample([int]$rootId) {
    $sample = Measure-Tree $rootId
    if (!$sample) { Start-Sleep -Milliseconds 100; $sample = Measure-Tree $rootId }
    if (!$sample) { throw "Browser process $rootId exited while its tree was being sampled." }
    if ($sample.Processes -lt 1) { throw "Process tree under $rootId sampled zero live processes." }
    if ($sample.Descendants -gt 0) {
        $list = ($sample.DescendantList | ForEach-Object { "$($_.Name)#$($_.Id)" }) -join ', '
        throw "Browser process $rootId started $($sample.Descendants) child process(es) - $list. The native build runs alone."
    }
    return $sample
}

# The engine must be absent from the running app as well as from its tree.
function Assert-Native([Diagnostics.Process]$target, [string]$profileDir, [string]$scenario) {
    if (Test-Path -LiteralPath (Join-Path $profileDir 'WebView2')) {
        throw "The '$scenario' run created the old web engine profile folder in $profileDir."
    }
    $names = $null
    try { $names = @($target.Modules | ForEach-Object ModuleName) }
    catch { throw "Cannot read the modules of the '$scenario' run: $($_.Exception.Message)" }
    $engine = @($names | Where-Object { $_ -match $engineModules })
    if ($engine.Count) { throw "The '$scenario' run has web engine module(s) loaded: $($engine -join ', ')." }
    return $engine.Count
}

# Closing the window must end the process on its own; the report says whether it did.
function Close-App([Diagnostics.Process]$target) {
    if (!$target) { return [pscustomobject]@{ Clean = $false; Milliseconds = 0 } }
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $clean = $false
    try {
        if (!$target.HasExited) {
            if ($target.CloseMainWindow() -and $target.WaitForExit(5000)) { $clean = $true }
            elseif (!$target.HasExited) {
                $target.Kill($true)
                [void]$target.WaitForExit(4000)
            }
        }
    } catch {
    } finally {
        try { $target.Dispose() } catch { }
    }
    [pscustomobject]@{ Clean = $clean; Milliseconds = $watch.ElapsedMilliseconds }
}

$scratch = Join-Path ([IO.Path]::GetTempPath()) "Sbl-measure-$([guid]::NewGuid())"
New-Item -ItemType Directory -Path $scratch | Out-Null
$site = $null
$app = $null
$results = [Collections.Generic.List[object]]::new()

try {
    $site = Start-TestSite
    $scenarios = [Collections.Generic.List[object]]::new()
    $scenarios.Add([pscustomobject]@{ Name = 'native'; Argument = @(); Title = '^New tab$'; Live = $false })
    $scenarios.Add([pscustomobject]@{ Name = 'reader'; Argument = @('--reader', $story); Title = '^Reader:.*story\.html$'; Live = $false })
    $scenarios.Add([pscustomobject]@{ Name = 'fixture'; Argument = @("$($site.Url)/"); Title = '^JavaScript ready$'; Live = $false })
    if ($Url) {
        $livePattern = if ($ExpectedTitle) { $ExpectedTitle } else { '.+' }
        $scenarios.Add([pscustomobject]@{ Name = 'live'; Argument = @($Url); Title = $livePattern; Live = $true })
    }

    foreach ($run in 1..$Runs) {
        foreach ($scenario in $scenarios) {
            $profileDir = Join-Path $scratch "run$run-$($scenario.Name)"
            $psi = [Diagnostics.ProcessStartInfo]::new($Exe)
            $psi.ArgumentList.Add('--profile')
            $psi.ArgumentList.Add($profileDir)
            foreach ($extra in $scenario.Argument) { $psi.ArgumentList.Add($extra) }
            $app = [Diagnostics.Process]::Start($psi)
            try {
                if ($scenario.Live) {
                    $ready = Wait-LiveReady -Target $app -Url $Url -Pattern $scenario.Title -ProfileDir $profileDir -TimeoutMs $ReadyTimeoutMs
                } else {
                    $ready = Wait-Ready -Target $app -Pattern $scenario.Title -TimeoutMs $ReadyTimeoutMs
                }
                if ($SettleMs) { Start-Sleep -Milliseconds $SettleMs }
                $app.Refresh()
                if ($app.HasExited) { throw "Browser exited before '$($scenario.Name)' was sampled (exit code $($app.ExitCode))." }
                $engineModulesLoaded = Assert-Native $app $profileDir $scenario.Name
                $sample = Get-ProcessSample $app.Id

                $closing = $app
                $app = $null
                $exit = Close-App $closing
                if (!$exit.Clean) {
                    throw "The browser did not exit cleanly when the '$($scenario.Name)' window was closed ($($exit.Milliseconds) ms)."
                }
                $results.Add([pscustomobject]@{
                    Scenario            = $scenario.Name
                    Run                 = $run
                    Timestamp           = (Get-Date).ToString('o')
                    Title               = $ready.Title
                    TitlePattern        = $scenario.Title
                    HistoryTitle        = $ready.HistoryTitle
                    WindowTitle         = $ready.WindowTitle
                    WindowReadyMs       = $ready.Milliseconds
                    Processes           = $sample.Processes
                    TreeIds             = $sample.TreeIds
                    Vanished            = $sample.Vanished
                    Descendants         = $sample.Descendants
                    EngineModules       = $engineModulesLoaded
                    PrivateMemorySize64 = $sample.PrivateBytes
                    WorkingSet64        = $sample.WorkingSetBytes
                    ExitCleanMs         = $exit.Milliseconds
                })
            } finally {
                if ($app) { [void](Close-App $app); $app = $null }
            }
        }
    }

    $stray = @(Get-CimInstance Win32_Process -ErrorAction Ignore | Where-Object {
        $_.ProcessId -ne $PID -and $_.CommandLine -like "*$scratch*" -and $_.Name -match $engineProcesses
    })
    if ($stray.Count) { throw "Web engine processes still reference the measurement profiles: $($stray.ProcessId -join ', ')" }
} finally {
    if ($app) { [void](Close-App $app) }
    if ($site) {
        try { Stop-TestSite $site }
        catch { Write-Warning "Test site cleanup failed: $($_.Exception.Message)" }
    }
    if (Test-Path -LiteralPath $scratch) { Remove-Item -Recurse -Force $scratch -ErrorAction SilentlyContinue }
}

$results
