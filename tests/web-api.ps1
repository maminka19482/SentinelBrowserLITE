param([string]$Exe = "$PSScriptRoot/../build/SentinelBrowserLITE.exe")
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/site.ps1"
. "$PSScriptRoot/desktop.ps1"
$profileDir = Join-Path ([IO.Path]::GetTempPath()) "Sbl-web-$([guid]::NewGuid())"
$proc = $first = $second = $null
try {
    $first = Start-TestSite
    $second = Start-TestSite
    $port = $second.Listener.LocalEndpoint.Port
    Start-Sentinel "$($first.Url)/web-api?port=$port"
    Expect-Title 'HTTP passed'
    $requests = @(Receive-Job $first.Job)
    $expected = @("/web-api?port=$port",'/api/data?item=one&item=two','/api/anon','/api/redirect',
        '/api/missing','/api/head','/api/manual','/api/deny',"/module-out?port=$port",'/api/held','/post-api','/post-api')
    if ((($requests | Sort-Object) -join ',') -cne (($expected | Sort-Object) -join ',')) {
        throw "Unexpected HTTP requests $requests"
    }
    if (@(Receive-Job $second.Job).Count) { throw 'A cross-origin request reached the other server.' }
    # The server still holds the first response. A timeout must free the loader
    # and let the window close without waiting for any network data.
    Stop-Sentinel
} finally {
    try { Stop-Sentinel } finally {
        if ($first) { Stop-TestSite $first }
        if ($second) { Stop-TestSite $second }
        if (Test-Path -LiteralPath $profileDir) { Remove-Item -LiteralPath $profileDir -Force -Recurse }
    }
}
