# qtitpcwebcam - Windows build script (CMake + Ninja + MSVC).
# Usage: powershell -ExecutionPolicy Bypass -File scripts\build-windows.ps1 [-Test] [-Clean]
param(
  [switch]$Test,
  [switch]$Clean
)

$ErrorActionPreference = "Stop"

# Locate Visual Studio (VS 2022 / VS 18) via vswhere.
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
  Write-Error "vswhere.exe not found - install Visual Studio 2022 or newer with the C++ workload."
}
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { Write-Error "No Visual Studio installation with C++ tools found." }
Write-Host "Visual Studio: $vsPath"

$devCmd = Join-Path $vsPath "Common7\Tools\VsDevCmd.bat"
$cmake = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if (-not (Test-Path $cmake)) { $cmake = "cmake.exe" }
$ninja = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
if (-not (Test-Path $ninja)) { $ninja = "ninja.exe" }

$repoRoot = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $repoRoot "build\windows"
New-Item -ItemType Directory -Force -Path $buildDir | Out-Null

if ($Clean -and (Test-Path (Join-Path $buildDir "CMakeCache.txt"))) {
  Remove-Item (Join-Path $buildDir "CMakeCache.txt") -Force
}

# Build the command as a temporary .cmd batch file (PS 5.1-safe).
$batch = Join-Path $env:TEMP "qtw_build.cmd"
$testStep = ""
if ($Test) {
  $testStep = "echo Running tests...& `"$buildDir\tests\windows\qtitpcwebcam-tests.exe`"& if errorlevel 1 exit /b 1"
}
@"
@echo off
call "$devCmd" -arch=x64 -no_logo
cd /d "$buildDir"
echo Configuring...
"$cmake" -G Ninja "$repoRoot"
if errorlevel 1 exit /b 1
echo Building...
"$ninja"
if errorlevel 1 exit /b 1
$testStep
"@ | Set-Content -Path $batch -Encoding Ascii

Write-Host "Configure + build..."
# Redirect stderr to stdout inside cmd: under Windows PowerShell 5.1 with
# $ErrorActionPreference=Stop, native stderr lines with PS-level 2>&1 become
# terminating NativeCommandErrors even when the command succeeds.
& cmd /s /c " ""$batch"" 2>&1 "
if ($LASTEXITCODE -ne 0) { Write-Error "Build failed ($LASTEXITCODE)" }

Write-Host ""
Write-Host "Artifacts:"
Get-ChildItem $buildDir -Include *.exe,*.dll -Recurse | ForEach-Object { Write-Host ("  " + $_.FullName) }
Write-Host "Done."
