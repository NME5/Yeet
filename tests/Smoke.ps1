param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [string]$ExpectedVersion = '0.2.0',
    [switch]$CliOnly
)
$ErrorActionPreference = 'Stop'
$exePath = (Resolve-Path -LiteralPath $Exe).Path

function Invoke-Cli([string]$Command, [int]$ExpectedCode, [string]$ExpectedText, [bool]$ErrorOutput = $false) {
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $exePath
    $info.Arguments = $Command
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $process = [System.Diagnostics.Process]::Start($info)
    try {
        $outTask = $process.StandardOutput.ReadToEndAsync()
        $errTask = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(10000)) { $process.Kill(); throw "CLI timed out: $Command" }
        $stdout = $outTask.GetAwaiter().GetResult()
        $stderr = $errTask.GetAwaiter().GetResult()
        $actual = if ($ErrorOutput) { $stderr } else { $stdout }
        $other = if ($ErrorOutput) { $stdout } else { $stderr }
        if ($process.ExitCode -ne $ExpectedCode -or !$actual.Contains($ExpectedText) -or $other.Length -ne 0) {
            throw "CLI check failed: $Command; exit=$($process.ExitCode); stdout=$stdout; stderr=$stderr"
        }
        Write-Output "PASS CLI $Command (exit $ExpectedCode)"
    } finally { $process.Dispose() }
}

Invoke-Cli '--help' 0 'Usage: yeet'
Invoke-Cli '-h' 0 'Usage: yeet'
Invoke-Cli '--version' 0 "Yeet $ExpectedVersion"
Invoke-Cli 'status' 0 'No services are configured'
Invoke-Cli 'start' 3 'No services were started' $true
Invoke-Cli 'stop' 3 'No services were stopped' $true
Invoke-Cli 'restart' 3 'No services were restarted' $true
Invoke-Cli 'unknown' 2 'Unknown command' $true
Invoke-Cli '""' 2 'Unknown command' $true
foreach ($command in @('--help', '--version', 'start', 'stop', 'restart', 'status')) {
    Invoke-Cli "$command extra" 2 'Expected exactly one command' $true
}

# Run a copied executable from a directory containing spaces and a Unicode character.
$testDirectory = Join-Path ([System.IO.Path]::GetDirectoryName($exePath)) ('Yeet smoke ' + [char]0x03A9 + ' ' + [guid]::NewGuid())
$originalExe = $exePath
try {
    New-Item -ItemType Directory -Path $testDirectory | Out-Null
    $exePath = Join-Path $testDirectory 'yeet.exe'
    Copy-Item -LiteralPath $originalExe -Destination $exePath
    Invoke-Cli '--help' 0 'Usage: yeet'
    Invoke-Cli '--version' 0 "Yeet $ExpectedVersion"
} finally {
    $exePath = $originalExe
    # Explicit files only; no recursive deletion or user-provided directory removal.
    Remove-Item -LiteralPath (Join-Path $testDirectory 'yeet.exe') -ErrorAction SilentlyContinue
    if (Test-Path -LiteralPath $testDirectory) { [System.IO.Directory]::Delete($testDirectory) }
}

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
    Invoke-Cli 'status' 0 'No services are configured'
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
