param([Parameter(Mandatory=$true)][string]$Exe)
$ErrorActionPreference = 'Stop'
$sourceExe = (Resolve-Path -LiteralPath $Exe).Path
$outputDirectory = [IO.Path]::GetDirectoryName($sourceExe)
function Resolve-RuntimeDirectory([string]$Service, [string]$Executable) {
    $base = Join-Path $outputDirectory ("bin\" + $Service)
    if (Test-Path -LiteralPath (Join-Path $base $Executable) -PathType Leaf) { return $base }
    if (Test-Path -LiteralPath $base -PathType Container) {
        $versioned = Get-ChildItem -LiteralPath $base -Directory | Where-Object {
            Test-Path -LiteralPath (Join-Path $_.FullName $Executable) -PathType Leaf
        } | Sort-Object { try { [version]$_.Name } catch { [version]'0.0' } } -Descending | Select-Object -First 1
        if ($versioned) { return $versioned.FullName }
    }
    return $null
}
$sourcePhp = Resolve-RuntimeDirectory 'php' 'php-cgi.exe'
$sourceNginx = Resolve-RuntimeDirectory 'nginx' 'nginx.exe'
if (!$sourcePhp -or !$sourceNginx) {
    Write-Host 'SKIP: local PHP and Nginx binaries are required. No runtime downloads or simulated integration results.'
    exit 77
}
$testName = 'Yeet stack ' + [guid]::NewGuid()
$root = Join-Path $outputDirectory $testName
$app = Join-Path $root 'yeet.exe'
$php = Join-Path $root 'bin\php'
$nginx = Join-Path $root 'bin\nginx'
$completed = $false
$listener = $null
$owned = New-Object 'System.Collections.Generic.List[System.Diagnostics.Process]'
$httpProbe = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 0)
$httpProbe.Start()
$httpPort = $httpProbe.LocalEndpoint.Port
$httpProbe.Stop()
$fastcgiProbe = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 0)
$fastcgiProbe.Start()
$fastcgiPort = $fastcgiProbe.LocalEndpoint.Port
$fastcgiProbe.Stop()
function Run([string]$Command, [int]$Code, [string]$Text) {
    $info = New-Object Diagnostics.ProcessStartInfo
    $info.FileName = $app
    $info.Arguments = $Command
    $info.WorkingDirectory = $outputDirectory
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $p = [Diagnostics.Process]::Start($info)
    try {
        $out = $p.StandardOutput.ReadToEndAsync()
        $err = $p.StandardError.ReadToEndAsync()
        if (!$p.WaitForExit(40000)) { $p.Kill(); throw 'Yeet timeout' }
        $resultText = $out.GetAwaiter().GetResult() + $err.GetAwaiter().GetResult()
        foreach ($match in [regex]::Matches($resultText, 'started \(PID (\d+)\)')) {
            $child = [Diagnostics.Process]::GetProcessById([int]$match.Groups[1].Value)
            [void]$child.Handle
            $owned.Add($child)
        }
        if ($p.ExitCode -ne $Code -or !$resultText.Contains($Text)) { throw "Failed '$Command': exit=$($p.ExitCode); $resultText" }
        Write-Host "PASS stack: $Command"
        return $resultText
    } finally { $p.Dispose() }
}
try {
    foreach ($dir in @($php, (Join-Path $nginx 'conf'), (Join-Path $nginx 'logs'), (Join-Path $nginx 'temp'), (Join-Path $root 'www'))) {
        New-Item -ItemType Directory -Path $dir -Force | Out-Null
    }
    Copy-Item -LiteralPath $sourceExe -Destination $app
    Get-ChildItem -LiteralPath $sourcePhp -File | Where-Object { $_.Extension -in @('.exe','.dll') } | Copy-Item -Destination $php
    Copy-Item -LiteralPath (Join-Path $sourceNginx 'nginx.exe') -Destination $nginx
    Get-ChildItem -LiteralPath $sourceNginx -Filter '*.dll' -File | Copy-Item -Destination $nginx
    Copy-Item -LiteralPath (Join-Path $sourceNginx 'conf\fastcgi_params') -Destination (Join-Path $nginx 'conf')
    Copy-Item -LiteralPath (Join-Path $sourceNginx 'conf\mime.types') -Destination (Join-Path $nginx 'conf')
    $ini = Get-Content -LiteralPath (Join-Path $PSScriptRoot '..\yeet.ini') -Raw
    $ini = $ini.Replace('http=8080', "http=$httpPort").Replace('fastcgi=9000', "fastcgi=$fastcgiPort")
    New-Item -ItemType Directory -Path (Join-Path $root 'resources') -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\resources\nginx.conf.example') -Destination (Join-Path $root 'resources')
    New-Item -ItemType Directory -Path (Join-Path $root 'config\templates') -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\config\templates\site.conf.tpl') -Destination (Join-Path $root 'config\templates')
    # This lifecycle test terminates the parent PID intentionally. Parallelism and job cleanup are checked separately.
    $ini = $ini.Replace('php_workers=2', 'php_workers=1')
    [IO.File]::WriteAllText((Join-Path $root 'yeet.ini'), $ini)
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\www\index.php') -Destination (Join-Path $root 'www')
    # Use isolated loopback ports; never stop an unrelated listener.
    $start = Run 'start' 0 'nginx started'
    if ($start.IndexOf('php started') -lt 0 -or $start.IndexOf('php started') -gt $start.IndexOf('nginx started')) { throw 'Wrong startup order' }
    $status = Run 'status' 0 'php  running'
    if (!$status.Contains('nginx  running')) { throw 'Nginx not running' }
    $response = Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:$httpPort/index.php" -TimeoutSec 5
    if ($response.Content.Trim() -ne 'Yeet PHP is working') { throw 'PHP was not executed through Nginx' }
    [void](Run 'start php' 1 'already running')
    [void](Run 'restart' 0 'nginx started')
    $stop = Run 'stop' 0 'php stopped'
    if ($stop.IndexOf('nginx stopped') -gt $stop.IndexOf('php stopped')) { throw 'Wrong shutdown order' }
    foreach ($p in $owned) { if (!$p.WaitForExit(5000)) { throw 'Managed process survived shutdown' } }
    # Explicit local ini discovery, verified through a request.
    [IO.File]::WriteAllText((Join-Path $php 'php.ini'), 'precision=9')
    [IO.File]::WriteAllText((Join-Path $root 'www\ini.php'), '<?php echo ini_get("precision");')
    [void](Run 'start' 0 'nginx started')
    $iniResponse = Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:$httpPort/ini.php" -TimeoutSec 5
    if ($iniResponse.Content.Trim() -ne '9') { throw 'Local php.ini not loaded' }
    [void](Run 'stop php' 0 'php stopped')
    [void](Run 'status php' 0 'php  stopped')
    try {
        Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:$httpPort/index.php" -TimeoutSec 5 | Out-Null
        throw 'Expected HTTP 502 with PHP stopped'
    } catch { if (!$_.Exception.Response -or [int]$_.Exception.Response.StatusCode -ne 502) { throw } }
    [void](Run 'stop' 0 'already stopped')
    $listener = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, $fastcgiPort)
    $listener.Server.ExclusiveAddressUse = $true
    $listener.Start()
    [void](Run 'start php' 1 'port is already in use')
    [void](Run 'status php' 0 'stopped')
    $listener.Stop(); $listener = $null
    # Partial startup leaves PHP running when Nginx's config is invalid.
    [IO.File]::WriteAllText((Join-Path $nginx 'conf\nginx.conf'), 'invalid_directive;')
    [void](Run 'start' 1 'Startup incomplete')
    [void](Run 'status php' 0 'running')
    [void](Run 'stop' 0 'php stopped')
    [void](Run 'start php' 0 'php started')
    $owned[$owned.Count - 1].Kill(); $owned[$owned.Count - 1].WaitForExit()
    [void](Run 'status php' 0 'stopped')
    [void](Run 'stop php' 0 'already stopped')
    $completed = $true
} finally {
    if ($listener) { $listener.Stop() }
    if (Test-Path -LiteralPath $app) {
        try { [void](Run 'stop' 0 'stopped') } catch { $completed = $false; Write-Warning $_ }
    }
    foreach ($p in $owned) { if (!$p.HasExited) { $completed = $false }; $p.Dispose() }
    if ($completed) {
        $resolved = (Resolve-Path -LiteralPath $root).Path
        if ([IO.Path]::GetDirectoryName($resolved) -ne $outputDirectory -or [IO.Path]::GetFileName($resolved) -ne $testName) { throw 'Unsafe cleanup path' }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    } else { Write-Warning "Preserved stack runtime and identity records: $root" }
}
