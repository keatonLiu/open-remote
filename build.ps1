param([switch]$Msi) # also makes the installer, in dist_win\
$ErrorActionPreference = "Stop"

$Root = $PSScriptRoot
$BuildDir = Join-Path $Root "build"
$DistDir  = Join-Path $Root "dist"
$QtDir    = Join-Path $Root "third_party\Qt\6.8.3\msvc2022_64"

# The newest Visual Studio (or its Build Tools) with the C++ compiler; it brings CMake and Ninja along
$VsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $VsWhere)) { throw "Visual Studio Build Tools are not installed" }
$VsDir = & $VsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 Microsoft.VisualStudio.Component.VC.CMake.Project -property installationPath
if (-not $VsDir) { throw "No Visual Studio with the C++ compiler and CMake found" }
$VsDevCmd = Join-Path $VsDir "VC\Auxiliary\Build\vcvars64.bat"
$CmakeExe = Join-Path $VsDir "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$NinjaExe = Join-Path $VsDir "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"

# A build folder set up by another Visual Studio has to be configured from scratch
$Fresh = ""
$Cache = Join-Path $BuildDir "CMakeCache.txt"
if ((Test-Path $Cache) -and -not (Select-String -Path $Cache -SimpleMatch -Quiet -Pattern ("CMAKE_LINKER:FILEPATH=" + $VsDir.Replace("\", "/") + "/"))) { $Fresh = "--fresh" }

Write-Host "=== Configuring & Building OpenRemote (Release, $VsDir) ===" -ForegroundColor Cyan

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
"$CmakeExe" $Fresh -S "$Root" -B "$BuildDir" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_MAKE_PROGRAM="$NinjaExe" -DCMAKE_PREFIX_PATH="$QtDir" -DOPENREMOTE_BUILD_NUMBER=$BuildNum -DOPENREMOTE_GIT_COMMIT=$ShortSha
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
& (Join-Path $Root "windows\stage.ps1") -BuildDir $BuildDir -QtDir $QtDir -VsDir $VsDir -To $DistDir
Copy-Item -Force (Join-Path $BuildDir "openremote_server.exe") $DistDir
Copy-Item -Force (Join-Path $BuildDir "openremote_selftest.exe") $DistDir

if ($Msi) {
    $Stage = Join-Path $Root "dist_win\OpenRemote"
    if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
    & (Join-Path $Root "windows\stage.ps1") -BuildDir $BuildDir -QtDir $QtDir -VsDir $VsDir -To $Stage
    & (Join-Path $Root "windows\build_msi.ps1") -Source $Stage -Version "1.2.$BuildNum" -Out (Join-Path $Root "dist_win\OpenRemote-Windows-x86_64.msi")
}

Write-Host "=== DONE! Standalone outputs in $DistDir ===" -ForegroundColor Green
