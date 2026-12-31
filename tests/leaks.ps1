#requires -Version 7.0
# Leak check: launches the browser once with a throwaway profile and repeats real tab work.
# The browser is a single native process - WinHTTP for requests, QuickJS for scripts, GDI for
# paint - so no helper process is ever expected: every sample must show zero descendants, and an
# engine module or engine process is a failure. Each cycle opens a second web tab, navigates the
# fixture, enters and leaves Reader, closes that tab and returns to the first live tab; each batch
# also opens and closes a blank tab, closes a tab straight out of Reader and closes a tab while
# its page is still loading. The post-warmup state plus three checkpoints are held to fixed drift
# limits and to zero children, then the last live tab is closed behind a native blank tab, the
# surviving window must still request and show a page, and the app must exit cleanly. All input is
# posted messages plus bounded WM_SETTEXT/WM_GETTEXT on this app's own child windows; no keyboard
# or global input.
param(
    [string]$Exe = "$PSScriptRoot/../build-release/SentinelBrowserLITE.exe",
    [ValidateRange(6, 400)][int]$Cycles = 30,
    [switch]$ImageHeavy,
    [switch]$Diagnose,
    [switch]$TraceObjects
)
$ErrorActionPreference = 'Stop'
if (!(Test-Path -LiteralPath $Exe)) { throw 'Browser executable is missing.' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
. "$PSScriptRoot/site.ps1"

$Warmup = 5; $SettleMs = 1200
$MaxNativeGrowth = 8MB; $MaxHandleDrift = 24
$MaxGdiDrift = 3; $MaxUserDrift = 3; $MaxChildDrift = 0
$NewTab = 102; $CloseTab = 103; $ReadPage = 107; $Address = 101; $Go = 110; $TabBase = 1000
$Live = '^JavaScript ready'; $Reader = '^Reader: JavaScript ready'; $Blank = '^New tab'
$EngineModules = '^(WebView2Loader|libcef|electron|msedgewebview2)'

Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class SblLeak {
  public const uint WM_SETTEXT = 0xC, WM_GETTEXT = 0xD, BM_CLICK = 0xF5;
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr hwnd, int id);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint message, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr hwnd);
  [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr hwnd);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern IntPtr SendMessageTimeout(IntPtr hwnd, uint msg, IntPtr w, string text, uint flags, uint timeout, out IntPtr result);
  [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern IntPtr SendMessageTimeout(IntPtr hwnd, uint msg, IntPtr w, StringBuilder l, uint flags, uint timeout, out IntPtr result);
  [DllImport("user32.dll")] public static extern uint GetGuiResources(IntPtr process, uint flags);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindowExW(IntPtr parent, IntPtr after, string cls, string title);
  [DllImport("user32.dll")] static extern int GetWindowThreadProcessId(IntPtr w, out int pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr w, StringBuilder b, int n);
  public static string[] Classes(IntPtr parent, int id) {
    var names = new System.Collections.Generic.List<string>();
    var buffer = new StringBuilder(128);
    IntPtr w = IntPtr.Zero;
    while ((w = FindWindowExW(parent, w, null, null)) != IntPtr.Zero) {
      GetWindowThreadProcessId(w, out int pid);
      if (pid == id && GetClassName(w, buffer, buffer.Capacity) > 0) names.Add(buffer.ToString());
    }
    return names.ToArray();
  }
  [DllImport("user32.dll")] static extern bool GetScrollRange(IntPtr hwnd, int bar, out int min, out int max);
  public static int PageHeight(IntPtr parent) {
    var page = FindWindowExW(parent, IntPtr.Zero, "SentinelReader", null);
    int min, max;
    return page != IntPtr.Zero && GetScrollRange(page, 1, out min, out max) ? max + 1 : 0;
  }
  [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr OpenProcess(uint access, bool inherit, int id);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool CloseHandle(IntPtr handle);
}
'@

$proc = $null
function Control([int]$id) { [SblLeak]::GetDlgItem($proc.MainWindowHandle, $id) }
function Get-Text([int]$id) {
    $hwnd = Control $id
    if ($hwnd -eq [IntPtr]::Zero) { return '' }
    $buffer = [Text.StringBuilder]::new(512); $result = [IntPtr]::Zero
    $sent = [SblLeak]::SendMessageTimeout($hwnd, [SblLeak]::WM_GETTEXT, [IntPtr]512, $buffer, 3, 2000, [ref]$result)
    if ($sent -eq [IntPtr]::Zero) { throw "WM_GETTEXT timed out for control $id." }
    return $buffer.ToString()
}
function TabText([int]$index) { Get-Text ($TabBase + $index) }
function Window-State {
    $window = $proc.MainWindowHandle
    "minimized=$([SblLeak]::IsIconic($window)) enabled=$([SblLeak]::IsWindowEnabled($window)) foreground=$([SblLeak]::GetForegroundWindow() -eq $window)"
}
function Wait-For([scriptblock]$check, [string]$label, [int]$timeoutMs = 15000) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    do {
        $proc.Refresh()
        if ($proc.HasExited) { throw "Browser exited while waiting for $label (exit code $($proc.ExitCode))." }
        if (& $check) { return }
        Start-Sleep -Milliseconds 45
    } while ($watch.ElapsedMilliseconds -lt $timeoutMs)
    $tabs = try {
        $details = foreach ($i in 0..5) {
            $h = Control ($TabBase + $i)
            if ($h -ne [IntPtr]::Zero) { "Tab$i($h)='$(TabText $i)'" }
        }
        " Cycle=$cycle, window=$($proc.MainWindowHandle), address='$(Get-Text $Address)', requests=$(PageRequests), $($details -join ' ')"
    } catch { " Could not read test state: $_" }
    throw "Timed out after $timeoutMs ms waiting for $label. Window: '$($proc.MainWindowTitle)' $(Window-State)$tabs"
}
function Wait-Title([string]$pattern) { Wait-For { $proc.MainWindowTitle -match $pattern } "window title /$pattern/" 20000 }
function Click([int]$id) {
    $hwnd = Control $id
    if (($hwnd -eq [IntPtr]::Zero) -or ![SblLeak]::IsWindowEnabled($hwnd)) { throw "Control $id is unavailable." }
    if (![SblLeak]::PostMessage($hwnd, [SblLeak]::BM_CLICK, 0, 0)) { throw "Control $id did not accept the click." }
}
function Navigate([string]$url) {
    $edit = Control $Address
    if ($edit -eq [IntPtr]::Zero) { throw 'Address box is missing.' }
    $result = [IntPtr]::Zero
    $sent = [SblLeak]::SendMessageTimeout($edit, [SblLeak]::WM_SETTEXT, [IntPtr]::Zero, $url, 3, 2000, [ref]$result)
    if (($sent -eq [IntPtr]::Zero) -or !$result) { throw 'Address box refused the address.' }
    if ((Get-Text $Address) -ne $url) { throw 'Address box did not keep the address.' }
    Click $Go
}
function Wait-Baseline { Wait-For { (TabText 0) -eq 'JavaScript ready' } 'first live tab awake' }
function Wait-TabGone([int]$index) { Wait-For { (Control ($TabBase + $index)) -eq [IntPtr]::Zero } "tab $index removed" }

# A failed enumeration must not look like a process tree without children, so errors are
# retried and then rethrown with the reason attached.
function Get-ChildMap {
    $failure = $null
    foreach ($attempt in 1..2) {
        try {
            $rows = @(Get-CimInstance Win32_Process -Property ProcessId, ParentProcessId -ErrorAction Stop)
            if ($rows.Count -eq 0) { throw 'Win32_Process returned no processes.' }
            $map = @{}
            foreach ($row in $rows) {
                $child = [int]$row.ProcessId
                if ($child -le 0) { continue }
                $parent = [int]$row.ParentProcessId
                if (!$map.ContainsKey($parent)) { $map[$parent] = [Collections.Generic.List[int]]::new() }
                $map[$parent].Add($child)
            }
            return $map
        } catch { $failure = $_; if ($attempt -lt 2) { Start-Sleep -Milliseconds 150 } }
    }
    throw "Could not enumerate the process tree: $($failure.Exception.Message)"
}
function Get-Descendants {
    $map = Get-ChildMap
    $ids = [Collections.Generic.List[int]]::new(); $seen = [Collections.Generic.HashSet[int]]::new()
    $ids.Add($proc.Id); [void]$seen.Add($proc.Id)
    for ($i = 0; $i -lt $ids.Count; $i++) {
        if ($ids.Count -gt 4096) { throw 'Process tree is implausibly large; refusing to sample.' }
        if (!$map.ContainsKey($ids[$i])) { continue }
        foreach ($child in $map[$ids[$i]]) { if ($seen.Add($child)) { $ids.Add($child) } }
    }
    $found = [Collections.Generic.List[object]]::new()
    foreach ($id in $ids) {
        if ($id -eq $proc.Id) { continue }
        $p = Get-Process -Id $id -ErrorAction Ignore
        if (!$p) { $found.Add([pscustomobject]@{ Id = $id; Name = 'exited' }); continue }
        try { $found.Add([pscustomobject]@{ Id = $id; Name = $p.ProcessName }) } finally { $p.Dispose() }
    }
    return ,$found
}
function Assert-Alone([string]$stage) {
    $rows = $null
    foreach ($attempt in 1..3) {
        try {
            $rows = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($proc.Id)" -ErrorAction Stop)
            break
        } catch {
            if ($attempt -eq 3) { throw "Could not enumerate child processes at '$stage': $($_.Exception.Message)" }
            Start-Sleep -Milliseconds 120
        }
    }
    if ($rows.Count) {
        $list = ($rows | ForEach-Object { "$($_.Name)#$($_.ProcessId)" }) -join ', '
        throw "$stage`: the browser started $($rows.Count) child process(es) - $list. The native build runs alone."
    }
}
function Get-EngineModules([Diagnostics.Process]$target) {
    $names = $null
    try { $names = @($target.Modules | ForEach-Object ModuleName) }
    catch { throw "Cannot read the modules of process $($target.Id): $($_.Exception.Message)" }
    return ,@($names | Where-Object { $_ -match $EngineModules })
}
function Get-Gui([int]$kind) {
    $handle = [SblLeak]::OpenProcess(0x0400, $false, $proc.Id)
    if ($handle -eq [IntPtr]::Zero) { throw "Cannot query GDI/USER counts for process $($proc.Id)." }
    try { return [SblLeak]::GetGuiResources($handle, $kind) } finally { [void][SblLeak]::CloseHandle($handle) }
}
function Trace-Objects([string]$label) {
    $proc.Refresh()
    $classes = foreach ($parent in [IntPtr]::Zero, [IntPtr](-3), $proc.MainWindowHandle) {
        [SblLeak]::Classes($parent, $proc.Id)
    }
    $summary = ($classes | Group-Object | ForEach-Object { "$($_.Name):$($_.Count)" }) -join ' '
    $modules = @($proc.Modules | ForEach-Object ModuleName)
    if ($script:priorModules) {
        $added = @($modules | Where-Object { $_ -notin $script:priorModules })
        if ($added) { Write-Host "${label}: loaded $($added -join ', ')" }
    }
    $script:priorModules = $modules
    Write-Host "${label}: handles=$($proc.HandleCount) threads=$($proc.Threads.Count) USER=$(Get-Gui 1) windows=$($classes.Count) $summary $(Window-State)"
}
function Get-Sample([string]$label) {
    if ($TraceObjects) { Trace-Objects $label }
    $children = Get-Descendants
    if ($children.Count) {
        $list = ($children | ForEach-Object { "$($_.Name)#$($_.Id)" }) -join ', '
        throw "Sample '$label' found $($children.Count) descendant process(es) - $list. A native build has none."
    }
    $native = Get-Process -Id $proc.Id -ErrorAction Ignore
    if (!$native) { throw 'The browser process vanished while it was sampled.' }
    try {
        $engine = Get-EngineModules $native
        if ($engine.Count) { throw "Sample '$label' has web engine module(s) loaded: $($engine -join ', ')." }
        $private = $native.PrivateMemorySize64
        if ($private -le 0) { throw "Sample '$label' could not read private bytes of process $($proc.Id)." }
        return [pscustomobject]@{
            Label = $label; NativeBytes = $private; NativeMB = [Math]::Round($private / 1MB, 1)
            Handles = $native.HandleCount; Gdi = (Get-Gui 0); User = (Get-Gui 1)
            Children = 0; Engine = 0
        }
    } finally { $native.Dispose() }
}
function Write-Sample($sample) {
    $script:rows.Add([pscustomobject]@{
        Sample = $sample.Label; NativeMB = $sample.NativeMB; Handles = $sample.Handles; GDI = $sample.Gdi
        USER = $sample.User; Children = $sample.Children; Engine = $sample.Engine
    })
    $script:rows | Format-Table -AutoSize | Out-String -Width 110 | Write-Host
}

# One cycle shape: 'full' enters and leaves Reader then closes the tab, 'reader' closes the
# tab straight out of Reader, 'blank' opens and closes a native tab. All end on tab 0.
function Invoke-Cycle([string]$url, [string]$shape = 'full') {
    if ($shape -eq 'blank') { Click $NewTab; Wait-Title $Blank }
    else {
        Click $NewTab; Wait-Title $Blank; Navigate $url; Wait-Title $Live
        Wait-For { [SblLeak]::IsWindowEnabled((Control $ReadPage)) } 'Reader available' 15000
        Wait-For { (TabText 1) -eq 'JavaScript ready' } 'second tab loaded'
        if ($ImageHeavy) {
            # No intrinsic dimensions are declared. Each successfully decoded image adds 1000px.
            Wait-For { [SblLeak]::PageHeight($proc.MainWindowHandle) -ge $storyHeight + 1999 } 'both gallery images to be laid out'
        }
        Click $ReadPage; Wait-Title $Reader
        Wait-For { (TabText 1) -eq 'Reader: JavaScript ready' } 'second tab in Reader'
        if ($shape -eq 'full') {
            Click $ReadPage; Wait-Title $Live
            Click ($TabBase + 0); Wait-Baseline
            Click ($TabBase + 1); Wait-Title $Live
        }
    }
    Click $CloseTab; Wait-Title $Live; Wait-TabGone 1
    Click ($TabBase + 0); Wait-Baseline
    Assert-Alone "closing a '$shape' cycle tab"
}
# A tab closed while its page is still in flight must not leave a pending request, script
# context or timer behind; /slow both answers late and arms a DOM timer.
function Invoke-ClosedLoad([string]$slowUrl) {
    Click $NewTab; Wait-Title $Blank
    Navigate $slowUrl
    Wait-For { (TabText 1) -match '^Loading' } 'second tab still loading' 15000
    Click $CloseTab; Wait-Title $Live; Wait-TabGone 1
    Click ($TabBase + 0); Wait-Baseline
    Assert-Alone 'closing a tab while its page was still loading'
}

$profileDir = Join-Path ([IO.Path]::GetTempPath()) "Sbl-leaks-$([guid]::NewGuid())"
$site = Start-TestSite
$url = if ($ImageHeavy) { "$($site.Url)/gallery" } else { "$($site.Url)/" }
$slowUrl = "$($site.Url)/slow"
$samples = [Collections.Generic.List[object]]::new()
$rows = [Collections.Generic.List[object]]::new()
function PageRequests { @(Receive-Job $site.Job -Keep | Where-Object { $_ -eq ([uri]$url).AbsolutePath }).Count }
function SiteRequests { @(Receive-Job $site.Job -Keep).Count }

try {
    $psi = [Diagnostics.ProcessStartInfo]::new($Exe)
    $psi.ArgumentList.Add('--profile'); $psi.ArgumentList.Add($profileDir); $psi.ArgumentList.Add("$($site.Url)/")
    $script:proc = [Diagnostics.Process]::Start($psi)
    Wait-For { $proc.MainWindowHandle -ne 0 } 'native window'
    Wait-Title $Live
    Wait-For { [SblLeak]::PageHeight($proc.MainWindowHandle) -gt 0 } 'initial page layout'
    $storyHeight = [SblLeak]::PageHeight($proc.MainWindowHandle)
    if ($ImageHeavy) { Write-Host "Base story height: $storyHeight pixels. Each gallery adds two 1000 by 1000 images." }
    Assert-Alone 'startup'
    $startupSample = Get-Sample 'startup'
    Write-Sample $startupSample

    if ($Diagnose) {
        function Point($name) {
            Start-Sleep -Milliseconds 700
            $proc.Refresh()
            $children = Get-Descendants
            $native = Get-Process -Id $proc.Id -ErrorAction Ignore
            try {
                $modules = if ($native) { Get-EngineModules $native } else { @('gone') }
                $currentModules = @($native.Modules | ForEach-Object ModuleName)
                if ($script:priorModules) {
                    $new = @($currentModules | Where-Object { $_ -notin $script:priorModules })
                    if ($new) { Write-Host "${name}: loaded $($new -join ', ')" }
                }
                $script:priorModules = $currentModules
            }
            finally { if ($native) { $native.Dispose() } }
            Write-Host "$name handles $($proc.HandleCount) GDI $(Get-Gui 0) USER $(Get-Gui 1) children $($children.Count) engine modules $($modules.Count)"
        }
        Point 'start'
        foreach ($n in 1..10) { Invoke-Cycle $url 'blank' }
        Point '10 blank'
        foreach ($n in 1..10) { Click $ReadPage; Wait-Title $Reader; Click $ReadPage; Wait-Title $Live }
        Point '10 reader toggles'
        Click $NewTab; Wait-Title $Blank; Navigate "$($site.Url)/next"; Wait-Title '^Next page'
        Point 'second web tab'
        foreach ($n in 1..10) { Click 1000; Wait-Title $Live; Click 1001; Wait-Title '^Next page' }
        Point '10 pairs of switches'
        Click $CloseTab; Wait-Title $Live
        foreach ($n in 1..10) {
            Click $NewTab; Wait-Title $Blank; Navigate "$($site.Url)/next"; Wait-Title '^Next page'
            Click $CloseTab; Wait-Title $Live; Wait-TabGone 1
        }
        Point '10 new web and close'
        foreach ($n in 1..10) { Invoke-Cycle $url }
        Point '10 full cycles'
        foreach ($n in 1..10) { Invoke-ClosedLoad $slowUrl }
        Point '10 closed-loading tabs'
        foreach ($n in 1..10) { Navigate "$($site.Url)/next"; Wait-Title '^Next page'; Navigate $url; Wait-Title $Live }
        Point '10 navigation pairs'
        Click $NewTab; Wait-Title $Blank; Click 1000; Wait-Title $Live
        Click $CloseTab; Wait-Title $Blank; Wait-TabGone 1
        Start-Sleep -Seconds 3
        Point 'all web tabs closed'
        return
    }
    Write-Host "Drift limits: native private +$($MaxNativeGrowth / 1MB) MiB, handles +$MaxHandleDrift, GDI +$MaxGdiDrift, USER +$MaxUserDrift, descendants +$MaxChildDrift."

    Write-Host "Warming up with $Warmup cycles at $url."
    foreach ($i in 1..$Warmup) { Invoke-Cycle $url }
    Invoke-ClosedLoad $slowUrl
    Start-Sleep -Milliseconds $SettleMs
    $samples.Add((Get-Sample 'warmup')); Write-Sample $samples[0]

    $marks = @(foreach ($k in 1..3) { [Math]::Max(1, [int][Math]::Round($Cycles * $k / 3)) }) | Sort-Object -Unique
    if ($marks.Count -lt 3) { throw "Cycles=$Cycles cannot produce three distinct checkpoints." }
    Write-Host "Measured cycles: $Cycles; checkpoints at $($marks -join ', ')."

    foreach ($cycle in 1..$Cycles) {
        Invoke-Cycle $url
        if ($marks -contains $cycle) {
            Invoke-Cycle $url 'blank'
            Invoke-Cycle $url 'reader'
            Invoke-ClosedLoad $slowUrl
            Start-Sleep -Milliseconds $SettleMs
            $samples.Add((Get-Sample "cycle $cycle")); Write-Sample $samples[-1]
        } elseif ($cycle % 10 -eq 0) {
            if ($TraceObjects) { Trace-Objects "cycle $cycle" }
            else { Write-Host "  cycle $cycle done." }
        }
    }

    $requests = PageRequests
    if ($ImageHeavy) {
        foreach ($image in '/one.bmp','/two.bmp') {
            $count = @(Receive-Job $site.Job -Keep | Where-Object { $_ -eq $image }).Count
            if ($count -ne $requests) { throw "Expected $requests downloads of $image, got $count." }
        }
    }
    Write-Host "Fixture requests served: $requests (at least $Cycles expected)."
    if ($requests -lt $Cycles) { throw "Only $requests fixture requests arrived, so some cycles did not navigate." }

    $first = $samples[0]
    $peak = { param($name) ($samples | Measure-Object $name -Maximum).Maximum }
    $drift = @(
        @('Native private memory (MiB)', (((& $peak NativeBytes) - $first.NativeBytes) / 1MB), ($MaxNativeGrowth / 1MB)),
        @('Native handles', ((& $peak Handles) - $first.Handles), $MaxHandleDrift),
        @('GDI objects', ((& $peak Gdi) - $first.Gdi), $MaxGdiDrift),
        @('USER objects', ((& $peak User) - $first.User), $MaxUserDrift),
        @('Descendant processes', ((& $peak Children) - $first.Children), $MaxChildDrift)
    )
    $problems = @()
    Write-Host "`nPeak drift over every checkpoint against the post-warmup sample, with limits:"
    foreach ($row in $drift) {
        Write-Host ("  {0}: {1:N1} (limit +{2:N0})" -f $row[0], $row[1], $row[2])
        if ($row[1] -gt $row[2]) { $problems += "$($row[0]) drifted by $($row[1]) (limit +$($row[2]))" }
    }

    Write-Host "`nClosing the last live tab behind a native blank tab."
    Click $NewTab; Wait-Title $Blank
    Assert-Alone 'opening the blank tab'
    $blankSample = Get-Sample 'blank native tab'; Write-Sample $blankSample
    Click ($TabBase + 0); Wait-Title $Live
    $requestsBefore = SiteRequests
    Click $CloseTab; Wait-Title $Blank; Wait-TabGone 1
    if ((TabText 0) -ne 'New tab') { throw "The remaining tab is '$(TabText 0)', not a native blank tab." }
    $proc.Refresh()
    if ($proc.HasExited) { throw 'The browser exited when its last web tab was closed.' }
    $closedSample = Get-Sample 'last web tab closed'; Write-Sample $closedSample

    Write-Host 'Proving the surviving window still works by loading the fixture again.'
    Navigate "$($site.Url)/next"; Wait-Title '^Next page'
    if ((TabText 0) -ne 'Next page') { throw "The reused window shows tab '$(TabText 0)' instead of the page it loaded." }
    if ((SiteRequests) -le $requestsBefore) { throw 'The surviving window served no request, so it is not usable.' }
    Assert-Alone 'loading a page in the surviving window'
    $reuseSample = Get-Sample 'reused native window'; Write-Sample $reuseSample

    Write-Host 'Closing the browser with a live page open.'
    $appStart = $proc.StartTime
    if (!$proc.CloseMainWindow()) { throw 'The browser window refused to close.' }
    if (!$proc.WaitForExit(8000)) { throw 'The browser did not exit within 8000 ms.' }
    if ($proc.ExitCode -ne 0) { throw "The browser exited with code $($proc.ExitCode), not 0." }
    $zombie = Get-Process -Id $proc.Id -ErrorAction Ignore
    if ($zombie) {
        $same = $true
        try { if ($zombie.StartTime -ne $appStart) { $same = $false } } catch { }
        $zombie.Dispose()
        if ($same) { throw "Browser process $($proc.Id) is still running after exit." }
    }
    $stray = @()
    foreach ($i in 1..50) {
        $stray = @(Get-CimInstance Win32_Process -ErrorAction Ignore | Where-Object {
            $_.ProcessId -ne $PID -and $_.CommandLine -like "*$profileDir*" -and
            $_.Name -match '^(msedgewebview2|msedge|electron|chrome|libcef)'
        })
        if (!$stray.Count) { break }
        Start-Sleep -Milliseconds 100
    }
    if ($stray.Count) { throw "Web engine processes still reference the test profile: $($stray.ProcessId -join ', ')" }
    $engineProfile = Join-Path $profileDir 'WebView2'
    if (Test-Path -LiteralPath $engineProfile) { throw "The browser created the old web engine profile folder: $engineProfile" }

    if ($problems) { throw "Leak limits exceeded:`n  - $($problems -join "`n  - ")" }
    Write-Host 'Leak test passed.'
} finally {
    if ($proc -and !$proc.HasExited) {
        [void]$proc.CloseMainWindow()
        if (!$proc.WaitForExit(6000)) { $proc.Kill($true) }
    }
    Stop-TestSite $site
    for ($i = 0; $i -lt 20 -and (Test-Path -LiteralPath $profileDir); $i++) {
        Remove-Item -Recurse -Force -LiteralPath $profileDir -ErrorAction SilentlyContinue
        if (Test-Path -LiteralPath $profileDir) { Start-Sleep -Milliseconds 150 }
    }
    if (Test-Path -LiteralPath $profileDir) { Write-Warning "Left temp profile behind: $profileDir" }
}
