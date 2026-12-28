param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [Parameter(Mandatory = $true)][string]$MysqlDirectory
)
$ErrorActionPreference = 'Stop'
$sourceExe = (Resolve-Path -LiteralPath $Exe).Path
$mysqlRoot = Resolve-Path -LiteralPath $MysqlDirectory -ErrorAction SilentlyContinue
if (!$mysqlRoot) {
    Write-Host 'SKIP: local MySQL runtime is not installed.'
    exit 77
}
$sourceVersion = Get-ChildItem -LiteralPath $mysqlRoot.Path -Directory | Where-Object {
    Test-Path -LiteralPath (Join-Path $_.FullName 'bin\mysqld.exe') -PathType Leaf
} | Sort-Object { try { [version]$_.Name } catch { [version]'0.0' } } -Descending | Select-Object -First 1
if (!$sourceVersion) {
    Write-Host 'SKIP: local MySQL runtime is not installed. No runtime was downloaded.'
    exit 77
}
$outputDirectory = [IO.Path]::GetDirectoryName($sourceExe)
$testName = 'MySQL runtime ' + [guid]::NewGuid()
$root = Join-Path $outputDirectory $testName
$version = $sourceVersion.Name
$exePath = Join-Path $root 'yeet.exe'
$data = Join-Path $root ("data\mysql\" + $version)
$portProbe = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 0)
$portProbe.Start()
$port = $portProbe.LocalEndpoint.Port
$portProbe.Stop()
$keepRoot = $false

function Invoke-Process([string]$FileName, [string[]]$Arguments, [int]$TimeoutMilliseconds = 240000) {
    $info = New-Object Diagnostics.ProcessStartInfo
    $info.FileName = $FileName
    $info.Arguments = [string]::Join(' ', @($Arguments | ForEach-Object { '"' + $_ + '"' }))
    $info.WorkingDirectory = $root
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($info)
    try {
        $stdoutTask = $process.StandardOutput.ReadToEndAsync()
        $stderrTask = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit($TimeoutMilliseconds)) {
            $process.Kill()
            $process.WaitForExit()
            throw ("Process timed out: " + $FileName + " " + $info.Arguments)
        }
        $stdout = $stdoutTask.GetAwaiter().GetResult()
        $stderr = $stderrTask.GetAwaiter().GetResult()
        return @{ Code = $process.ExitCode; Text = $stdout + $stderr }
    } finally {
        $process.Dispose()
    }
}
function Invoke-Yeet([string[]]$Arguments) {
    $result = Invoke-Process $exePath $Arguments
    Write-Host ("yeet " + ($Arguments -join ' ') + " => exit " + $result.Code + ": " + $result.Text.Trim())
    return $result
}
function Invoke-Query {
    $client = Join-Path $root ("bin\mysql\" + $version + "\bin\mysql.exe")
    return Invoke-Process $client @('--protocol=TCP', '--host=127.0.0.1', ('--port=' + $port),
        '--user=root', '--batch', '--skip-column-names', '-e', 'SELECT VERSION();') 30000
}
function Stop-TestService {
    if (!(Test-Path -LiteralPath $exePath)) { return }
    try {
        $status = Invoke-Yeet @('status', 'mysql')
        if ($status.Code -ne 0) {
            $script:keepRoot = $true
            return
        }
        if ($status.Text -match 'mysql\s+running\s+PID\s+(\d+)') {
            $servicePid = [int]$Matches[1]
            $stop = Invoke-Yeet @('stop', 'mysql')
            if ($stop.Code -ne 0 -or $stop.Text -notmatch 'stopped gracefully') {
                $script:keepRoot = $true
                return
            }
            Start-Sleep -Milliseconds 300
            if (Get-Process -Id $servicePid -ErrorAction SilentlyContinue) {
                $script:keepRoot = $true
            }
        }
    } catch {
        $script:keepRoot = $true
        Write-Warning ("Could not verify temporary MySQL shutdown: " + $_)
    }
}

try {
    New-Item -ItemType Directory -Path (Join-Path $root 'bin\mysql') -Force | Out-Null
    Copy-Item -LiteralPath $sourceVersion.FullName -Destination (Join-Path $root 'bin\mysql') -Recurse
    Copy-Item -LiteralPath $sourceExe -Destination $exePath
    $iniLines = @(
        '[app]', 'tld=test', 'auto_start=0',
        '[ports]', 'http=8080', 'https=443', 'fastcgi=9000', ('mysql=' + $port), 'mariadb=3307', 'postgresql=5432',
        '[versions]', ('mysql=' + $version)
    )
    [IO.File]::WriteAllText((Join-Path $root 'yeet.ini'), [string]::Join([Environment]::NewLine, $iniLines), [Text.Encoding]::ASCII)

    New-Item -ItemType Directory -Path $data -Force | Out-Null
    $sentinel = Join-Path $data 'yeet-flow-safety-marker.txt'
    [IO.File]::WriteAllText($sentinel, 'must survive a rejected partial init')
    $partial = Invoke-Yeet @('start', 'mysql')
    if ($partial.Code -ne 1 -or $partial.Text -notmatch 'contains data but is incomplete') {
        throw 'Partial nonempty data was not rejected safely.'
    }
    if ([IO.File]::ReadAllText($sentinel) -ne 'must survive a rejected partial init') {
        throw 'Yeet changed a nonempty, incomplete data directory.'
    }
    Write-Host 'PASS incomplete nonempty data is refused without changing its sentinel.'
    Remove-Item -LiteralPath $sentinel
    Remove-Item -LiteralPath $data

    $first = Invoke-Yeet @('start', 'mysql')
    if ($first.Code -ne 0 -or $first.Text -notmatch 'mysql started \(PID (\d+)\)') {
        throw 'Fresh MySQL first-run initialization/start failed.'
    }
    $query = $null
    for ($attempt = 0; $attempt -lt 30; $attempt++) {
        $query = Invoke-Query
        if ($query.Code -eq 0) { break }
        Start-Sleep -Seconds 1
    }
    if (!$query -or $query.Code -ne 0 -or $query.Text -notmatch '^9\.') {
        throw ("Fresh MySQL connection failed: " + ($query | Out-String))
    }
    Write-Host ("PASS fresh MySQL query returned version " + $query.Text)
    [IO.File]::WriteAllText((Join-Path $data 'yeet-flow-safety-marker.txt'), 'preserve existing data across restart')

    $restart = Invoke-Yeet @('restart', 'mysql')
    if ($restart.Code -ne 0 -or $restart.Text -notmatch 'mysql started') {
        throw 'MySQL restart did not complete.'
    }
    $query = $null
    for ($attempt = 0; $attempt -lt 30; $attempt++) {
        $query = Invoke-Query
        if ($query.Code -eq 0) { break }
        Start-Sleep -Seconds 1
    }
    if (!$query -or $query.Code -ne 0 -or
        !(Test-Path -LiteralPath (Join-Path $data 'yeet-flow-safety-marker.txt'))) {
        throw 'MySQL did not reconnect or restart changed existing data.'
    }
    Write-Host 'PASS restart reconnects and preserves existing data.'

    $stop = Invoke-Yeet @('stop', 'mysql')
    if ($stop.Code -ne 0 -or $stop.Text -notmatch 'stopped gracefully') {
        throw 'MySQL graceful stop failed.'
    }
    $status = Invoke-Yeet @('status', 'mysql')
    if ($status.Code -ne 0 -or $status.Text -notmatch 'mysql\s+stopped') {
        throw 'MySQL status did not report stopped after shutdown.'
    }
    if (!(Test-Path -LiteralPath (Join-Path $data 'ibdata1')) -or
        !(Test-Path -LiteralPath (Join-Path $data 'mysql'))) {
        throw 'Expected initialized MySQL files are missing after stop.'
    }
    Write-Host 'PASS graceful stop, stopped status, and data markers.'
} catch {
    $keepRoot = $true
    Write-Host ("MYSQL FLOW FAIL: " + $_.Exception.Message)
    throw
} finally {
    Stop-TestService
    if (Test-Path -LiteralPath $root) {
        $resolved = (Resolve-Path -LiteralPath $root).Path
        if ([IO.Path]::GetDirectoryName($resolved) -ne $outputDirectory -or
            [IO.Path]::GetFileName($resolved) -ne $testName) {
            throw 'Refusing cleanup because the generated MySQL test path does not match.'
        }
        if ($keepRoot) {
            Write-Warning ("Preserved MySQL flow files for review: " + $resolved)
        } else {
            Remove-Item -LiteralPath $resolved -Recurse -Force
        }
    }
}