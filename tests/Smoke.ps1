param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [string]$ExpectedVersion = '0.6.0',
    [switch]$CliOnly
)
$ErrorActionPreference = 'Stop'
$originalExe = (Resolve-Path -LiteralPath $Exe).Path
$testDirectory = Join-Path ([IO.Path]::GetDirectoryName($originalExe)) ('Yeet smoke ' + [char]0x03A9 + ' ' + [guid]::NewGuid())
New-Item -ItemType Directory -Path $testDirectory | Out-Null
$exePath = Join-Path $testDirectory 'yeet.exe'
$runtime = Join-Path $testDirectory 'bin\nginx'
$logs = Join-Path $runtime 'logs'
$statePath = Join-Path $logs 'yeet-nginx.state'
$pidPath = Join-Path $logs 'yeet-nginx.pid'
$nginxExe = Join-Path $runtime 'nginx.exe'
$configPath = Join-Path $testDirectory 'yeet.json'
$phpDirectory = Join-Path $testDirectory 'bin\php'
$phpLogs = Join-Path $phpDirectory 'logs'
$phpState = Join-Path $phpLogs 'yeet-php.state'
$phpExe = Join-Path $phpDirectory 'php-cgi.exe'
$validConfig = '{"services":[{"name":"nginx","executable":"bin/nginx/nginx.exe","workingDirectory":"bin/nginx","arguments":""}]}'

function Invoke-Cli([string]$Command, [int]$ExpectedCode, [string]$ExpectedText, [bool]$ErrorOutput = $false) {
    $info = New-Object Diagnostics.ProcessStartInfo
    $info.FileName = $exePath
    $info.Arguments = $Command
    # Deliberately unrelated to the executable/runtime directory.
    $info.WorkingDirectory = [IO.Path]::GetDirectoryName($originalExe)
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($info)
    try {
        $outTask = $process.StandardOutput.ReadToEndAsync()
        $errTask = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(10000)) { $process.Kill(); $process.WaitForExit(); throw 'CLI timeout' }
        $stdout = $outTask.GetAwaiter().GetResult()
        $stderr = $errTask.GetAwaiter().GetResult()
        $actual = if ($ErrorOutput) { $stderr } else { $stdout }
        $other = if ($ErrorOutput) { $stdout } else { $stderr }
        if ($process.ExitCode -ne $ExpectedCode -or !$actual.Contains($ExpectedText) -or $other.Length) {
            throw "CLI $Command failed: exit=$($process.ExitCode); stdout=$stdout; stderr=$stderr"
        }
        Write-Host "PASS CLI $Command (exit $ExpectedCode)"
        return $actual
    } finally { $process.Dispose() }
}

try {
    Copy-Item -LiteralPath $originalExe -Destination $exePath
    [void](Invoke-Cli '--help' 0 'command [nginx|php]')
    [void](Invoke-Cli '-h' 0 'Usage: yeet')
    [void](Invoke-Cli '--version' 0 "Yeet $ExpectedVersion")
    [void](Invoke-Cli 'status' 1 'Configuration file not found or unreadable' $true)
    $badConfigs = @(
        @('{', 'line'),
        @('{}', 'Expected'),
        @('{"services":true}', "Expected '['"),
        @('{"services":[]}', 'at least one'),
        @('{"services":[{"executable":"x","workingDirectory":"x"}]}', 'name'),
        @('{"services":[{"name":"nginx","workingDirectory":"x"}]}', 'executable'),
        @('{"services":[{"name":"","executable":"x","workingDirectory":"x"}]}', 'must not be empty'),
        @('{"services":[{"name":1}]}', 'Expected'),
        @('{"services":[{"name":"nginx","name":"nginx"}]}', 'Duplicate field'),
        @('{"services":[{"name":"nginx","executable":"x","workingDirectory":"x"},{"name":"nginx","executable":"x","workingDirectory":"x"}]}', 'Duplicate service name'),
        @('{"services":[{"name":"mysql","executable":"x","workingDirectory":"x"}]}', 'Unsupported service'),
        @('{"services":[{"name":"php","executable":"x","workingDirectory":"x","arguments":"-S localhost:9000"}]}', 'php arguments'),
        @('{"services":[{"name":"php","executable":"x","workingDirectory":"x","arguments":"-b 0.0.0.0:9000"}]}', 'php arguments'),
        @('{"services":[{"name":"php","executable":"x","workingDirectory":"x","arguments":"-b 127.0.0.1:65536"}]}', 'port'),
        @('{"services":[{"name":"nginx","executable":"\uD800","workingDirectory":"x"}]}', 'surrogate'),
        @('{"services":[{"name":"nginx","executable":"\u0000","workingDirectory":"x"}]}', 'NUL'),
        @('{"services":[{"name":"nginx","executable":"\z","workingDirectory":"x"}]}', 'escape'),
        @('{"services":[{"name":"nginx","executable":"C:x","workingDirectory":"x"}]}', 'Drive-relative'),
        @('{"services":[{"name":"nginx","executable":"x","workingDirectory":"x","arguments":"-s quit"}]}', 'arguments'),
        @($validConfig + 'x', 'trailing'),
        @($validConfig.Replace('"name"', '"unknown"'), 'Unknown service field')
    )
    foreach ($case in $badConfigs) {
        [IO.File]::WriteAllText($configPath, $case[0])
        [void](Invoke-Cli 'status nginx' 1 $case[1] $true)
    }
    [IO.File]::WriteAllBytes($configPath, [byte[]]@(0xFF,0xFE))
    [void](Invoke-Cli 'status' 1 'UTF-8' $true)
    [IO.File]::WriteAllText($configPath, (' ' * (1024 * 1024 + 1)))
    [void](Invoke-Cli 'status' 1 '1 MiB' $true)
    $absolute = @{services=@(@{name='nginx';executable=$nginxExe;workingDirectory=$runtime;arguments='-q'})} | ConvertTo-Json -Depth 4
    [IO.File]::WriteAllText($configPath, $absolute)
    [void](Invoke-Cli 'start' 1 $runtime $true)
    # UTF-8 BOM, escaped keys, and paths differing from the default installation.
    $customConfig = $validConfig.Replace('bin/nginx', 'custom runtime').Replace('"name"', '"na\u006de"')
    [IO.File]::WriteAllText($configPath, $customConfig, (New-Object Text.UTF8Encoding($true)))
    [void](Invoke-Cli 'start' 1 (Join-Path $testDirectory 'custom runtime') $true)
    [IO.File]::WriteAllText($configPath, $validConfig)
    $stackConfig = '{"services":[{"name":"nginx","executable":"bin/nginx/nginx.exe","workingDirectory":"bin/nginx","arguments":""},{"name":"php","executable":"bin/php/php-cgi.exe","workingDirectory":"bin/php","arguments":"-b 127.0.0.1:9000"}]}'
    [IO.File]::WriteAllText($configPath, $stackConfig)
    $stackStatus = Invoke-Cli 'status' 0 'php  stopped'
    if (!$stackStatus.Contains('nginx  stopped')) { throw 'Missing independent Nginx status' }
    [void](Invoke-Cli 'start' 1 'PHP directory is unavailable' $true)
    [void](Invoke-Cli 'start php' 1 'PHP directory is unavailable' $true)
    $stackStop = Invoke-Cli 'stop' 0 'php is already stopped'
    if ($stackStop.IndexOf('nginx') -gt $stackStop.IndexOf('php')) { throw 'Wrong shutdown order' }
    [void](Invoke-Cli 'status mysql' 2 'Unknown service: mysql' $true)
    New-Item -ItemType Directory -Path $phpDirectory -Force | Out-Null
    [void](Invoke-Cli 'start php' 1 'PHP executable missing or invalid' $true)
    [IO.File]::WriteAllText($phpExe, 'Deliberately not a PE executable.')
    [void](Invoke-Cli 'start php' 1 'Failed to start PHP' $true)
    [IO.File]::WriteAllBytes($phpState, [byte[]]@(1,2,3))
    [void](Invoke-Cli 'stop php' 1 'Failed to validate PHP process identity' $true)
    # An identity pointing at this test runner must fail the executable check.
    # If ownership protection regresses, this child command would kill the test.
    $self = [Diagnostics.Process]::GetCurrentProcess()
    try {
        $stream = [IO.File]::Open($phpState, [IO.FileMode]::Create)
        $writer = New-Object IO.BinaryWriter($stream)
        try {
            $writer.Write([uint32]0x4E344559)
            $writer.Write([uint32]$self.Id)
            $writer.Write([uint64]$self.StartTime.ToUniversalTime().ToFileTimeUtc())
        } finally { $writer.Dispose() }
        [void](Invoke-Cli 'stop php' 1 'Failed to validate PHP process identity' $true)
    } finally { $self.Dispose() }
    [IO.File]::WriteAllBytes($phpState, [byte[]]@())
    [void](Invoke-Cli 'stop php' 0 'already stopped')
    [IO.File]::WriteAllText($configPath, $validConfig)
    foreach ($suffix in @('', ' nginx')) {
        [void](Invoke-Cli "status$suffix" 0 'nginx  stopped (not installed')
        [void](Invoke-Cli "stop$suffix" 0 'already stopped')
        [void](Invoke-Cli "start$suffix" 1 $runtime $true)
        [void](Invoke-Cli "restart$suffix" 1 $runtime $true)
    }
    [void](Invoke-Cli 'unknown' 2 'Unknown command' $true)
    [void](Invoke-Cli '""' 2 'Unknown command' $true)
    foreach ($command in @('start', 'stop', 'restart', 'status')) {
        [void](Invoke-Cli "$command php" 2 'Unknown service: php' $true)
        [void](Invoke-Cli "$command nginx extra" 2 'Expected a command' $true)
    }
    [void](Invoke-Cli '--help nginx' 2 'does not accept a service name' $true)
    [void](Invoke-Cli '--version nginx' 2 'does not accept a service name' $true)

    New-Item -ItemType Directory -Path $logs -Force | Out-Null
    [void](Invoke-Cli 'start' 1 $nginxExe $true)
    [void](Invoke-Cli 'stop' 0 'already stopped')
    $lock = [IO.File]::Open($statePath, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
    try {
        [void](Invoke-Cli 'start nginx' 1 'Win32 error: 32' $true)
        [void](Invoke-Cli '--help' 0 'Usage: yeet')
    } finally { $lock.Dispose() }
    [IO.File]::WriteAllBytes($statePath, [byte[]]@(1,2,3))
    [void](Invoke-Cli 'status nginx' 1 'Win32 error: 13' $true)
    [IO.File]::WriteAllBytes($statePath, [byte[]]@())
    # Not a fake Nginx: this deliberately invalid binary must fail CreateProcessW.
    [IO.File]::WriteAllText($nginxExe, 'This is not an executable.')
    $invalidBinary = Invoke-Cli 'start nginx' 1 'Could not launch nginx -t' $true
    if ($invalidBinary -notmatch 'Win32 error: (193|216)\b') { throw "Unexpected invalid-image error: $invalidBinary" }
    foreach ($pidText in @('invalid', '42949672960', '0')) {
        [IO.File]::WriteAllText($pidPath, $pidText)
        [void](Invoke-Cli 'start nginx' 1 'Win32 error: 13' $true)
    }
    [IO.File]::WriteAllText($pidPath, '12345')
    [void](Invoke-Cli 'start nginx' 1 'reserved Nginx PID file' $true)
    Remove-Item -LiteralPath $pidPath
    Remove-Item -LiteralPath $nginxExe
    Write-Host 'PASS missing/broken installation, state lock and reserved PID protection (no real Nginx)'
    if ($CliOnly) { return }
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class YeetSmokeNative {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindow(string className, string title);
    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
    [DllImport("user32.dll")]
    public static extern bool PostMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);
    [StructLayout(LayoutKind.Sequential)]
    public struct IconIdentifier { public uint size; public IntPtr window; public uint id; public Guid guid; }
    [StructLayout(LayoutKind.Sequential)]
    public struct Rect { public int left, top, right, bottom; }
    [DllImport("shell32.dll")]
    public static extern int Shell_NotifyIconGetRect(ref IconIdentifier icon, out Rect rect);
    public static int IconStatus(IntPtr window) {
        var icon = new IconIdentifier { size = (uint)Marshal.SizeOf(typeof(IconIdentifier)), window = window, id = 1 };
        Rect rect;
        return Shell_NotifyIconGetRect(ref icon, out rect);
    }
}
'@

if ([YeetSmokeNative]::FindWindow('Yeet.TrayWindow', 'Yeet') -ne [IntPtr]::Zero) {
    throw 'Close the existing Yeet instance before running the GUI smoke check.'
}
$guiInfo = New-Object System.Diagnostics.ProcessStartInfo
$guiInfo.FileName = $exePath
$guiInfo.UseShellExecute = $false
$gui = [System.Diagnostics.Process]::Start($guiInfo)
$window = [IntPtr]::Zero
try {
    $deadline = [DateTime]::UtcNow.AddSeconds(10)
    do {
        Start-Sleep -Milliseconds 50
        $window = [YeetSmokeNative]::FindWindow('Yeet.TrayWindow', 'Yeet')
    } while ($window -eq [IntPtr]::Zero -and [DateTime]::UtcNow -lt $deadline -and !$gui.HasExited)
    [uint32]$ownerId = 0
    [void][YeetSmokeNative]::GetWindowThreadProcessId($window, [ref]$ownerId)
    if ($window -eq [IntPtr]::Zero -or $ownerId -ne $gui.Id) { throw 'Owned tray window was not created.' }
    if ([YeetSmokeNative]::IsWindowVisible($window)) { throw 'The message window must stay hidden.' }
    $deadline = [DateTime]::UtcNow.AddSeconds(5)
    while ([YeetSmokeNative]::IconStatus($window) -lt 0 -and [DateTime]::UtcNow -lt $deadline) {
        Start-Sleep -Milliseconds 50
    }
    if ([YeetSmokeNative]::IconStatus($window) -lt 0) { throw 'Notification icon was not registered.' }
    Write-Output 'PASS hidden window and notification icon'
    $duplicate = [System.Diagnostics.Process]::Start($guiInfo)
    try {
        if (!$duplicate.WaitForExit(5000)) { $duplicate.Kill(); throw 'Duplicate tray instance did not exit.' }
        if ($duplicate.ExitCode -ne 0) { throw 'Duplicate tray instance failed.' }
    } finally { $duplicate.Dispose() }
    Write-Output 'PASS single-instance enforcement'
    [void](Invoke-Cli 'status' 0 'stopped')
    $gui.Refresh()
    $cpuStart = $gui.TotalProcessorTime
    Start-Sleep -Seconds 3
    $gui.Refresh()
    Write-Output ('Idle sample: {0:N3} CPU seconds / 3 wall seconds; {1:N2} MiB private; {2} threads; {3} handles' -f ($gui.TotalProcessorTime - $cpuStart).TotalSeconds, ($gui.PrivateMemorySize64 / 1MB), $gui.Threads.Count, $gui.HandleCount)
    if (![YeetSmokeNative]::PostMessage($window, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)) { throw 'WM_CLOSE failed.' }
    if (!$gui.WaitForExit(5000) -or $gui.ExitCode -ne 0) { throw 'Tray did not exit cleanly.' }
    if ([YeetSmokeNative]::IconStatus($window) -ge 0) { throw 'Notification icon remains after exit.' }
    Write-Output 'PASS clean exit and notification-icon removal'
} finally {
    if (!$gui.HasExited) {
        if ($window -ne [IntPtr]::Zero) { [void][YeetSmokeNative]::PostMessage($window, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) }
        if (!$gui.WaitForExit(2000)) { $gui.Kill() }
    }
    $gui.Dispose()
}
# Invalid config must show a native error and exit after dismissal.
[IO.File]::WriteAllText($configPath, '{')
$invalidGui = [Diagnostics.Process]::Start($guiInfo)
try {
    $deadline = [DateTime]::UtcNow.AddSeconds(5)
    do {
        Start-Sleep -Milliseconds 50
        $dialog = [YeetSmokeNative]::FindWindow('#32770', 'Yeet: configuration error')
    } while ($dialog -eq [IntPtr]::Zero -and [DateTime]::UtcNow -lt $deadline)
    [uint32]$dialogOwner = 0
    [void][YeetSmokeNative]::GetWindowThreadProcessId($dialog, [ref]$dialogOwner)
    if ($dialog -eq [IntPtr]::Zero -or $dialogOwner -ne $invalidGui.Id) { throw 'Owned configuration error dialog not shown.' }
    while (![YeetSmokeNative]::IsWindowVisible($dialog) -and [DateTime]::UtcNow -lt $deadline) { Start-Sleep -Milliseconds 50 }
    [void][YeetSmokeNative]::PostMessage($dialog, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    if (!$invalidGui.WaitForExit(5000) -or $invalidGui.ExitCode -ne 1) { throw 'Invalid-config tray did not exit cleanly.' }
    Write-Host 'PASS invalid configuration native dialog and clean failure exit'
} finally {
    if (!$invalidGui.HasExited) { $invalidGui.Kill() }
    $invalidGui.Dispose()
}
} catch {
    Write-Host $_.ScriptStackTrace
    throw
} finally {
    # Exact test artifacts only; no recursive computed-path deletion.
    foreach ($file in @($statePath, $pidPath, $nginxExe, $exePath, $configPath, $phpState, $phpExe)) {
        if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file }
    }
    foreach ($directory in @($logs, $runtime, $phpLogs, $phpDirectory, (Join-Path $testDirectory 'bin'), $testDirectory)) {
        if (Test-Path -LiteralPath $directory) { [IO.Directory]::Delete($directory) }
    }
}
