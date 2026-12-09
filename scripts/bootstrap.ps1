param()
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$url = 'https://github.com/mpv-player/mpv/releases/download/v0.42.0/libmpv-v0.42.0-x86_64-w64-mingw32-lgpl.zip'
$expected = '8E5F77430EFC53EF175804BA6618527E3AF0448A0DCABF04D3CC72659D1A6FCE'
$base = Join-Path $root 'third_party\libmpv'
$zip = Join-Path $base 'libmpv-v0.42.0-lgpl.zip'
$extract = Join-Path $base 'extract'
New-Item -ItemType Directory -Force -Path $base | Out-Null
if (!(Test-Path $zip)) {
    Write-Host 'Downloading libmpv 0.42.0 LGPL...'
    Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $zip
}
$actual = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash
if ($actual -ne $expected) { throw "libmpv archive checksum mismatch: $actual" }
if (!(Test-Path (Join-Path $extract 'libmpv-2.dll'))) {
    Expand-Archive -LiteralPath $zip -DestinationPath $extract
}
Write-Host 'libmpv dependency is ready.'
