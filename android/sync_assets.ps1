# 同步引擎资源和指定项目资源到 Android assets 目录（UTF-8 BOM 必需）
# 普通项目使用 Gradle 的打包资源清单，并将结果复制到旧版输出目录。
# 体素原型使用 Gradle 的体素清单、场景设置和资源包。

[CmdletBinding()]
param(
    [string]$ProjectPath = "../projects/third-person-navigation",
    [switch]$VoxelPrototype,
    [switch]$Offline
)

$ErrorActionPreference = "Stop"
$repoRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot ".."))
$targetDir = if ($VoxelPrototype) {
    Join-Path $repoRoot "out\android-voxel-sandbox\assets"
} else {
    Join-Path $PSScriptRoot "app/src/main/assets"
}

function Resolve-ProjectPath([string]$Path) {
    if ([string]::IsNullOrWhiteSpace($Path)) {
        throw "ProjectPath 不能为空"
    }
    if ([System.IO.Path]::IsPathRooted($Path)) {
        return [System.IO.Path]::GetFullPath($Path)
    }

    # 兼容从 android/ 目录传入 ..\projects\...，以及从仓库根目录传入 projects/...
    $fromScript = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot $Path))
    if (Test-Path -LiteralPath $fromScript -PathType Container) {
        return $fromScript
    }
    return [System.IO.Path]::GetFullPath((Join-Path $repoRoot $Path))
}

function Sync-ProjectAssets([string]$ProjectDir, [string]$Destination) {
    $gradleArgs = @('-p', $PSScriptRoot, ':app:syncMikanProjectAssets', '--console=plain')
    if ($VoxelPrototype) {
        $gradleArgs += '-PmikanVoxelPrototype=true'
    } else {
        $gradleArgs += "-PmikanProjectPath=$ProjectDir"
    }
    if ($Offline) {
        $gradleArgs += '--offline'
    }
    $installedGradle = Get-Command gradle -CommandType Application -ErrorAction SilentlyContinue
    if ($Offline -and $installedGradle) {
        & $installedGradle.Source @gradleArgs
    } elseif ([System.Environment]::OSVersion.Platform -eq [System.PlatformID]::Win32NT) {
        & (Join-Path $PSScriptRoot 'gradlew.bat') @gradleArgs
    } else {
        & sh (Join-Path $PSScriptRoot 'gradlew') @gradleArgs
    }
    if ($LASTEXITCODE -ne 0) {
        throw "Gradle Android 资源同步失败（exit=$LASTEXITCODE）"
    }

    $stagedDir = Join-Path $PSScriptRoot 'app/build/generated/mikan-project-assets'
    if (!(Test-Path -LiteralPath (Join-Path $stagedDir 'mikan_android_scene.txt') -PathType Leaf) -and
        !(Test-Path -LiteralPath (Join-Path $stagedDir 'resources.pak') -PathType Leaf)) {
        throw "Gradle Android 资源输出不存在: $stagedDir"
    }
    $existing = Get-Item -LiteralPath $Destination -Force -ErrorAction SilentlyContinue
    if ($existing -and ($existing.Attributes -band [System.IO.FileAttributes]::ReparsePoint)) {
        throw "资源输出目录不能是链接或联接点: $Destination"
    }

    $syncId = [System.Guid]::NewGuid().ToString('N')
    $pendingDir = "$Destination.pending-$syncId"
    $backupDir = "$Destination.backup-$syncId"
    try {
        Copy-Item -LiteralPath $stagedDir -Destination $pendingDir -Recurse
        if (Test-Path -LiteralPath $Destination) {
            Move-Item -LiteralPath $Destination -Destination $backupDir
        }
        try {
            Move-Item -LiteralPath $pendingDir -Destination $Destination
        } catch {
            if (Test-Path -LiteralPath $backupDir) {
                Move-Item -LiteralPath $backupDir -Destination $Destination
            }
            throw
        }
        if (Test-Path -LiteralPath $backupDir) {
            Remove-Item -LiteralPath $backupDir -Recurse -Force
        }
    } finally {
        if (Test-Path -LiteralPath $pendingDir) {
            Remove-Item -LiteralPath $pendingDir -Recurse -Force
        }
    }
    Write-Host "Android assets synced to $Destination" -ForegroundColor Green
}

$projectSourceDir = if ($VoxelPrototype) {
    Join-Path $repoRoot 'projects/voxel-sandbox'
} else {
    Resolve-ProjectPath $ProjectPath
}
Sync-ProjectAssets $projectSourceDir $targetDir
