param([string]$Exe = "$PSScriptRoot/../build-release/SentinelBrowserLITE.exe")
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/site.ps1"
. "$PSScriptRoot/desktop.ps1"
$profileDir = Join-Path ([IO.Path]::GetTempPath()) "Sbl-encoding-$([guid]::NewGuid())"
$proc = $site = $null
try {
    $site = Start-TestSite
    Start-Sentinel "$($site.Url)/encoding-http"
    Expect-Title 'HTTP encoding passed'
    Go-To "$($site.Url)/encoding-bom"
    Expect-Title 'BOM encoding passed'
} finally {
    try { Stop-Sentinel } finally {
        if ($site) { Stop-TestSite $site }
        if (Test-Path -LiteralPath $profileDir) { Remove-Item -LiteralPath $profileDir -Recurse -Force }
    }
}
