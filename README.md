# Yeet

**Yeet** is my personal Windows local development environment project, built to explore how lightweight, fast, and simple a native developer tool can be.

It is inspired by tools like Laragon and XAMPP, but focuses more heavily on low resource usage, fast startup, and a minimal experience.

## Why Yeet?

I wanted to build something that goes deeper than typical application development and helps me understand native Windows software, process management, performance optimization, and developer tooling.

The main question behind the project is:

> How lightweight can a useful local development tool be?

## Goals

* Extremely low memory usage

* Near-zero CPU usage while idle

* Fast startup

* Native Windows experience

* Minimal dependencies

* Both UI and CLI workflows

Example CLI usage:

```bash

yeet start

yeet stop

yeet restart

yeet status

```

## Planned Features

* Local service management

* PHP, Nginx, and MySQL support

* Local project management

* `.test` development domains

* Runtime version switching

* Local HTTPS

* CLI controls

Yeet is still in early development, so these features will be added gradually.

## Tech

* C++20

* Win32 API

* MSVC

* CMake

* Windows

No Electron, Qt, or other heavy UI frameworks.

## Performance Target

My current target is to keep Yeet around:

* **~1–3 MB private memory where practical**

* **~0% CPU while idle**

* **Near-instant startup**

Actual usage may vary as the project develops.

## About This Project

Yeet is a personal portfolio and learning project.

Through it, I am exploring native Windows development, application architecture, process management, memory efficiency, CLI design, and performance-focused software engineering.

## Status

**Phase 3: native process management for a test service.**

Running `yeet` creates one hidden Win32 window and a notification-area icon.
Right-click the icon for **Start Services**, **Stop Services**, **Restart Services**,
**Status**, and **Exit Yeet**. Windows may initially place the icon in the notification overflow.
The current icon is the shared Windows application icon. Clicking it shows status.
Exit Yeet removes the icon and closes the process; launching Yeet again while it
is running exits successfully without creating another tray instance.

The thread blocks in `GetMessageW` when idle. There are no timers, polling loops,
worker threads, or network requests. The optional test child also blocks while idle.
The tray is restored
when Explorer broadcasts `TaskbarCreated`. Graceful Windows session shutdown is
handled too. Forced termination cannot guarantee notification-icon cleanup.

## Build (Windows x64)

Install Visual Studio 2022 with **Desktop development with C++**, including the
MSVC x64 tools, a Windows SDK, and CMake 3.24 or later. In a Developer PowerShell
or terminal where CMake is available, run from the repository root:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The executable is `build\Release\yeet.exe`. Release uses the static MSVC runtime
(`/MT`); Debug uses `/MTd`. Compilation enables C++20, Unicode Win32 APIs, and
`/W4`. No third-party runtime DLLs or service downloads are required.

```powershell
.\build\Release\yeet.exe
.\build\Release\yeet.exe --help
.\build\Release\yeet.exe --version
.\build\Release\yeet.exe status
```

Add the executable's directory to PATH to use `yeet` without `.exe`. Windows'
usual PATHEXT setting resolves that suffix. PowerShell requires `./` or `.\` for
an executable in the current directory when it is not on PATH.

## CLI behavior and exit codes

Arguments select CLI mode before any tray window or instance mutex is created.
`--help` (or `-h`) and `--version` print information. `start`, `stop`, `restart`,
and `status` use the same `ServiceManager` as the tray menu. In Phase 3 they manage
a harmless Yeet test child that waits without consuming CPU. It exists only to
exercise the generic process backend; no Nginx, PHP, or database process is started.
Unknown commands and extra arguments are rejected.

* `0`: success (including stopping an already stopped child and an existing tray instance).
* `1`: runtime/output failure, duplicate start, or another service command holding the state lock.
* `2`: invalid arguments.

Windows API failures include the Win32 error number and system description.
Starting an already running service returns `1` without replacing it. Restart
stops the previous child before launching its replacement. Closing the tray or
exiting a CLI command leaves the test service running; use `yeet stop` to stop it.

Try the lifecycle in PowerShell from the project root. Piping to `Out-Host` makes
PowerShell wait for each GUI-subsystem command to complete:

```powershell
.\build\Release\yeet.exe start | Out-Host
.\build\Release\yeet.exe status | Out-Host
.\build\Release\yeet.exe restart | Out-Host
.\build\Release\yeet.exe stop | Out-Host
.\build\Release\yeet.exe stop | Out-Host
```

The first start reports a PID, status reports that PID as running, restart reports
a new PID, and the second stop reports already stopped. With no arguments, Yeet
continues to launch the notification-area UI.

Normal output goes to stdout; errors go to stderr. Console text uses Unicode;
redirected output uses UTF-8. This is a Windows GUI-subsystem executable to avoid
a flashing console when launched graphically. CLI mode attaches to the parent
console or uses inherited pipe/file handles without opening a new console.
Some interactive shells, notably `cmd.exe`, do not wait for GUI executables, so
the prompt can appear before output. For deterministic completion and exit-code
checking, use `start /wait "" yeet.exe --help` in cmd, or in PowerShell:

```powershell
$p = Start-Process .\build\Release\yeet.exe -ArgumentList '--help' -NoNewWindow -Wait -PassThru
$p.ExitCode
```

## Validation

CTest exercises the entire CLI lifecycle, exact exit codes, stdout/stderr routing,
invalid and extra arguments, simultaneous starts, state-file locking, malformed
records, stale creation times, and rejection of an unrelated executable. The
native process tests cover missing executables, early exit (including code 259),
external termination, repeated start/stop, move semantics, working directories,
quoted arguments and shell metacharacters, paths containing spaces and Unicode,
and unchanged process/thread handle counts across 40 start/stop cycles.
The CLI checks run without a desktop or Explorer and use isolated temporary
LocalAppData state. They never stop the user's normal test service. Cleanup retains
handles to test-created children, so a failed check can terminate only those children.
PowerShell is used only by the test harness, not by Yeet. Configure with
`-DBUILD_TESTING=OFF` to build only Yeet; `process_tests.exe` is a test helper, not
a required runtime dependency.
For additional hidden-window, single-instance, and clean-exit checks
on an interactive Windows desktop with Explorer running:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tests\Smoke.ps1 -Exe build\Release\yeet.exe
```

Close any existing Yeet tray instance first. The script only closes the instance
it starts. Manually check the tray's right-click menu, the Start/Status/Restart/Stop
dialogs, dismissal by clicking outside the menu, and **Exit Yeet**. Run `yeet stop`
after manual testing to stop the test service. To check real
Explorer recovery, restart Windows Explorer in Task Manager while Yeet is running
and confirm that the icon reappears and the menu still works.

## Source layout and limits

* `src/main.cpp`: Windows entry point and GUI/CLI selection.
* `src/core/Win32.h`: small move-only resource owners and Win32 error formatting.
* `src/core/ServiceManager.*`: shared test-service commands and process identity bookkeeping.
* `src/core/Process.*`: move-only native process abstraction.
* `src/core/TestService.*`: harmless private child mode within the same executable.
* `src/cli/Cli.*`: argument parsing and console/redirected output.
* `src/ui/Tray.*`: hidden window, message loop, tray lifetime, and native menu.

`src/core/Process.*` is the generic, move-only process owner. It starts a child with
`CreateProcessW`, closes the initial thread handle immediately, retains only the
process handle, and checks state only when asked. It uses the process object's
signaled state, so a completed child returning exit code 259 is correctly stopped.
`stop` requests forced termination and waits up to five seconds. If the wait fails
or times out, it retains the handle/PID for a later retry. Destruction and `reset`
close handles without killing children; move operations clear the source PID.
Callers should supply an absolute executable path and correctly quoted, raw Windows
arguments. No shell is involved, so shell metacharacters are passed as ordinary text.

`ServiceManager` persists the test child PID and creation time in
`%LOCALAPPDATA%\Yeet\test-service.state`. Every command opens that file exclusively,
holding it through the whole operation (including stop + start for restart).
Contention returns an understandable error immediately; retry after the other
command finishes. A later invocation opens the recorded PID and verifies its
creation time and executable path before any termination. Reused PIDs are safely
discarded; malformed state or a different executable is rejected. An empty state
file means stopped. State I/O errors are reported instead of silently losing identity.

Phase 4 intentionally retains responsibility for service-specific graceful
shutdown, real runtimes, process-tree supervision, and crash recovery. The generic
fallback stops only the tracked process, not descendants. The state file is local
bookkeeping rather than a security boundary against its owning user. If Yeet is
forcibly terminated between launching a child and saving its identity, the child
can be left untracked; this phase has no resident supervisor. Stop the service
before moving the executable or deleting its state. No Nginx/PHP/MySQL integration,
JSON configuration, IPC broker, domain/HTTPS management, installer, or PATH changes
are included. The 1–3 MB private-memory goal is a design target, not a forced limit.

## License

Yeet uses the [PolyForm Noncommercial License 1.0.0](LICENSE).
The license text is copied from the
[official PolyForm repository](https://github.com/polyformproject/polyform-licenses/blob/1.0.0/PolyForm-Noncommercial-1.0.0.md).

---

### Yeet

Small. Native. Fast.

```bash

yeet start

```
