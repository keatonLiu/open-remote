$ErrorActionPreference = "Stop"

$Root = $PSScriptRoot
$BuildDir = Join-Path $Root "build"
$DistDir  = Join-Path $Root "dist"
$QtDir    = Join-Path $Root "third_party\Qt\6.5.3\msvc2019_64"
$VsDevCmd = "C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
$CmakeExe = "C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$NinjaExe = "C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"

Write-Host "=== Configuring & Building OpenRemote (Release, MSVC 2019 + Qt 6.5.3) ===" -ForegroundColor Cyan

$BuildNum = "0"
$ShortSha = "local"
try {
    $bn = (& git -C $Root rev-list --count HEAD 2>$null).Trim()
    if ($bn -match '^\d+$') { $BuildNum = $bn }
    $sha = (& git -C $Root rev-parse --short=7 HEAD 2>$null).Trim()
    if ($sha) { $ShortSha = $sha }
} catch {}
Write-Host "Version: v1.2.$BuildNum ($ShortSha)" -ForegroundColor DarkCyan

$batPath = Join-Path $Root "build_step.bat"
$batContent = @"
@echo off
set VSLANG=1033
call "$VsDevCmd"
if errorlevel 1 exit /b 1
"$CmakeExe" -S "$Root" -B "$BuildDir" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_MAKE_PROGRAM="$NinjaExe" -DCMAKE_PREFIX_PATH="$QtDir" -DOPENREMOTE_BUILD_NUMBER=$BuildNum -DOPENREMOTE_GIT_COMMIT=$ShortSha
if errorlevel 1 exit /b 1
"$CmakeExe" --build "$BuildDir" --parallel
if errorlevel 1 exit /b 1
"@
Set-Content -Path $batPath -Value $batContent -Encoding ASCII

cmd.exe /c "`"$batPath`""
$rc = $LASTEXITCODE
Remove-Item -Force $batPath -ErrorAction SilentlyContinue
if ($rc -ne 0) { throw "Build failed with exit code $rc" }

Write-Host "=== Packaging standalone binaries to $DistDir ===" -ForegroundColor Cyan
New-Item -ItemType Directory -Force -Path $DistDir | Out-Null
Copy-Item -Force (Join-Path $BuildDir "OpenRemote.exe") $DistDir
Copy-Item -Force (Join-Path $BuildDir "openremote_server.exe") $DistDir
Copy-Item -Force (Join-Path $BuildDir "openremote_service.exe") $DistDir
Copy-Item -Force (Join-Path $BuildDir "openremote_selftest.exe") $DistDir

$WinDeployQt = Join-Path $QtDir "bin\windeployqt.exe"
& $WinDeployQt --release --no-translations --no-opengl-sw --no-system-d3d-compiler (Join-Path $DistDir "OpenRemote.exe")
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed" }

Write-Host "=== DONE! Standalone outputs in $DistDir ===" -ForegroundColor Green
