param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [Parameter(Mandatory = $true)][string]$NginxDirectory
)
$ErrorActionPreference = 'Stop'
$sourceNginx = Join-Path $NginxDirectory 'nginx.exe'
if (!(Test-Path -LiteralPath $sourceNginx -PathType Leaf) -and (Test-Path -LiteralPath $NginxDirectory -PathType Container)) {
    $versioned = Get-ChildItem -LiteralPath $NginxDirectory -Directory | Where-Object {
        Test-Path -LiteralPath (Join-Path $_.FullName 'nginx.exe') -PathType Leaf
    } | Sort-Object { try { [version]$_.Name } catch { [version]'0.0' } } -Descending | Select-Object -First 1
    if ($versioned) { $sourceNginx = Join-Path $versioned.FullName 'nginx.exe' }
}
if (!(Test-Path -LiteralPath $sourceNginx -PathType Leaf)) {
    Write-Host 'SKIP: real nginx.exe is absent. No Nginx runtime results are claimed and nothing will be downloaded.'
    exit 77
}
$sourceExe = (Resolve-Path -LiteralPath $Exe).Path
$sourceNginx = (Resolve-Path -LiteralPath $sourceNginx).Path
$outputDirectory = [IO.Path]::GetDirectoryName($sourceExe)
$testName = 'Nginx runtime ' + [guid]::NewGuid()
$testRoot = Join-Path $outputDirectory $testName
$runtime = Join-Path $testRoot 'bin\nginx'
$exePath = Join-Path $testRoot 'yeet.exe'
$configPath = Join-Path $runtime 'conf\nginx.conf'
$nginxExe = Join-Path $runtime 'nginx.exe'
$master = $null
$listener = $null
$completed = $false

function Invoke-Yeet([string]$Arguments, [int]$Code, [string]$Text) {
    $info = New-Object Diagnostics.ProcessStartInfo
    $info.FileName = $exePath
    $info.Arguments = $Arguments
    $info.WorkingDirectory = $outputDirectory
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($info)
    try {
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(40000)) { $process.Kill(); $process.WaitForExit(); throw 'Yeet timed out.' }
        $output = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
        if ($output -match 'nginx started \(PID (\d+)\)') {
            if ($script:master) { $script:master.Dispose() }
            $script:master = [Diagnostics.Process]::GetProcessById([int]$Matches[1])
            [void]$script:master.Handle
        }
        if ($process.ExitCode -ne $Code -or !$output.Contains($Text)) {
            throw "Unexpected result for '$Arguments': exit=$($process.ExitCode); $output"
        }
        Write-Host "PASS real Nginx: $Arguments"
        return $output
    } finally { $process.Dispose() }
}

try {
    New-Item -ItemType Directory -Path (Join-Path $runtime 'conf') -Force | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $runtime 'logs') | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $runtime 'temp') | Out-Null
    Copy-Item -LiteralPath $sourceExe -Destination $exePath
    Copy-Item -LiteralPath $sourceNginx -Destination $nginxExe
    [IO.File]::WriteAllText((Join-Path $testRoot 'yeet.ini'), "[app]`ntld=test`nauto_start=0`n[ports]`nhttp=8080`nhttps=443`nfastcgi=9000`nmysql=3306`nmariadb=3307`npostgresql=5432`n[versions]`nnginx=default`n")
    # Stock Windows distributions are standalone; retain any adjacent runtime DLLs.
    Get-ChildItem -LiteralPath ([IO.Path]::GetDirectoryName($sourceNginx)) -Filter '*.dll' -File |
        Copy-Item -Destination $runtime
    Copy-Item -LiteralPath (Join-Path ([IO.Path]::GetDirectoryName($sourceNginx)) 'conf\mime.types') -Destination (Join-Path $runtime 'conf')
    $listener = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 0)
    $listener.Start()
    $port = $listener.LocalEndpoint.Port
    $listener.Stop()
    $listener = $null
    $ini = Get-Content -LiteralPath (Join-Path $testRoot 'yeet.ini') -Raw
    [IO.File]::WriteAllText((Join-Path $testRoot 'yeet.ini'), $ini.Replace('http=8080', "http=$port"))
    $configuration = "worker_processes 1;`nevents { worker_connections 64; }`nhttp { access_log off; server { listen 127.0.0.1:$port; location / { return 200 'Yeet runtime test'; } } }`n"
    [IO.File]::WriteAllText($configPath, $configuration)
    [void](Invoke-Yeet 'status nginx' 0 'stopped')
    [void](Invoke-Yeet 'stop nginx' 0 'already stopped')
    [void](Invoke-Yeet 'start nginx' 0 'nginx started')
    [void](Invoke-Yeet 'status' 0 "running  PID $($master.Id)")
    [void](Invoke-Yeet 'start' 1 'already running')
    $response = Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:$port/" -TimeoutSec 5
    if ($response.StatusCode -ne 200 -or $response.Content -notmatch 'Yeet runtime test') { throw 'HTTP probe failed.' }
    $oldMaster = $master
    $master = $null
    try {
        [void](Invoke-Yeet 'restart' 0 'nginx started')
        if (!$oldMaster.WaitForExit(5000)) { throw 'Restart left the original master alive.' }
    } finally { $oldMaster.Dispose() }
    [void](Invoke-Yeet 'stop' 0 'stopped gracefully')
    if (!$master.WaitForExit(5000)) { throw 'Master did not exit after stop.' }
    [void](Invoke-Yeet 'status nginx' 0 'stopped')
    [void](Invoke-Yeet 'stop' 0 'already stopped')

    # Exercise absolute paths and the supported argument using the same runtime.
    [IO.File]::WriteAllText((Join-Path $testRoot 'yeet.ini'), "[app]`ntld=test`nauto_start=0`n[ports]`nhttp=$port`nhttps=443`nfastcgi=9000`nmysql=3306`nmariadb=3307`npostgresql=5432`n[versions]`nnginx=default`n")

    [IO.File]::WriteAllText($configPath, 'invalid_nginx_directive;')
    [void](Invoke-Yeet 'start' 1 ' -t failed')
    [void](Invoke-Yeet 'status' 0 'stopped')
    [IO.File]::WriteAllText($configPath, $configuration)
    $listener = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, $port)
    $listener.Server.ExclusiveAddressUse = $true
    $listener.Start()
    [void](Invoke-Yeet 'start nginx' 1 "Nginx HTTP port $port is already in use")
    [void](Invoke-Yeet 'status' 0 'stopped')
    $listener.Stop()
    $listener = $null
    [void](Invoke-Yeet 'start' 0 'nginx started')
    [void](Invoke-Yeet 'stop nginx' 0 'stopped gracefully')
    # Validate the shipped FastCGI configuration even without an installed PHP.
    $sourceNginxConfig = Join-Path ([IO.Path]::GetDirectoryName($sourceNginx)) 'conf\fastcgi_params'
    Copy-Item -LiteralPath $sourceNginxConfig -Destination (Join-Path $runtime 'conf')
    New-Item -ItemType Directory -Path (Join-Path $testRoot 'www') | Out-Null
    $sample = Get-Content -LiteralPath (Join-Path $PSScriptRoot '..\resources\nginx.conf.example') -Raw
    $sample = $sample.Replace('@YEET_WEB_ROOT@', (Join-Path $testRoot 'www').Replace('\', '/'))
    $sample = $sample.Replace('@YEET_CONFIG_ROOT@', (Join-Path $testRoot 'config').Replace('\', '/'))
    $sample = $sample.Replace('@YEET_HTTP_PORT@', [string]$port)
    $sample = $sample.Replace('@YEET_FASTCGI_PORT@', '9000')
    [IO.File]::WriteAllText($configPath, $sample)
    [void](Invoke-Yeet 'start' 0 'nginx started')
    [void](Invoke-Yeet 'stop' 0 'stopped gracefully')
    Write-Host 'PASS real Nginx lifecycle, HTTP, configuration failure, occupied port, duplicate start, foreign working directory and FastCGI sample syntax (not PHP execution)'
    $completed = $true
} catch {
    Write-Host $_.ScriptStackTrace
    throw
} finally {
    if ($listener) { $listener.Stop() }
    # A failed start may have retained an identity without printing a success PID.
    # Preserve all recovery records and diagnostics if any assertion failed.
    $safeToRemove = $completed
    if ($master) {
        try {
            if (!$master.HasExited) {
                try { [void](Invoke-Yeet 'stop' 0 'stopped gracefully') } catch { Write-Warning $_ }
                if (!$master.HasExited) {
                    $safeToRemove = $false
                    Write-Warning "Master PID $($master.Id) remains; preserving $testRoot for safe manual recovery."
                }
            }
        } finally { $master.Dispose() }
    }
    if ($safeToRemove -and (Test-Path -LiteralPath $testRoot)) {
        # This directory was generated by this run. Validate both parent and leaf
        # before deleting the copied distribution and logs recursively.
        $resolved = (Resolve-Path -LiteralPath $testRoot).Path
        if ([IO.Path]::GetDirectoryName($resolved) -ne $outputDirectory -or
            [IO.Path]::GetFileName($resolved) -ne $testName) { throw 'Unsafe test cleanup path.' }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
    elseif (Test-Path -LiteralPath $testRoot) { Write-Warning "Preserved runtime test files: $testRoot" }
}
