param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [string]$ExpectedVersion = '0.4.0',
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
    [void](Invoke-Cli '--help' 0 'command [nginx]')
    [void](Invoke-Cli '-h' 0 'Usage: yeet')
    [void](Invoke-Cli '--version' 0 "Yeet $ExpectedVersion")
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
} catch {
    Write-Host $_.ScriptStackTrace
    throw
} finally {
    # Exact test artifacts only; no recursive computed-path deletion.
    foreach ($file in @($statePath, $pidPath, $nginxExe, $exePath)) {
        if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file }
    }
    foreach ($directory in @($logs, $runtime, (Join-Path $testDirectory 'bin'), $testDirectory)) {
        if (Test-Path -LiteralPath $directory) { [IO.Directory]::Delete($directory) }
    }
}
