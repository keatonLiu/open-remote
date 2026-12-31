# Puts the program and everything it needs to run into a folder
param(
    [Parameter(Mandatory)] [string]$BuildDir,
    [Parameter(Mandatory)] [string]$QtDir,
    [Parameter(Mandatory)] [string]$VsDir,
    [Parameter(Mandatory)] [string]$To
)
$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force -Path $To | Out-Null
Copy-Item -Force (Join-Path $BuildDir "OpenRemote.exe"), (Join-Path $BuildDir "openremote_service.exe") $To
& (Join-Path $QtDir "bin\windeployqt.exe") --release --no-translations --no-opengl-sw --no-system-d3d-compiler --no-compiler-runtime (Join-Path $To "OpenRemote.exe")
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed" }

# The Visual C++ runtime: a new Windows has none, and other programs may leave an old one that crashes ours
$version = (Get-Content (Join-Path $VsDir "VC\Auxiliary\Build\Microsoft.VCRedistVersion.default.txt") -First 1).Trim()
$crt = Get-Item (Join-Path $VsDir "VC\Redist\MSVC\$version\x64\Microsoft.VC*.CRT")
foreach ($dll in "msvcp140", "msvcp140_1", "msvcp140_2", "msvcp140_atomic_wait", "vcruntime140", "vcruntime140_1") {
    Copy-Item -Force (Join-Path $crt.FullName "$dll.dll") $To
}
