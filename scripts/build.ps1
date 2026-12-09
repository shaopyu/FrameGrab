param(
    [string]$BuildDir = 'build-release'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
& (Join-Path $PSScriptRoot 'bootstrap.ps1')

$winlibs = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages') -Directory -ErrorAction SilentlyContinue |
    Where-Object Name -like 'BrechtSanders.WinLibs.POSIX.UCRT_*' |
    Select-Object -First 1
if (!$winlibs) {
    throw 'WinLibs was not found. Install it with: winget install BrechtSanders.WinLibs.POSIX.UCRT --scope user'
}
$bin = (Join-Path $winlibs.FullName 'mingw64\bin').Replace('\', '/')
$env:PATH = "$bin;$env:PATH"

# windres cannot reliably preprocess paths containing non-ASCII characters.
# Map the source tree to a temporary drive when the project path is non-ASCII.
$sourceRoot = $root
$mappedDrive = $null
if ($root -match '[^\x00-\x7F]') {
    foreach ($letter in @('R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z')) {
        $drive = "${letter}:"
        if (Test-Path "$drive\") { continue }
        & subst.exe $drive $root
        if ($LASTEXITCODE -eq 0) {
            $mappedDrive = $letter
            $sourceRoot = "${letter}:"
            break
        }
    }
    if (!$mappedDrive) { throw 'Unable to create an ASCII build path mapping.' }
    $buildPath = Join-Path $sourceRoot $BuildDir
    if (Test-Path $buildPath) {
        $buildFull = [IO.Path]::GetFullPath((Join-Path $root $BuildDir))
        $rootFull = [IO.Path]::GetFullPath($root)
        if (!$buildFull.StartsWith($rootFull + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
            throw 'Unsafe build path.'
        }
        [IO.Directory]::Delete($buildFull, $true)
    }
}

try {
    cmake -S $sourceRoot -B (Join-Path $sourceRoot $BuildDir) -G Ninja -DCMAKE_BUILD_TYPE=Release `
        -DCMAKE_CXX_COMPILER="$bin/g++.exe" -DCMAKE_RC_COMPILER="$bin/windres.exe"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    cmake --build (Join-Path $sourceRoot $BuildDir) --parallel
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & (Join-Path $sourceRoot "$BuildDir\core_tests.exe")
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    $release = Join-Path $root 'release'
    $portable = Join-Path $release 'portable'
    $rootFull = [IO.Path]::GetFullPath($root)
    $portableFull = [IO.Path]::GetFullPath($portable)
    if (!$portableFull.StartsWith($rootFull, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'Unsafe release path.'
    }
    New-Item -ItemType Directory -Force -Path $portable | Out-Null
    Copy-Item -LiteralPath (Join-Path $sourceRoot "$BuildDir\FrameGrab.exe") -Destination $portable -Force
Copy-Item -LiteralPath (Join-Path $root 'third_party\libmpv\extract\libmpv-2.dll') -Destination $portable -Force
Copy-Item -LiteralPath (Join-Path $root 'third_party\libmpv\extract\LICENSE.LGPL') -Destination $portable -Force
Copy-Item -LiteralPath (Join-Path $root 'resources\app.ico') -Destination $portable -Force
Copy-Item -LiteralPath (Join-Path $root 'README.md') -Destination $portable -Force
Copy-Item -LiteralPath (Join-Path $root 'THIRD_PARTY_NOTICES.md') -Destination $portable -Force

$zip = Join-Path $release 'FrameGrab-1.0.0-portable.zip'
if (Test-Path $zip) { Remove-Item -LiteralPath $zip -Force }
    Compress-Archive -Path (Join-Path $portable '*') -DestinationPath $zip -CompressionLevel Optimal
    Write-Host "Built: $(Join-Path $root $BuildDir)\FrameGrab.exe"
    Write-Host "Portable ZIP: $zip"
}
finally {
    if ($mappedDrive) {
        & subst.exe "${mappedDrive}:" /D
    }
}
