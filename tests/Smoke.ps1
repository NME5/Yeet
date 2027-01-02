param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [string]$ExpectedVersion = '1.0.0',
    [switch]$CliOnly
)
$ErrorActionPreference = 'Stop'
$originalExe = (Resolve-Path -LiteralPath $Exe).Path
$outputDirectory = [IO.Path]::GetDirectoryName($originalExe)
$testName = 'Yeet smoke ' + [guid]::NewGuid()
$testDirectory = Join-Path $outputDirectory $testName
New-Item -ItemType Directory -Path $testDirectory | Out-Null
$exePath = Join-Path $testDirectory 'yeet.exe'
$iniPath = Join-Path $testDirectory 'yeet.ini'
$nginxDirectory = Join-Path $testDirectory 'bin\nginx'
$nginxExe = Join-Path $nginxDirectory 'nginx.exe'
$phpBase = Join-Path $testDirectory 'bin\php'
$phpExe = Join-Path $phpBase 'php-cgi.exe'

function Invoke-Cli([string]$Command, [int]$ExpectedCode, [string]$ExpectedText, [bool]$ErrorOutput = $false) {
    $info = New-Object Diagnostics.ProcessStartInfo
    $info.FileName = $exePath
    $info.Arguments = $Command
    $info.WorkingDirectory = $outputDirectory
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($info)
    try {
        $outTask = $process.StandardOutput.ReadToEndAsync()
        $errTask = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(10000)) { $process.Kill(); $process.WaitForExit(); throw "CLI timed out: $Command" }
        $stdout = $outTask.GetAwaiter().GetResult()
        $stderr = $errTask.GetAwaiter().GetResult()
        $actual = if ($ErrorOutput) { $stderr } else { $stdout }
        $other = if ($ErrorOutput) { $stdout } else { $stderr }
        if ($process.ExitCode -ne $ExpectedCode -or !$actual.Contains($ExpectedText) -or $other.Length) {
            throw "CLI '$Command' failed: exit=$($process.ExitCode); stdout=$stdout; stderr=$stderr"
        }
        Write-Host "PASS CLI $Command (exit $ExpectedCode)"
        return $actual
    } finally { $process.Dispose() }
}

try {
    Copy-Item -LiteralPath $originalExe -Destination $exePath
    [void](Invoke-Cli '--help' 0 'Usage: yeet')
    [void](Invoke-Cli '-h' 0 'notification-area application')
    [void](Invoke-Cli '--version' 0 "Yeet $ExpectedVersion")
    [void](Invoke-Cli 'status' 0 'No local service runtimes were found')
    if (!(Test-Path -LiteralPath $iniPath)) { throw 'Yeet did not create its default yeet.ini.' }
    [void](Invoke-Cli 'start' 0 'No local service runtimes were found')
    [void](Invoke-Cli 'stop' 0 'No local service runtimes were found')
    [void](Invoke-Cli 'unknown' 2 'Unknown command' $true)
    [void](Invoke-Cli '--help nginx' 2 'does not accept a service name' $true)

    New-Item -ItemType Directory -Path $nginxDirectory -Force | Out-Null
    [IO.File]::WriteAllText($nginxExe, 'This is deliberately not a PE executable.')
    New-Item -ItemType Directory -Path $phpBase -Force | Out-Null
    [IO.File]::WriteAllText($phpExe, 'This is deliberately not a PE executable.')
    $nginxPortProbe = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 0)
    $nginxPortProbe.Start()
    $nginxTestPort = $nginxPortProbe.LocalEndpoint.Port
    $nginxPortProbe.Stop()
    $defaultIni = Get-Content -LiteralPath $iniPath -Raw
    [IO.File]::WriteAllText($iniPath, $defaultIni.Replace('http=8080', "http=$nginxTestPort"))
    $status = Invoke-Cli 'status' 0 'php  stopped'
    if (!$status.Contains('nginx  stopped')) { throw 'Nginx was missing from the dynamic registry.' }
    [void](Invoke-Cli 'status mysql' 2 'Unknown service: mysql' $true)
    $fakeNginxConfig = Join-Path $nginxDirectory 'conf'
    New-Item -ItemType Directory -Path $fakeNginxConfig -Force | Out-Null
    [IO.File]::WriteAllText((Join-Path $fakeNginxConfig 'nginx.conf'), 'events {}')
    $invalidNginx = Invoke-Cli 'start nginx' 1 'nginx -t' $true
    if ($invalidNginx -notmatch 'Win32 error: (193|216)\b') { throw 'Invalid Nginx image did not fail safely.' }

    $listener = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 9000)
    $listener.Server.ExclusiveAddressUse = $true
    $listener.Start()
    try { [void](Invoke-Cli 'start php' 1 'FastCGI port is already in use' $true) }
    finally { $listener.Stop() }

    # Version folders sort numerically: 8.10 follows 8.9, and "default" chooses 8.10.
    Remove-Item -LiteralPath $phpExe
    foreach ($version in @('8.9', '8.10')) {
        $folder = Join-Path $phpBase $version
        New-Item -ItemType Directory -Path $folder -Force | Out-Null
        [IO.File]::WriteAllText((Join-Path $folder 'php-cgi.exe'), 'Not a PE executable.')
    }
    [IO.File]::WriteAllText($iniPath, "[app]`ntld=test`nauto_start=0`n[ports]`nhttp=8080`nhttps=443`nfastcgi=9000`nmysql=3306`nmariadb=3307`npostgresql=5432`n[versions]`nphp=default`nnginx=default`n")
    [void](Invoke-Cli 'status php' 0 'php  stopped')
    $selected = Get-Content -LiteralPath $iniPath -Raw
    if ($selected -notmatch '(?im)^php=8\.10$') { throw "Newest PHP version was not selected naturally: $selected" }
    $versionFailure = Invoke-Cli 'start php' 1 '8.10\php-cgi.exe' $true
    if ($versionFailure -notmatch 'Win32 error: (193|216)\b') { throw 'Selected PHP image did not fail safely.' }

    [IO.File]::WriteAllText($iniPath, "[app]`ntld=test`nauto_start=0`n[ports]`nhttp=0`n")
    [void](Invoke-Cli 'status' 1 'ports.http must be a whole number from 1 to 65535' $true)
    [IO.File]::WriteAllText($iniPath, "[app]`ntld=test`nauto_start=0`n[ports]`nhttp=8080`nhttps=443`nfastcgi=9000`nmysql=3306`nmariadb=3307`npostgresql=5432`n")
    [void](Invoke-Cli 'status php' 0 'php  stopped')
    Write-Host 'PASS INI validation, dynamic runtimes, natural version selection and port conflict detection'

    if ($CliOnly) { return }
    Add-Type @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class YeetSmokeNative {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindow(string className, string title);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
    [DllImport("user32.dll")]
    public static extern bool PostMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetWindowText(IntPtr window, StringBuilder text, int capacity);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr window, int id);
    public static string WindowText(IntPtr window) {
        var text = new StringBuilder(512);
        GetWindowText(window, text, text.Capacity);
        return text.ToString();
    }
}
'@
    if ([YeetSmokeNative]::FindWindow('Shell_TrayWnd', $null) -eq [IntPtr]::Zero) {
        Write-Host 'SKIP tray interaction: Windows notification area is not available in this session.'
        return
    }
    if ([YeetSmokeNative]::FindWindow('Yeet.TrayWindow', 'Yeet') -ne [IntPtr]::Zero) {
        throw 'Close the existing Yeet tray instance before this smoke check.'
    }
    $guiInfo = New-Object Diagnostics.ProcessStartInfo
    $guiInfo.FileName = $exePath
    $guiInfo.WorkingDirectory = $testDirectory
    $guiInfo.UseShellExecute = $false
    $gui = [Diagnostics.Process]::Start($guiInfo)
    try {
        $deadline = [DateTime]::UtcNow.AddSeconds(10)
        do {
            Start-Sleep -Milliseconds 50
            $window = [YeetSmokeNative]::FindWindow('Yeet.TrayWindow', 'Yeet')
        } while ($window -eq [IntPtr]::Zero -and [DateTime]::UtcNow -lt $deadline -and !$gui.HasExited)
        [uint32]$ownerId = 0
        [void][YeetSmokeNative]::GetWindowThreadProcessId($window, [ref]$ownerId)
        if ($window -eq [IntPtr]::Zero -or $ownerId -ne $gui.Id) { throw 'Tray window was not created.' }
        if ([YeetSmokeNative]::IsWindowVisible($window)) { throw 'The notification window must stay hidden.' }
        $dialog = [YeetSmokeNative]::FindWindow('#32770', 'Yeet')
        if ($dialog -ne [IntPtr]::Zero) {
            $message = [YeetSmokeNative]::WindowText([YeetSmokeNative]::GetDlgItem($dialog, 0xFFFF))
            if ($message -match 'notification icon') {
                [void][YeetSmokeNative]::PostMessage($dialog, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
                [void]$gui.WaitForExit(5000)
                Write-Host 'SKIP tray interaction: this session rejected the notification icon.'
                return
            }
            throw ('Tray initialization displayed an error dialog: ' + $message)
        }
        $duplicate = [Diagnostics.Process]::Start($guiInfo)
        try {
            if (!$duplicate.WaitForExit(5000) -or $duplicate.ExitCode -ne 0) { throw 'Second tray instance did not exit cleanly.' }
        } finally { $duplicate.Dispose() }
        if (![YeetSmokeNative]::PostMessage($window, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)) { throw 'WM_CLOSE failed.' }
        if (!$gui.WaitForExit(10000) -or $gui.ExitCode -ne 0) { throw 'Tray did not shut down cleanly.' }
        Write-Host 'PASS hidden tray window, successful initialization, single instance and clean shutdown'
    } finally {
        if (!$gui.HasExited) { $gui.Kill(); $gui.WaitForExit() }
        $gui.Dispose()
    }
} finally {
    if (Test-Path -LiteralPath $testDirectory) {
        $resolved = (Resolve-Path -LiteralPath $testDirectory).Path
        if ([IO.Path]::GetDirectoryName($resolved) -ne $outputDirectory -or [IO.Path]::GetFileName($resolved) -ne $testName) {
            throw 'Unsafe smoke-test cleanup path.'
        }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
