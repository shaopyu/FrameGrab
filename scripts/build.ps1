param(
    [string]$BuildDir = 'build-framegrab'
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

$cargoBin = Join-Path $env:USERPROFILE '.cargo\bin'
$rustup = Join-Path $cargoBin 'rustup.exe'
if (!(Test-Path $rustup)) {
    throw 'Rustup was not found. Install it with: winget install Rustlang.Rustup'
}

$mingwBin = (Join-Path $winlibs.FullName 'mingw64\bin').Replace('\', '/')
$env:PATH = "$mingwBin;$cargoBin;$env:PATH"
$toolchain = 'stable-x86_64-pc-windows-gnu'
& $rustup toolchain install $toolchain --profile minimal --no-self-update
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# windres still has trouble with non-ASCII build paths on some WinLibs builds.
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
}

$targetDir = Join-Path $sourceRoot $BuildDir
$previousTargetDir = $env:CARGO_TARGET_DIR
try {
    $env:CARGO_TARGET_DIR = $targetDir
    Push-Location $sourceRoot
    & $rustup run $toolchain cargo build --locked --release -p framegrab-app
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $rustup run $toolchain cargo test --locked --workspace
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
finally {
    Pop-Location
    $env:CARGO_TARGET_DIR = $previousTargetDir
    if ($mappedDrive) {
        & subst.exe "${mappedDrive}:" /D
    }
}

$builtExe = Join-Path $root "$BuildDir\release\FrameGrab.exe"
if (!(Test-Path -LiteralPath $builtExe)) {
    throw "Rust executable was not generated: $builtExe"
}

$release = Join-Path $root 'release'
$portable = Join-Path $release 'portable'
$rootFull = [IO.Path]::GetFullPath($root)
$portableFull = [IO.Path]::GetFullPath($portable)
if (!$portableFull.StartsWith($rootFull, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Unsafe release path.'
}
New-Item -ItemType Directory -Force -Path $portable | Out-Null
Copy-Item -LiteralPath $builtExe -Destination $portable -Force
Copy-Item -LiteralPath (Join-Path $root 'third_party\libmpv\extract\libmpv-2.dll') -Destination $portable -Force
Copy-Item -LiteralPath (Join-Path $root 'third_party\libmpv\extract\LICENSE.LGPL') -Destination $portable -Force
Copy-Item -LiteralPath (Join-Path $root 'resources\app.ico') -Destination $portable -Force
Copy-Item -LiteralPath (Join-Path $root 'resources\icons\FrameGrab-256.png') -Destination $portable -Force
Copy-Item -LiteralPath (Join-Path $root 'README.md') -Destination $portable -Force
Copy-Item -LiteralPath (Join-Path $root 'THIRD_PARTY_NOTICES.md') -Destination $portable -Force

$zip = Join-Path $release 'FrameGrab-1.0.5-portable.zip'
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
Compress-Archive -Path (Join-Path $portable '*') -DestinationPath $zip -CompressionLevel Optimal

Write-Host "Built: $builtExe"
Write-Host "Portable ZIP: $zip"
