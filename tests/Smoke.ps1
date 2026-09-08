param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [string]$ExpectedVersion = '0.3.0',
    [switch]$CliOnly
)
$ErrorActionPreference = 'Stop'
$originalExe = (Resolve-Path -LiteralPath $Exe).Path
$testDirectory = Join-Path ([IO.Path]::GetDirectoryName($originalExe)) ('Yeet smoke ' + [char]0x03A9 + ' ' + [guid]::NewGuid())
New-Item -ItemType Directory -Path $testDirectory | Out-Null
$exePath = Join-Path $testDirectory 'yeet.exe'
$otherExe = Join-Path $testDirectory 'other.exe'
$statePath = Join-Path $testDirectory 'Yeet\test-service.state'
$ownedChildren = New-Object 'System.Collections.Generic.List[System.Diagnostics.Process]'
$originalAppData = [Environment]::GetEnvironmentVariable('LOCALAPPDATA', 'Process')

function Start-Cli([string]$Command) {
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $exePath
    $info.Arguments = $Command
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    return [Diagnostics.Process]::Start($info)
}

function Finish-Cli([Diagnostics.Process]$Process) {
    try {
        $outTask = $Process.StandardOutput.ReadToEndAsync()
        $errTask = $Process.StandardError.ReadToEndAsync()
        if (!$Process.WaitForExit(10000)) {
            $Process.Kill()
            $Process.WaitForExit()
            throw 'CLI timed out.'
        }
        $stdout = $outTask.GetAwaiter().GetResult()
        $stderr = $errTask.GetAwaiter().GetResult()
        if ($stdout -match 'started \(PID (\d+)\)') {
            $child = [Diagnostics.Process]::GetProcessById([int]$Matches[1])
            # Retain a real process handle for failure cleanup, never just a PID.
            [void]$child.Handle
            $ownedChildren.Add($child)
        }
        return [pscustomobject]@{ Code = $Process.ExitCode; Out = $stdout; Err = $stderr }
    } finally { $Process.Dispose() }
}

function Invoke-Cli([string]$Command, [int]$ExpectedCode, [string]$ExpectedText, [bool]$ErrorOutput = $false) {
    $result = Finish-Cli (Start-Cli $Command)
    $actual = if ($ErrorOutput) { $result.Err } else { $result.Out }
    $other = if ($ErrorOutput) { $result.Out } else { $result.Err }
    if ($result.Code -ne $ExpectedCode -or !$actual.Contains($ExpectedText) -or $other.Length -ne 0) {
        throw "CLI check failed: $Command; exit=$($result.Code); stdout=$($result.Out); stderr=$($result.Err)"
    }
    Write-Host "PASS CLI $Command (exit $ExpectedCode)"
    return $actual
}

function Write-Identity([Diagnostics.Process]$Child, [long]$CreationTime) {
    [byte[]]$record = [BitConverter]::GetBytes([uint32]0x54334559) +
        [BitConverter]::GetBytes([uint32]$Child.Id) + [BitConverter]::GetBytes($CreationTime)
    [IO.File]::WriteAllBytes($statePath, $record)
}

try {
    # Inherit the environment directly: CTest may supply Path and PATH together,
    # which the .NET Framework child-environment dictionary cannot represent.
    [Environment]::SetEnvironmentVariable('LOCALAPPDATA', $testDirectory, 'Process')
    Copy-Item -LiteralPath $originalExe -Destination $exePath
    [void](Invoke-Cli '--help' 0 'Usage: yeet')
    [void](Invoke-Cli '-h' 0 'Usage: yeet')
    [void](Invoke-Cli '--version' 0 "Yeet $ExpectedVersion")
    [void](Invoke-Cli 'stop' 0 'already stopped')
    [void](Invoke-Cli 'status' 0 'stopped')
    [void](Invoke-Cli 'start' 0 'started (PID ')
    $first = $ownedChildren[$ownedChildren.Count - 1]
    [void](Invoke-Cli 'status' 0 "running  PID $($first.Id)")
    [void](Invoke-Cli 'start' 1 'already running' $true)
    [void](Invoke-Cli 'restart' 0 'started (PID ')
    if (!$first.WaitForExit(5000)) { throw 'Restart did not stop the original child.' }
    $restarted = $ownedChildren[$ownedChildren.Count - 1]
    if ($restarted.Id -eq $first.Id) { throw 'Restart did not replace the child.' }
    [void](Invoke-Cli 'status' 0 "running  PID $($restarted.Id)")
    [void](Invoke-Cli 'stop' 0 'stopped')
    if (!$restarted.WaitForExit(5000)) { throw 'Stop did not terminate the child.' }
    [void](Invoke-Cli 'stop' 0 'already stopped')

    # Every public operation keeps the record exclusively open for its transaction.
    $lock = [IO.File]::Open($statePath, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
    try {
        [void](Invoke-Cli 'start' 1 'Win32 error: 32' $true)
        [void](Invoke-Cli '--help' 0 'Usage: yeet')
    } finally { $lock.Dispose() }

    $concurrent = @()
    try {
        for ($index = 0; $index -lt 6; ++$index) { $concurrent += Start-Cli 'start' }
        $outcomes = @($concurrent | ForEach-Object { Finish-Cli $_ })
        $concurrent = @()
        if (@($outcomes | Where-Object { $_.Code -eq 0 }).Count -ne 1) {
            throw 'Concurrent starts must create exactly one service.'
        }
        foreach ($outcome in $outcomes) {
            if ($outcome.Code -ne 0 -and ($outcome.Code -ne 1 -or
                ($outcome.Err -notmatch 'already running|Win32 error: 32'))) {
                throw 'Unexpected concurrent-start failure.'
            }
        }
    } finally {
        foreach ($pending in $concurrent) {
            try { if (!$pending.HasExited) { $pending.Kill(); $pending.WaitForExit() } } finally { $pending.Dispose() }
        }
    }
    Write-Host 'PASS concurrent starts and exclusive state lock'
    $external = $ownedChildren[$ownedChildren.Count - 1]
    $external.Kill()
    $external.WaitForExit()
    [void](Invoke-Cli 'status' 0 'stopped')
    [void](Invoke-Cli 'start' 0 'started (PID ')
    [void](Invoke-Cli 'stop' 0 'stopped')

    [IO.File]::WriteAllBytes($statePath, [byte[]]@(1, 2, 3))
    [void](Invoke-Cli 'status' 1 'Win32 error: 13' $true)
    [void](Invoke-Cli 'start' 1 'Win32 error: 13' $true)
    [IO.File]::WriteAllBytes($statePath, [byte[]]@())

    # A controlled unrelated image must never be stopped, even with a valid PID/time.
    Copy-Item -LiteralPath $originalExe -Destination $otherExe
    $otherInfo = New-Object Diagnostics.ProcessStartInfo
    $otherInfo.FileName = $otherExe
    $otherInfo.Arguments = '--yeet-test-service'
    $otherInfo.UseShellExecute = $false
    $otherInfo.CreateNoWindow = $true
    $unrelated = [Diagnostics.Process]::Start($otherInfo)
    [void]$unrelated.Handle
    $ownedChildren.Add($unrelated)
    Write-Identity $unrelated ($unrelated.StartTime.ToFileTimeUtc())
    [void](Invoke-Cli 'stop' 1 'Win32 error: 13' $true)
    if ($unrelated.HasExited) { throw 'Stopped an unrelated image.' }
    Write-Identity $unrelated ($unrelated.StartTime.ToFileTimeUtc() + 1)
    [void](Invoke-Cli 'stop' 0 'already stopped')
    if ($unrelated.HasExited) { throw 'Stopped a process with mismatched creation time.' }
    $unrelated.Kill()
    $unrelated.WaitForExit()
    Write-Host 'PASS malformed record, unrelated image and stale identity protection'

    [void](Invoke-Cli 'unknown' 2 'Unknown command' $true)
    [void](Invoke-Cli '""' 2 'Unknown command' $true)
    foreach ($command in @('--help', '--version', 'start', 'stop', 'restart', 'status')) {
        [void](Invoke-Cli "$command extra" 2 'Expected exactly one command' $true)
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
    [Environment]::SetEnvironmentVariable('LOCALAPPDATA', $originalAppData, 'Process')
    foreach ($child in $ownedChildren) {
        try {
            if (!$child.HasExited) { $child.Kill(); $child.WaitForExit() }
        } finally { $child.Dispose() }
    }
    # Remove only the known test files; never recursively delete a computed path.
    foreach ($file in @($statePath, $exePath, $otherExe)) {
        if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file }
    }
    $stateDirectory = Join-Path $testDirectory 'Yeet'
    if (Test-Path -LiteralPath $stateDirectory) { [IO.Directory]::Delete($stateDirectory) }
    [IO.Directory]::Delete($testDirectory)
}
