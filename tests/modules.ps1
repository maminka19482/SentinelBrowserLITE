param([string]$Exe = "$PSScriptRoot/../build-modules/SentinelBrowserLITE.exe")
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/site.ps1"
. "$PSScriptRoot/desktop.ps1"
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class StartupWindow {
    [DllImport("user32.dll")] public static extern short GetAsyncKeyState(int key);
    [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr w,int x,int y,int width,int height,bool repaint);
    [DllImport("user32.dll")] public static extern bool GetScrollRange(IntPtr w,int bar,out int min,out int max);
}
'@

function Start-LongPage([string]$query='') {
    Go-To "$($first.Url)/module-startup$query"
    $page = [SblDesktop]::FindWindowEx($window,0,'SentinelReader','Reading area')
    Wait-Sentinel {
        $min = $max = 0
        $title = [SblDesktop]::Text($window)
        if ($title -like 'Private - *') { throw 'Startup published an incomplete title.' }
        $title -ceq 'Starting - Sentinel Browser Lite' -and
            [StartupWindow]::GetScrollRange($page,1,[ref]$min,[ref]$max) -and $max -gt 2000
    } 'initial long layout'
    if ([SblDesktop]::Text([SblDesktop]::GetDlgItem($window,106)) -cne 'Stop') { throw 'Startup ended before scripts completed.' }
}

$profileDir = Join-Path ([IO.Path]::GetTempPath()) "Sbl-modules-$([guid]::NewGuid())"
$proc = $first = $second = $null
try {
    $first = Start-TestSite
    $second = Start-TestSite
    Start-Sentinel "$($first.Url)/modules"
    Expect-Title 'classic:once:42:42:ready'
    $requests = @(Receive-Job $first.Job)
    foreach ($path in '/modules','/app/go.js','/app/lib/main.js','/app/lib/empty.js','/app/lib/value.js','/app/answer.js') {
        if (@($requests -ceq $path).Count -ne 1) { throw "Wrong request count for ${path}: $requests" }
    }
    if ($requests.Count -ne 6) { throw "Unexpected module requests: $requests" }

    $path = "/module-maps?port=$($second.Listener.LocalEndpoint.Port)"
    Go-To "$($first.Url)$path"
    Expect-Title 'Import maps passed'
    $requests = @(Receive-Job $first.Job)
    $expected = @($path,'/maps/entry.js','/maps/nested/main.js','/maps/scoped.js','/maps/shared.js','/maps/lib/late.js')
    if ((($requests | Sort-Object) -join ',') -cne (($expected | Sort-Object) -join ',')) {
        throw "Wrong mapped requests: $requests"
    }
    if ((@(Receive-Job $second.Job) -join ',') -cne '/foreign.js') { throw 'Wrong rejected mapped CORS request.' }
    $path = "/module-json?port=$($second.Listener.LocalEndpoint.Port)"
    Go-To "$($first.Url)$path"
    Expect-Title 'JSON modules passed'
    $requests = @(Receive-Job $first.Job)
    $expected = @($path,'/data/number.js','/data/config','/data/config.json','/data/main.js','/data/value',
                  '/data/second.js','/data/config','/data/config.json','/data/wrong.js','/data/malformed',
                  '/data/bad-mime','/data/large','/data/named.js','/data/missing','/data/no-type',
                  "/module-out?port=$($second.Listener.LocalEndpoint.Port)")
    if ((($requests | Sort-Object) -join ',') -cne (($expected | Sort-Object) -join ',') -or
        [array]::IndexOf($requests,'/data/number.js') -gt [array]::IndexOf($requests,'/data/config') -or
        [array]::IndexOf($requests,'/data/value') -gt [array]::IndexOf($requests,'/data/second.js')) {
        throw "Wrong JSON import counts or sibling order: $requests"
    }
    if (((@(Receive-Job $second.Job) | Sort-Object) -join ',') -cne '/foreign,/foreign-hop.js') {
        throw 'Wrong rejected JSON CORS requests.'
    }
    Go-To "$($first.Url)/module-inserted-map"
    Expect-Title 'Inserted map 2:1'
    $requests = @(Receive-Job $first.Job)
    if (($requests -join ',') -cne '/module-inserted-map,/maps/lib/late.js,/maps/shared.js') {
        throw "Wrong inserted map requests: $requests"
    }

    Go-To "$($first.Url)/module-dynamic?port=$($second.Listener.LocalEndpoint.Port)"
    Expect-Title 'Dynamic true:42:41:late:3:4'
    $requests = @(Receive-Job $first.Job)
    foreach ($path in '/classic-redirect.js','/chunks/start.js','/chunks/main.js','/assets/index.js','/assets/shared.js',
                        '/assets/a.js','/assets/b.js','/assets/more.js','/module-text.js','/chunks/failed.js') {
        if (@($requests -ceq $path).Count -ne 1) { throw "Wrong dynamic request count for ${path}: $requests" }
    }
    if ($requests.Count -ne 12 -or !($requests -like '/module-out?*') -or
        [array]::IndexOf($requests,'/assets/b.js') -lt [array]::IndexOf($requests,'/assets/a.js')) {
        throw "Wrong dynamic dependencies or sibling order: $requests"
    }
    if (((@(Receive-Job $second.Job) | Sort-Object) -join ',') -cne '/foreign-hop.js,/foreign.js') {
        throw 'Wrong rejected dynamic CORS requests.'
    }

    $path = "/inserted-scripts?port=$($second.Listener.LocalEndpoint.Port)"
    Go-To "$($first.Url)$path"
    Expect-Title 'Inserted scripts passed'
    $requests = @(Receive-Job $first.Job)
    $expected = @($path,'/app/element-redirect.js','/pkg/first.js','/app/element.js','/pkg/value.js',
                  '/app/lib/empty.js','/module-text.js','/too-large.js','/element-missing.js')
    if ((($requests | Sort-Object) -join ',') -cne (($expected | Sort-Object) -join ',')) {
        throw "Wrong inserted script requests: $requests"
    }
    if ((@(Receive-Job $second.Job) -join ',') -cne '/foreign.js') { throw 'Wrong rejected inserted CORS request.' }

    Go-To "$($first.Url)/module-errors?port=$($second.Listener.LocalEndpoint.Port)"
    Expect-Title 'Errors 5 ok false'
    $requests = @(Receive-Job $first.Job)
    if ($requests -contains '/forbidden.js' -or $requests -notcontains '/module-text.js' -or
        $requests -notcontains '/too-large.js' -or !($requests -like '/module-out?*')) { throw "Wrong policy requests: $requests" }
    if (((@(Receive-Job $second.Job) | Sort-Object) -join ',') -cne '/foreign-dep.js,/foreign-hop.js,/foreign.js') {
        throw 'Wrong rejected static CORS requests.'
    }

    Go-To "$($second.Url)/cors-seed"
    Expect-Title 'CORS seeded'
    [void](Receive-Job $second.Job)
    $path = "/module-cors?port=$($second.Listener.LocalEndpoint.Port)"
    Go-To "$($first.Url)$path"
    Expect-Title 'CORS modules 42:42:42:true:1:false'
    $requests = @(Receive-Job $second.Job)
    $expected = @('/cors/start.js','/cors/value.js','/cors/empty.js','/cors/config','/cors/later.js',
                  '/cors/secure.js','/cors/secure-value.js','/cors/secure-later.js','/cors/inserted.js')
    if ((($requests | Sort-Object) -join ',') -cne (($expected | Sort-Object) -join ',')) {
        throw "Wrong CORS module graph requests: $requests"
    }
    if ((@(Receive-Job $first.Job) -join ',') -cne $path) { throw 'Unexpected page-origin CORS graph requests.' }

    Go-To "$($first.Url)/module-pair"
    Expect-Title 'Pair 1 false ok'
    $requests = @(Receive-Job $first.Job)
    if (($requests -join ',') -cne '/module-pair,/module-text.js,/pair-good.js,/pair-leaf.js') {
        throw "Failed import lost or reordered its paired request: $requests"
    }
    Go-To "$($first.Url)/module-transfer"
    Expect-Title 'Transfer stopped'
    $requests = @(Receive-Job $first.Job)
    # The document counts toward 12 MiB. The twelfth 1 MiB module must be discarded as a whole.
    $expected = @('/module-transfer') + @(1..12 | ForEach-Object { "/transfer-$_.js" })
    if (($requests -join ',') -cne ($expected -join ',')) { throw "Wrong module transfer boundary: $requests" }

    Go-To "$($first.Url)/module-cap"
    Expect-Title 'Capped'
    $requests = @(Receive-Job $first.Job)
    if ($requests.Count -ne 1 -or $requests[0] -ne '/module-cap') { throw "Partially loaded a capped graph: $requests" }
    Go-To "$($first.Url)/module-wide"
    Expect-Title 'Wide 11935'
    $requests = @(Receive-Job $first.Job)
    if ($requests.Count -ne 156 -or $requests -notcontains '/wide-index.js') { throw "Incomplete graph: $requests" }
    foreach ($i in 1..154) {
        if (@($requests -ceq "/wide-$i.js").Count -ne 1) { throw "Wrong request count for wide-$i.js" }
    }
    Go-To "$($first.Url)/module-oversize"
    Expect-Title 'Rejected graph'
    $requests = @(Receive-Job $first.Job)
    if ($requests.Count -ne 1 -or $requests[0] -ne '/module-oversize') { throw "Unexpected wide graph requests: $requests" }
    Go-To "$($first.Url)/module-layout"
    Expect-Title 'Box 14,0,144,40,130,40'
    Go-To "$($first.Url)/module-await"
    Expect-Title 'First:load:timer:late'
    Start-LongPage '?resize'
    if (![StartupWindow]::MoveWindow($window,30,30,680,520,$true)) { throw 'Startup resize failed.' }
    Expect-Title 'Resized after load'
    Go-To "$($first.Url)/module-layout"
    Expect-Title 'Box 14,0,144,40,130,40'
    Start-LongPage '?hidden'
    Send-Command 102
    Expect-Title 'New tab'
    Wait-Sentinel { [SblDesktop]::Text([SblDesktop]::GetDlgItem($window,1000)) -eq 'Hidden after load' } 'background startup'
    Send-Command 103
    Expect-Title 'Hidden after load'
    Go-To "$($first.Url)/module-layout"
    Expect-Title 'Box 14,0,144,40,130,40'
    Start-LongPage
    Send-Command 106
    Expect-Title 'Unable to open page'
    Start-LongPage
    Go-To "$($first.Url)/module-await"
    Expect-Title 'First:load:timer:late'
    Wait-Sentinel { [SblDesktop]::Text([SblDesktop]::GetDlgItem($window,106)) -ceq 'Reload' } 'replacement load'
    # Posted keys still use the desktop's modifiers: Alt+Left navigates back.
    # Wait before navigation so a held key cannot use up the startup window.
    Wait-Sentinel {
        [StartupWindow]::GetAsyncKeyState(16) -ge 0 -and
            [StartupWindow]::GetAsyncKeyState(17) -ge 0 -and
            [StartupWindow]::GetAsyncKeyState(18) -ge 0
    } 'unmodified Tab and Left before startup'
    Start-LongPage '?edit'
    $page = [SblDesktop]::FindWindowEx($window,0,'SentinelReader','Reading area')
    Send-Key $page 9
    foreach ($ch in 'ac'.ToCharArray()) {
        if (![SblDesktop]::PostMessage($page,0x102,[int]$ch,1)) { throw 'Input during startup failed.' }
    }
    Send-Key $page 37
    $caption = [SblDesktop]::Text($window)
    if ($caption -cne 'Starting - Sentinel Browser Lite') { throw "Missed the startup edit window. Window: $caption" }
    Expect-Title 'Read [ac]'
    if (![SblDesktop]::PostMessage($page,0x102,[int][char]'b',1)) { throw 'Input after startup failed.' }
    Expect-Title 'Typed [abc]'
} finally {
    try { Stop-Sentinel } finally {
        if ($first) { Stop-TestSite $first }
        if ($second) { Stop-TestSite $second }
        if (Test-Path -LiteralPath $profileDir) { Remove-Item -LiteralPath $profileDir -Force -Recurse }
    }
}
