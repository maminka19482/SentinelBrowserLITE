param(
    [string]$Exe='build-load-profile/SentinelBrowserLITE.exe',
    [string]$Url='https://browserbench.org/JetStream3.0/',
    [string]$Output='build-load-profile/runs',
    [int]$Width=1550, [int]$Height=800, [int]$SettleMs=4000,
    [int]$TimeoutMs=90000, [double]$LimitMB=70,
    [switch]$Scroll, [switch]$Disclosure, [switch]$RequireTrace,
    [switch]$PageOnly, [string[]]$Steps = @()
)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/desktop.ps1"
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class ProfileView {
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr w);
    [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr w,int command);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr w,out System.Drawing.Rectangle rect);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr w,IntPtr dc,uint flags);
    [DllImport("user32.dll")] public static extern bool GetScrollRange(IntPtr hwnd,int bar,out int min,out int max);
    [DllImport("user32.dll")] public static extern int GetScrollPos(IntPtr hwnd,int bar);
    [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr w,int x,int y,int width,int height,bool redraw);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr hwnd,ref System.Drawing.Point point);
    [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr hwnd,uint msg,IntPtr w,IntPtr l,uint flags,uint timeout,out IntPtr result);
    public static void Send(IntPtr hwnd,uint msg,IntPtr w,IntPtr l) {
        IntPtr result;
        if(SendMessageTimeout(hwnd,msg,w,l,2,5000,out result)==IntPtr.Zero) throw new TimeoutException("Unresponsive reader");
    }
}
'@ -ReferencedAssemblies System.Drawing.Primitives
# Use physical pixels consistently for window sizing, captures and posted pointer coordinates.
[void][ProfileView]::SetThreadDpiAwarenessContext([IntPtr](-4))

function Measure-Browser([string]$stage) {
    $proc.Refresh()
    if ($proc.HasExited) { throw 'Browser exited' }
    $min=0; $max=0
    [void][ProfileView]::GetScrollRange($page,1,[ref]$min,[ref]$max)
    $sample=[pscustomobject]@{
        ms=$clock.ElapsedMilliseconds; stage=$stage; privateBytes=$proc.PrivateMemorySize64
        cpuMs=[long]$proc.TotalProcessorTime.TotalMilliseconds
        workingSet=$proc.WorkingSet64; peakWorkingSet=$proc.PeakWorkingSet64
        peakCommit=$proc.PeakPagedMemorySize64; scroll=[ProfileView]::GetScrollPos($page,1); extent=$max
    }
    $samples.Add($sample)
    return $sample
}
function Restore-Viewport {
    if ([ProfileView]::IsIconic($window)) {
        [void][ProfileView]::ShowWindowAsync($window,4) # SW_SHOWNOACTIVATE
        Wait-Sentinel { ![ProfileView]::IsIconic($window) } 'restored test window'
        [void][ProfileView]::MoveWindow($window,40,40,$Width,$Height,$true)
    }
    $client=[Drawing.Rectangle]::Empty
    if (![ProfileView]::GetClientRect($page,[ref]$client) -or $client.Width -lt 50 -or $client.Height -lt 50) {
        throw 'Reader viewport is empty'
    }
}
function Save-Viewport([string]$stage) {
    $captured=$false
    for ($attempt=0; $attempt -lt 3 -and !$captured; ++$attempt) {
        Restore-Viewport
        $graphics.Clear([Drawing.Color]::Black)
        $dc=$graphics.GetHdc()
        try { if(![ProfileView]::PrintWindow($captureWindow,$dc,2)){ throw 'Capture failed' } }
        finally { $graphics.ReleaseHdc($dc) }
        for ($i=1; $i -lt 8; ++$i) {
            if ($bitmap.GetPixel([int]($bitmap.Width * $i / 8),[int]($bitmap.Height / 2)).ToArgb() -band 0xffffff) {
                $captured=$true
                break
            }
        }
        if ([ProfileView]::IsIconic($window)) { $captured=$false }
        if (!$captured) { Start-Sleep -Milliseconds 200 }
    }
    if (!$captured) { throw "Empty or minimized screenshot at $stage" }
    $bitmap.Save("$dir/$stage.png",[Drawing.Imaging.ImageFormat]::Png)
    $s=Measure-Browser $stage
    Write-Host "$stage scroll=$($s.scroll) extent=$($s.extent) peak=$([math]::Round($s.peakWorkingSet/1000000,2)) MB cpu=$($s.cpuMs) ms"
    return $s
}
function Invoke-PageClick([int]$x,[int]$y) {
    Restore-Viewport
    $client=[Drawing.Rectangle]::Empty
    if (![ProfileView]::GetClientRect($page,[ref]$client) -or !$client.Contains($x,$y)) {throw 'Click is outside the page'}
    $pt=$x -bor ($y -shl 16)
    [ProfileView]::Send($page,0x200,0,$pt)
    [ProfileView]::Send($page,0x201,1,$pt)
    [ProfileView]::Send($page,0x202,0,$pt)
    Start-Sleep -Milliseconds 1000
}
function Invoke-ProfileStep([string]$step) {
    $target = [SblDesktop]::GetDlgItem($window,101)
    switch -Regex -CaseSensitive ($step) {
        '^click (\d+) (\d+)$' { Invoke-PageClick $Matches[1] $Matches[2]; break }
        '^type (.+)$' {
            foreach ($ch in $Matches[1].ToCharArray()) { [ProfileView]::Send($page,0x102,[int]$ch,1) }
            break
        }
        '^enter$' { Send-Key $page 13; break }
        '^back$' { Send-Command 104; break }
        '^reload$' { Send-Command 106; break }
        '^zoom (\d+)$' {
            $percent = [int]$Matches[1]
            if ($percent -lt 30 -or $percent -gt 200 -or $percent % 10) { throw 'Zoom must be 30-200 in tens' }
            Send-Command 120
            for ($i=0; $i -lt [math]::Abs($percent - 100) / 10; ++$i) {
                Send-Command $(if ($percent -lt 100) { 119 } else { 118 })
            }
            Start-Sleep -Milliseconds 1000
            break
        }
        '^down$' { [ProfileView]::Send($page,0x115,3,0); break }
        '^bottom$' { [ProfileView]::Send($page,0x115,7,0); break }
        '^top$' { [ProfileView]::Send($page,0x115,6,0); break }
        '^wait (\d+)$' { Start-Sleep -Milliseconds ([int]$Matches[1]); break }
        '^path (.+)$' {
            $pattern = $Matches[1]
            Wait-Sentinel {
                $address = [SblDesktop]::Text($target) -replace '[?#].*$',''
                $address -cmatch $pattern -and [SblDesktop]::Text($reload) -ceq 'Reload' -and
                  [SblDesktop]::Text($window) -notmatch '^(Loading|New tab|Unable to open page)'
            } 'expected navigation' $TimeoutMs
            break
        }
        '^capture ([A-Za-z0-9_-]+)$' {
            $null=Save-Viewport $Matches[1]
            Write-Host ([SblDesktop]::Text($target) -replace '[?#].*$','')
            break
        }
        default { throw 'Unrecognized profiling step' }
    }
}
$dir=(New-Item -ItemType Directory -Path (Join-Path $Output ([DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fffffff')))).FullName
Write-Host "Recording in $dir"
$profileDir=(New-Item -ItemType Directory -Path (Join-Path $dir 'profile')).FullName
$trace=Join-Path $dir 'trace.csv'
$previous=$env:SBL_LOAD_TRACE
$proc=$bitmap=$graphics=$null
$samples=[Collections.Generic.List[object]]::new()
try {
    $env:SBL_LOAD_TRACE=$trace
    $clock=[Diagnostics.Stopwatch]::StartNew()
    Start-Sentinel $Url
    [void][ProfileView]::MoveWindow($window,40,40,$Width,$Height,$true)
    $reload=[SblDesktop]::GetDlgItem($window,106)
    $page=[SblDesktop]::FindWindowEx($window,0,'SentinelReader','Reading area')
    if ($page -eq [IntPtr]::Zero -or $reload -eq [IntPtr]::Zero) { throw 'Reader missing' }
    $finished=0
    while($clock.ElapsedMilliseconds -lt $TimeoutMs) {
        $s=Measure-Browser 'loading'
        if(!$finished -and ($samples.Count % 5 -eq 1) -and ([SblDesktop]::Text($reload) -ceq 'Reload') -and
            [SblDesktop]::Text($window) -notmatch '^(Loading|New tab)'){ $finished=$s.ms }
        if($finished -and $s.ms-$finished -ge $SettleMs){break}
        Start-Sleep -Milliseconds 25
    }
    $captureWindow=$window
    if ($PageOnly) {
        $captureWindow=$page
        $client=[Drawing.Rectangle]::Empty
        if (![ProfileView]::GetClientRect($page,[ref]$client)) { throw 'Reader bounds missing' }
        $bitmap=[Drawing.Bitmap]::new($client.Width,$client.Height)
    } else {
        Write-Host ([SblDesktop]::Text($window))
        $bitmap=[Drawing.Bitmap]::new($Width,$Height)
    }
    Write-Host "Load indicator finished at $finished ms"
    $graphics=[Drawing.Graphics]::FromImage($bitmap)
    $top=Save-Viewport 'top'
    if (!$finished) { throw 'Load timeout' }
    if ($RequireTrace -and !(Test-Path -LiteralPath $trace)) {throw 'No trace. Configure with SBL_TRACE_LOAD=ON.'}
    foreach ($step in $Steps) { Invoke-ProfileStep $step }
    if ($Scroll) {
        $pt=[Drawing.Point]::new(120,250)
        [void][ProfileView]::ClientToScreen($page,[ref]$pt)
        $location=($pt.X -band 65535) -bor ($pt.Y -shl 16)
        foreach ($delta in @(-15)*8 + @(-120)*12 + @(120)*13) {
            Restore-Viewport
            [ProfileView]::Send($page,0x20A,($delta -shl 16),$location)
            Start-Sleep -Milliseconds 16
            $null=Measure-Browser "wheel$delta"
        }
        Start-Sleep -Milliseconds 400
        $null=Save-Viewport 'returned'
        [ProfileView]::Send($page,0x115,0,0)
    }
    if ($Scroll -or $Disclosure) {
        Restore-Viewport
        [ProfileView]::Send($page,0x115,3,0)
        Start-Sleep -Milliseconds 550
        $down=Save-Viewport 'page'
        if($Disclosure) {
            $x=[int]($Width * 0.48)
            Invoke-PageClick $x 250
            $opened=Save-Viewport 'open'
            Invoke-PageClick $x (250+$down.scroll-$opened.scroll)
            $closed=Save-Viewport 'close'
            if ($opened.extent -le $down.extent -or $closed.extent -ne $down.extent) {throw 'Disclosure did not expand and collapse'}
        }
        [ProfileView]::Send($page,0x115,7,0)
        Start-Sleep -Milliseconds 550
        $null=Save-Viewport 'bottom'
    }
    $last=Measure-Browser 'end'
    if ($LimitMB -gt 0 -and $last.peakWorkingSet -ge $LimitMB*1000000) {throw "Peak working set reached $($last.peakWorkingSet) bytes"}
} finally {
    $env:SBL_LOAD_TRACE=$previous
    if($graphics) { $graphics.Dispose() }
    if($bitmap) { $bitmap.Dispose() }
    try { Stop-Sentinel } finally {
        $samples | Export-Csv -NoTypeInformation -LiteralPath "$dir/samples.csv"
        if ([IO.Path]::GetDirectoryName($profileDir) -eq $dir -and [IO.Path]::GetFileName($profileDir) -eq 'profile') {
            Remove-Item -LiteralPath $profileDir -Recurse -Force
        }
    }
}
