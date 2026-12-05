[CmdletBinding()]
param(
    [switch]$PrepareOnly,
    [switch]$Offline,
    [string]$SigningConfig
)

$ErrorActionPreference = 'Stop'
$repo = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$output = Join-Path $repo 'out/android-voxel-sandbox'
if ($PrepareOnly) {
    & (Join-Path $PSScriptRoot 'sync_assets.ps1') -VoxelPrototype -Offline:$Offline
    return
}

$gradleApk = Join-Path $PSScriptRoot 'app/build/outputs/apk/debug/app-debug.apk'
$gradleArgs = @(':app:assembleDebug', '-PmikanVoxelPrototype=true', '--console=plain')
if ($Offline) { $gradleArgs += '--offline' }
if ($SigningConfig) {
    $configPath = (Resolve-Path -LiteralPath $SigningConfig).ProviderPath
    $gradleArgs += "-PmikanSigningConfig=$configPath"
}
Push-Location -LiteralPath $PSScriptRoot
try {
    & ./gradlew.bat @gradleArgs
    if ($LASTEXITCODE -ne 0) { throw "Android build failed ($LASTEXITCODE)." }
} finally {
    Pop-Location
}

New-Item -ItemType Directory -Force -Path $output | Out-Null
$apk = Join-Path $output 'voxel-sandbox-arm64.apk'
Copy-Item -LiteralPath $gradleApk -Destination $apk -Force
Write-Host "APK: $apk"
