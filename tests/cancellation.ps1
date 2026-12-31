#requires -Version 7.0
param([string]$Exe = "$PSScriptRoot/../build-release/SentinelBrowserLITE.exe")
$ErrorActionPreference = 'Stop'
$exePath = (Resolve-Path -LiteralPath $Exe).Path
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class SblCancel {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint msg, IntPtr w, IntPtr l);
}
'@
function Read-Request($listener, $connections, [int]$timeout) {
    $accept = $listener.AcceptTcpClientAsync()
    if (!$accept.Wait($timeout)) { throw "No connection within $timeout ms at $phase" }
    $client = $accept.Result
    $connections.Add($client)
    $stream = $client.GetStream()
    $stream.ReadTimeout = 3000
    $reader = [IO.StreamReader]::new($stream)
    $line = $reader.ReadLine()
    while ($reader.ReadLine()) { }
    if ($line -notmatch '^GET (/\S*) HTTP/') { throw "Unexpected request: $line" }
    return $Matches[1]
}
function Respond($client, [string]$text, [int]$length=$text.Length, [string]$type='text/html') {
    $client.GetStream().Write([Text.Encoding]::ASCII.GetBytes("HTTP/1.1 200 OK`r`nContent-Type: $type`r`nContent-Length: $length`r`nConnection: close`r`n`r`n$text"))
}
$times = foreach ($phase in 'headers','body','resources','modules','json') {
    $site = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,0)
    $profilePath = Join-Path ([IO.Path]::GetTempPath()) "Sbl-cancel-$([guid]::NewGuid())"
    $connections = [Collections.Generic.List[Net.Sockets.TcpClient]]::new()
    $proc = $null
    try {
        $site.Start()
        $start = [Diagnostics.ProcessStartInfo]::new($exePath)
        foreach ($arg in '--profile',$profilePath,"http://127.0.0.1:$($site.LocalEndpoint.Port)/$phase") { $start.ArgumentList.Add($arg) }
        $proc = [Diagnostics.Process]::Start($start)
        if ((Read-Request $site $connections 15000) -ne "/$phase") { throw "Missing /$phase request" }
        if ($phase -eq 'body') { Respond $connections[0] '<tit' 50000 }
        if ($phase -eq 'modules') {
            Respond $connections[0] '<title>Waiting</title><script type="module" src="/root.js"></script>'
            if ((Read-Request $site $connections 6000) -ne '/root.js') { throw 'Missing module entry' }
            Respond $connections[1] "import './slow.js'; import './queued.js';" -type 'text/javascript'
            if ((Read-Request $site $connections 6000) -ne '/slow.js') { throw 'Missing static import' }
            Respond $connections[2] 'export ' 50000 'text/javascript'
        }
        if ($phase -eq 'json') {
            Respond $connections[0] "<script>import('/slow.json',{with:{type:'json'}})</script>"
            if ((Read-Request $site $connections 6000) -ne '/slow.json') { throw 'Missing JSON import' }
            Respond $connections[1] '{"value":' 50000 'application/json'
        }
        if ($phase -eq 'resources') {
            Respond $connections[0] '<title>Stalled images</title><img src="/1"><img src="/2"><img src="/3"><img src="/4">'
            $paths = [Collections.Generic.HashSet[string]]::new()
            foreach ($i in 1..4) {
                $path = Read-Request $site $connections 6000
                if ($path -notmatch '^/[1-4]$' -or !$paths.Add($path)) { throw "Unexpected image request: $path" }
                if ($i % 2) { Respond $connections[$i] 'data' 50000 }
            }
            $proc.Refresh()
            $watch = [Diagnostics.Stopwatch]::StartNew()
            if (![SblCancel]::PostMessage($proc.MainWindowHandle,0x111,106,0)) { throw 'Reload failed' }
            if ((Read-Request $site $connections 12000) -ne '/resources') { throw 'Reload lost its URL' }
            Respond $connections[-1] '<title>Reloaded</title>'
            do {
                $proc.Refresh()
                if ($proc.HasExited) { throw 'Browser exited during reload' }
                if ($proc.MainWindowTitle -like 'Reloaded - *') { break }
                if ($watch.ElapsedMilliseconds -gt 12000) { throw "Reload did not display the replacement: $($proc.MainWindowTitle)" }
                Start-Sleep -Milliseconds 10
            } while ($true)
            Write-Host "Reload while four image requests stall: $($watch.ElapsedMilliseconds) ms"
            $watch.ElapsedMilliseconds
        }
        # Keep the socket open until the native workers have shut down.
        Start-Sleep -Milliseconds 180
        $proc.Refresh()
        $watch = [Diagnostics.Stopwatch]::StartNew()
        if (!$proc.CloseMainWindow() -or !$proc.WaitForExit(12000) -or $proc.ExitCode -ne 0) { throw "Failed to exit cleanly at $phase" }
        if ($phase -eq 'modules' -and $site.Pending()) { throw 'The paired request started while its predecessor was stalled.' }
        Write-Host "Close during stalled ${phase}: $($watch.ElapsedMilliseconds) ms"
        $watch.ElapsedMilliseconds
    } finally {
        foreach ($client in $connections) { $client.Dispose() }
        $site.Stop()
        if ($proc -and !$proc.HasExited) { $proc.Kill($true); $proc.WaitForExit() }
        if (Test-Path -LiteralPath $profilePath) { Remove-Item -LiteralPath $profilePath -Recurse -Force }
    }
}
if (($times | Measure-Object -Maximum).Maximum -gt 1500) { throw 'Shutdown or reload waited for the network timeout.' }
