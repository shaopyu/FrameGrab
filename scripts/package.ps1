param()
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$wix = Get-ChildItem (Join-Path $root 'tools\wix4') -Recurse -Filter wix.exe -ErrorAction SilentlyContinue |
    Select-Object -First 1
if (!$wix) { throw 'WiX 4 runtime was not found under tools\wix4.' }
$env:DOTNET_ROLL_FORWARD = 'Major'
$payload = Join-Path $root 'release\portable'
if (!(Test-Path (Join-Path $payload 'VideoAutoScreenshot.exe'))) {
    throw 'Run scripts\build.ps1 first.'
}
$release = Join-Path $root 'release'
foreach ($item in @(
    @{ Source = 'packaging\VideoAutoScreenshot.PerUser.wxs'; Name = 'VideoAutoScreenshot-1.0.0-x64-user.msi' },
    @{ Source = 'packaging\VideoAutoScreenshot.PerMachine.wxs'; Name = 'VideoAutoScreenshot-1.0.0-x64-machine.msi' }
)) {
    $output = Join-Path $release $item.Name
    & $wix.FullName build (Join-Path $root $item.Source) -arch x64 -d "PayloadDir=$payload" -o $output
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
Get-ChildItem $release -Filter '*.msi' | Select-Object Name, Length
