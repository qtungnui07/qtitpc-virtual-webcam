# qtitpcwebcam - Android build script.
# Builds the debug (and optionally release) APK. Requires the Android SDK
# (ANDROID_HOME or android/local.properties) and a JDK 17+ (JAVA_HOME).
# Usage: powershell -ExecutionPolicy Bypass -File scripts\build-android.ps1 [-Release] [-Install]
param(
  [switch]$Release,
  [switch]$Install
)

$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
$gradle = "$env:USERPROFILE\gradle-8.7\bin\gradle.bat"
if (-not (Test-Path $gradle)) {
  # Fall back to the wrapper (downloads Gradle on first use).
  $gradle = Join-Path $repoRoot "android\gradlew.bat"
}

Push-Location (Join-Path $repoRoot "android")
try {
  $task = if ($Release) { "assembleRelease" } else { "assembleDebug" }
  Write-Host "Building $task ..."
  & $gradle $task --no-daemon
  if ($LASTEXITCODE -ne 0) { Write-Error "Gradle build failed ($LASTEXITCODE)" }

  $apk = if ($Release) {
    Join-Path $repoRoot "android\app\build\outputs\apk\release\app-release.apk"
  } else {
    Join-Path $repoRoot "android\app\build\outputs\apk\debug\app-debug.apk"
  }
  Write-Host "APK: $apk"

  if ($Install) {
    $adb = "$env:LOCALAPPDATA\Android\Sdk\platform-tools\adb.exe"
    if (-not (Test-Path $adb)) { $adb = "adb" }
    & $adb devices
    & $adb install -r $apk
  }
} finally {
  Pop-Location
}
