param()
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$wix = Get-ChildItem (Join-Path $root 'tools\wix4') -Recurse -Filter wix.exe -ErrorAction SilentlyContinue |
    Select-Object -First 1
if (!$wix) { throw 'WiX 4 runtime was not found under tools\wix4.' }
$env:DOTNET_ROLL_FORWARD = 'Major'
$payload = Join-Path $root 'release\portable'
if (!(Test-Path (Join-Path $payload 'FrameGrab.exe'))) {
    throw 'Run scripts\build.ps1 first.'
}
$release = Join-Path $root 'release'
foreach ($item in @(
    @{ Source = 'packaging\FrameGrab.PerUser.wxs'; Name = 'FrameGrab-1.0.4-x64-user.msi' },
    @{ Source = 'packaging\FrameGrab.PerMachine.wxs'; Name = 'FrameGrab-1.0.4-x64-machine.msi' }
)) {
    $output = Join-Path $release $item.Name
    & $wix.FullName build (Join-Path $root $item.Source) -arch x64 -d "PayloadDir=$payload" -o $output
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
$outputs = @(
    (Join-Path $release 'FrameGrab-1.0.4-portable.zip'),
    (Join-Path $release 'FrameGrab-1.0.4-x64-machine.msi'),
    (Join-Path $release 'FrameGrab-1.0.4-x64-user.msi')
)
$checksumLines = foreach ($file in $outputs) {
    if (!(Test-Path -LiteralPath $file)) { throw "Missing release output: $file" }
    $hash = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash
    "$hash  $([IO.Path]::GetFileName($file))"
}
[IO.File]::WriteAllLines((Join-Path $release 'SHA256SUMS.txt'), $checksumLines, [Text.UTF8Encoding]::new($false))
Get-ChildItem $release -Filter '*.msi' | Select-Object Name, Length
