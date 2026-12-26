[CmdletBinding()]
param(
    [string]$PackagePath,
    [string]$InnoCompiler,
    [string]$SetupExe
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$buildRoot = Join-Path $repoRoot 'build'
$projectText = Get-Content -LiteralPath (Join-Path $repoRoot 'CMakeLists.txt') -Raw
$versionMatch = [regex]::Match($projectText, '(?im)^project\s*\(\s*Yeet\s+VERSION\s+([0-9]+(?:\.[0-9]+){2})')
if (-not $versionMatch.Success) {
    throw 'Could not read the Yeet version from CMakeLists.txt.'
}
$version = $versionMatch.Groups[1].Value

if (-not (Test-Path -LiteralPath $buildRoot -PathType Container)) {
    New-Item -ItemType Directory -Path $buildRoot | Out-Null
}

if ([string]::IsNullOrWhiteSpace($PackagePath)) {
    $defaultFolder = Join-Path $buildRoot 'package'
    $defaultZip = Join-Path $buildRoot "Yeet-v$version-windows-x64.zip"
    if (Test-Path -LiteralPath $defaultFolder -PathType Container) {
        $PackagePath = $defaultFolder
    } else {
        $PackagePath = $defaultZip
    }
}
if (-not [IO.Path]::IsPathRooted($PackagePath)) {
    $PackagePath = Join-Path $repoRoot $PackagePath
}
$packageItem = Get-Item -LiteralPath $PackagePath -ErrorAction Stop

if ([string]::IsNullOrWhiteSpace($InnoCompiler)) {
    $compilerCommand = Get-Command ISCC.exe -ErrorAction SilentlyContinue
    if ($compilerCommand) {
        $InnoCompiler = $compilerCommand.Source
    } else {
        $compilerCandidates = @(
            (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 7\ISCC.exe'),
            (Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Inno Setup 7\ISCC.exe'),
            (Join-Path $env:ProgramFiles 'Inno Setup 7\ISCC.exe'),
            (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'),
            (Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Inno Setup 6\ISCC.exe'),
            (Join-Path $env:ProgramFiles 'Inno Setup 6\ISCC.exe')
        )
        $registeredCompilerCandidates = Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*' -ErrorAction SilentlyContinue |
            Where-Object { $_.DisplayName -like 'Inno Setup*' -and $_.InstallLocation } |
            ForEach-Object { Join-Path $_.InstallLocation 'ISCC.exe' }
        $wingetPackages = Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages'
        $wingetCompilerCandidates = @()
        if (Test-Path -LiteralPath $wingetPackages -PathType Container) {
            $wingetCompilerCandidates = Get-ChildItem -LiteralPath $wingetPackages -Directory -Filter 'JRSoftware.InnoSetup.7*' -ErrorAction SilentlyContinue |
                ForEach-Object { Get-ChildItem -LiteralPath $_.FullName -Filter 'ISCC.exe' -File -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1 } |
                ForEach-Object { $_.FullName }
        }
        $InnoCompiler = @($compilerCandidates + $registeredCompilerCandidates + $wingetCompilerCandidates) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
    }
}
if (-not $InnoCompiler -or -not (Test-Path -LiteralPath $InnoCompiler -PathType Leaf)) {
    throw 'Inno Setup 7 or 6 was not found. Install Inno Setup and rerun this script.'
}
$InnoCompiler = (Resolve-Path -LiteralPath $InnoCompiler).Path

$stageDir = $null
try {
    if ($packageItem.PSIsContainer) {
        $payloadDir = $packageItem.FullName
    } elseif ($packageItem.Extension -ieq '.zip') {
        $buildPrefix = [IO.Path]::GetFullPath($buildRoot).TrimEnd('\') + '\'
        $stageDir = [IO.Path]::GetFullPath((Join-Path $buildRoot ".yeet-installer-stage-$version-$([guid]::NewGuid().ToString('N'))"))
        if (-not $stageDir.StartsWith($buildPrefix, [StringComparison]::OrdinalIgnoreCase)) {
            throw 'The temporary package extraction path escaped the build folder.'
        }
        New-Item -ItemType Directory -Path $stageDir | Out-Null
        Expand-Archive -LiteralPath $packageItem.FullName -DestinationPath $stageDir -Force
        $payloadDir = $stageDir
    } else {
        throw 'PackagePath must name a package directory or a .zip file.'
    }

    $setupPath = Join-Path $payloadDir 'yeet-setup.exe'
    if (Test-Path -LiteralPath $setupPath -PathType Leaf) {
        $payloadDir = (Get-Item -LiteralPath $setupPath).Directory.FullName
    } else {
        $setupFile = Get-ChildItem -LiteralPath $payloadDir -Filter 'yeet-setup.exe' -File -Recurse | Select-Object -First 1
        if (-not $setupFile) {
            throw 'The package does not contain yeet-setup.exe.'
        }
        $payloadDir = $setupFile.Directory.FullName
    }
    foreach ($requiredFile in @('yeet.exe', 'yeet-uninstall.exe', 'yeet-hosts-helper.exe')) {
        if (-not (Test-Path -LiteralPath (Join-Path $payloadDir $requiredFile) -PathType Leaf)) {
            throw "The package is missing $requiredFile beside yeet-setup.exe."
        }
    }

    # Use a freshly built wizard when repackaging an existing release ZIP.
    $setupOverride = ''
    if ($SetupExe) {
        $setupOverride = (Resolve-Path -LiteralPath $SetupExe).Path
        if (-not (Test-Path -LiteralPath $setupOverride -PathType Leaf)) {
            throw 'SetupExe must name the built Yeet wizard executable.'
        }
    }

    $installerScript = Join-Path $PSScriptRoot 'YeetBootstrapper.iss'
    $compilerArguments = @(
        "/DYeetVersion=$version",
        "/DPayloadDir=$payloadDir",
        $installerScript
    )
    if ($setupOverride) {
        $compilerArguments = @("/DSetupExe=$setupOverride") + $compilerArguments
    }
    & $InnoCompiler /Q @compilerArguments
    if ($LASTEXITCODE -ne 0) {
        throw "Inno Setup compilation failed with exit code $LASTEXITCODE."
    }

    $installerPath = Join-Path $buildRoot "installer\Yeet-Setup-v$version-x64.exe"
    if (-not (Test-Path -LiteralPath $installerPath -PathType Leaf)) {
        throw 'The compiler completed without creating the expected setup executable.'
    }
    Get-Item -LiteralPath $installerPath | Select-Object FullName, Length, LastWriteTime
} finally {
    if ($stageDir -and (Test-Path -LiteralPath $stageDir -PathType Container)) {
        $buildPrefix = [IO.Path]::GetFullPath($buildRoot).TrimEnd('\') + '\'
        $stageFullPath = [IO.Path]::GetFullPath($stageDir)
        if ($stageFullPath.StartsWith($buildPrefix, [StringComparison]::OrdinalIgnoreCase)) {
            Remove-Item -LiteralPath $stageFullPath -Recurse -Force
        }
    }
}
