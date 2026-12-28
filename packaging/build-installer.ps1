[CmdletBinding()]
param(
    [string]$PackagePath
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$buildRoot = Join-Path $repoRoot 'build'
$projectText = Get-Content -LiteralPath (Join-Path $repoRoot 'CMakeLists.txt') -Raw
$versionMatch = [regex]::Match($projectText, '(?im)^project\s*\(\s*Yeet\s+VERSION\s+([0-9]+(?:\.[0-9]+){2})')
if (-not $versionMatch.Success) { throw 'Could not read the Yeet version from CMakeLists.txt.' }
$version = $versionMatch.Groups[1].Value

if ([string]::IsNullOrWhiteSpace($PackagePath)) {
    $defaultFolder = Join-Path $buildRoot 'package'
    $defaultZip = Join-Path $buildRoot "Yeet-v$version-windows-x64.zip"
    $PackagePath = if (Test-Path -LiteralPath $defaultFolder -PathType Container) { $defaultFolder } else { $defaultZip }
}
if (-not [IO.Path]::IsPathRooted($PackagePath)) { $PackagePath = Join-Path $repoRoot $PackagePath }
$package = Get-Item -LiteralPath $PackagePath -ErrorAction Stop
if (-not $package.PSIsContainer -and $package.Extension -ine '.zip') {
    throw 'PackagePath must name a package directory or ZIP file.'
}

$stageRoot = Join-Path $buildRoot ".yeet-setup-stage-$version-$([guid]::NewGuid().ToString('N'))"
$stagePrefix = [IO.Path]::GetFullPath($buildRoot).TrimEnd('\') + '\'
$stageFullPath = [IO.Path]::GetFullPath($stageRoot)
if (-not $stageFullPath.StartsWith($stagePrefix, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'The temporary package staging path escaped the build folder.'
}
New-Item -ItemType Directory -Path $stageFullPath | Out-Null

try {
    if ($package.PSIsContainer) {
        Get-ChildItem -LiteralPath $package.FullName -Force | Copy-Item -Destination $stageFullPath -Recurse -Force
    } else {
        Expand-Archive -LiteralPath $package.FullName -DestinationPath $stageFullPath -Force
    }

    $phpMyAdminTarget = Join-Path $stageFullPath 'optional\phpmyadmin\5.2.3'
    $phpMyAdminIndex = Join-Path $phpMyAdminTarget 'index.php'
    if (-not (Test-Path -LiteralPath $phpMyAdminIndex -PathType Leaf)) {
        $bundledPath = Join-Path $stageFullPath 'bin\phpmyadmin\5.2.3'
        if (Test-Path -LiteralPath (Join-Path $bundledPath 'index.php') -PathType Leaf) {
            New-Item -ItemType Directory -Path $phpMyAdminTarget -Force | Out-Null
            Get-ChildItem -LiteralPath $bundledPath -Force | Copy-Item -Destination $phpMyAdminTarget -Recurse -Force
        } else {
            $phpMyAdminArchive = Join-Path $repoRoot 'resources\packages\phpMyAdmin-5.2.3-all-languages.zip'
            if (-not (Test-Path -LiteralPath $phpMyAdminArchive -PathType Leaf)) {
                throw 'The bundled phpMyAdmin 5.2.3 package was not found.'
            }
            $phpMyAdminStage = Join-Path $stageFullPath '.phpmyadmin-source'
            Expand-Archive -LiteralPath $phpMyAdminArchive -DestinationPath $phpMyAdminStage -Force
            $phpMyAdminSource = Join-Path $phpMyAdminStage 'phpMyAdmin-5.2.3-all-languages'
            if (-not (Test-Path -LiteralPath (Join-Path $phpMyAdminSource 'index.php') -PathType Leaf)) {
                throw 'The bundled phpMyAdmin package did not contain index.php.'
            }
            New-Item -ItemType Directory -Path $phpMyAdminTarget -Force | Out-Null
            Get-ChildItem -LiteralPath $phpMyAdminSource -Force | Copy-Item -Destination $phpMyAdminTarget -Recurse -Force
            Remove-Item -LiteralPath $phpMyAdminStage -Recurse -Force
        }
    }

    if (-not (Test-Path -LiteralPath $phpMyAdminIndex -PathType Leaf)) {
        throw 'The phpMyAdmin setup component could not be staged.'
    }
    $bundledSetup = Join-Path $stageFullPath 'yeet-setup.exe'
    if (Test-Path -LiteralPath $bundledSetup -PathType Leaf) {
        Remove-Item -LiteralPath $bundledSetup -Force
    }
    $legacyPhpMyAdmin = Join-Path $stageFullPath 'bin\phpmyadmin'
    if (Test-Path -LiteralPath $legacyPhpMyAdmin -PathType Container) {
        Remove-Item -LiteralPath $legacyPhpMyAdmin -Recurse -Force
    }

    $runtimeBin = Join-Path $stageFullPath 'bin'
    if (Test-Path -LiteralPath $runtimeBin -PathType Container) {
        Get-ChildItem -LiteralPath $runtimeBin -File -Recurse |
            Where-Object { $_.Extension -in @('.pdb', '.lib', '.exp', '.ilk') } |
            Remove-Item -Force
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $payloadZip = Join-Path $buildRoot 'YeetPayload.zip'
    if (Test-Path -LiteralPath $payloadZip) { Remove-Item -LiteralPath $payloadZip -Force }
    [System.IO.Compression.ZipFile]::CreateFromDirectory(
        $stageFullPath,
        $payloadZip,
        [System.IO.Compression.CompressionLevel]::Optimal,
        $false
    )

    $cmakeCachePath = Join-Path $buildRoot 'CMakeCache.txt'
    $cmakeMatch = [regex]::Match((Get-Content -LiteralPath $cmakeCachePath -Raw), '(?m)^CMAKE_COMMAND:INTERNAL=(.+)$')
    if (-not $cmakeMatch.Success) { throw 'Configure Yeet with CMake and MSVC before building the installer.' }
    $cmake = $cmakeMatch.Groups[1].Value.Trim()
    & $cmake -S $repoRoot -B $buildRoot "-DYEET_SETUP_PAYLOAD=$payloadZip"
    if ($LASTEXITCODE -ne 0) { throw 'CMake could not configure the embedded installer payload.' }

    $buildLog = Join-Path $buildRoot 'installer-build.log'
    & $cmake --build $buildRoot --config Release --target yeet_setup -- /verbosity:minimal /p:BuildProjectReferences=false *> $buildLog
    if ($LASTEXITCODE -ne 0) {
        Get-Content -LiteralPath $buildLog -Tail 80
        throw "MSVC could not build Yeet Setup. See $buildLog for details."
    }

    $outputDirectory = Join-Path $buildRoot 'installer'
    New-Item -ItemType Directory -Path $outputDirectory -Force | Out-Null
    $outputPath = Join-Path $outputDirectory "Yeet-Setup-v$version-x64.exe"
    Copy-Item -LiteralPath (Join-Path $buildRoot 'Release\yeet-setup.exe') -Destination $outputPath -Force
    Get-Item -LiteralPath $outputPath | Select-Object FullName, Length, LastWriteTime
} finally {
    if (Test-Path -LiteralPath $stageFullPath -PathType Container) {
        Remove-Item -LiteralPath $stageFullPath -Recurse -Force
    }
}
