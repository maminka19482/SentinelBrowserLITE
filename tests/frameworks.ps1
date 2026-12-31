param(
    [string]$Directory = 'build-release/frameworks',
    [switch]$Offline
)
$ErrorActionPreference = 'Stop'

# Same five pinned browser builds as context-dot-dev/blood-browser's JS
# fixtures at 7de0bf2. Keep downloads out of the build and the distribution.
$fixtures = @(
    @('react', 'react@18.3.1/umd/react.production.min.js', 'd949f1c3687aedadcedac85261865f29b17cd273997e7f6b2bfc53b2f9d4c4dd'),
    @('react-dom', 'react-dom@18.3.1/umd/react-dom.production.min.js', '35f4f974f4b2bcd44da73963347f8952e341f83909e4498227d4e26b98f66f0d'),
    @('vue', 'vue@3.5.27/dist/vue.runtime.global.prod.js', 'ea8613d8518049d02ea3d0f494e589c44bcf514a753e9e3ebcb6b181cf472114'),
    @('jquery', 'jquery@3.7.1/dist/jquery.min.js', 'fc9a93dd241f6b045cbff0481cf4e1901becd0e12fb45166a8f17f95823f0b1a'),
    @('lodash', 'lodash@4.17.21/lodash.min.js', 'a9705dfc47c0763380d851ab1801be6f76019f6b67e40e9b873f8b4a0603f7a9')
)
if (!$Offline) { [void](New-Item -ItemType Directory -Path $Directory -Force) }
foreach ($fixture in $fixtures) {
    $name,$package,$hash = $fixture
    $path = Join-Path $Directory "$name.js"
    if (Test-Path -LiteralPath $path -PathType Leaf) {
        if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $hash) {
            throw "Unexpected SHA-256 for $path. Move the file aside to download a clean copy."
        }
    } elseif ($Offline) {
        throw "Missing $path"
    } else {
        $temp = Join-Path $Directory "$name-$([guid]::NewGuid()).tmp"
        try {
            Invoke-WebRequest -Uri "https://cdn.jsdelivr.net/npm/$package" -OutFile $temp -TimeoutSec 60
            if ((Get-FileHash -LiteralPath $temp -Algorithm SHA256).Hash -ne $hash) {
                throw "Unexpected SHA-256 for $package"
            }
            Move-Item -LiteralPath $temp -Destination $path
        } finally {
            if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp }
        }
    }
    Write-Output "Verified $package"
}
