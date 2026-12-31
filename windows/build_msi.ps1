# Makes the installer from a folder with the program and everything it needs.
#   build_msi.ps1 -Source <folder> -Version 1.2.73 -Out <file.msi>
param(
    [Parameter(Mandatory)] [string]$Source,
    [Parameter(Mandatory)] [string]$Version,
    [Parameter(Mandatory)] [string]$Out,
    [string]$Tools = (Join-Path ([IO.Path]::GetTempPath()) "openremote-wix-5.0.2")
)
$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue" # downloads are many times slower with it

# WiX as packages from nuget.org: needs only the .NET runtime, and no other version gets in by itself
$packages = @{
    "wix"                    = "f30ef0c74e2a986126539c5780be93ac24e8136eaf723b1937b26272703ae173"
    "wixtoolset.ui.wixext"   = "5ef2c707614b9f70b6bbadd2d4abcb4124efee215e9b16bfbc80113079a604c7"
}
foreach ($name in $packages.Keys) {
    $dir = Join-Path $Tools $name
    if (Test-Path (Join-Path $dir "ok")) { continue }
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $zip = Join-Path $Tools "$name.zip"
    Invoke-WebRequest "https://api.nuget.org/v3-flatcontainer/$name/5.0.2/$name.5.0.2.nupkg" -OutFile $zip
    if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $packages[$name]) { throw "$name is not the expected file" }
    Expand-Archive $zip $dir -Force
    New-Item -ItemType File -Force -Path (Join-Path $dir "ok") | Out-Null
}
$wix = Join-Path $Tools "wix\tools\net6.0\any\wix.dll"
$ui = Join-Path $Tools "wixtoolset.ui.wixext\wixext5\WixToolset.UI.wixext.dll"

$Source = (Resolve-Path $Source).Path
$Out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out)
Push-Location $PSScriptRoot
try {
    & dotnet $wix build OpenRemote.wxs -arch x64 -culture zh-CN -ext $ui -bindpath "app=$Source" -d "Version=$Version" -pdbtype none -o $Out
    if ($LASTEXITCODE -ne 0) { throw "wix failed with exit code $LASTEXITCODE" }
} finally { Pop-Location }
Write-Host "$Out  $([math]::Round((Get-Item $Out).Length / 1MB, 1)) MB"
