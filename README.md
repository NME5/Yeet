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

**Phase 2: dependency-free CLI and shared service backend.**

Running `yeet` creates one hidden Win32 window and a notification-area icon.
Right-click the icon for **Start Services**, **Stop Services**, **Restart Services**,
**Status**, and **Exit Yeet**. Windows may initially place the icon in the notification overflow.
The current icon is the shared Windows application icon. Clicking it shows status.
Exit Yeet removes the icon and closes the process; launching Yeet again while it
is running exits successfully without creating another tray instance.

The thread blocks in `GetMessageW` when idle. There are no timers, polling loops,
worker threads, network requests, or services in this phase. The tray is restored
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
`--help` (or `-h`), `--version`, and `status` succeed. `start`, `stop`, and `restart`
call the shared backend and explicitly report that service management is not
implemented. Unknown commands and extra arguments are rejected.

* `0`: success (including placeholder status and an existing tray instance).
* `1`: runtime failure or inability to write CLI output.
* `2`: invalid arguments.
* `3`: service operation not implemented yet.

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

CTest exercises all CLI commands, exact exit codes, stdout/stderr routing,
invalid and extra arguments, and executable paths containing spaces and Unicode.
The CLI checks run without a desktop or Explorer; PowerShell is used only by the
test harness, not by Yeet. Configure with `-DBUILD_TESTING=OFF` to build only Yeet.
For additional hidden-window, single-instance, and clean-exit checks
on an interactive Windows desktop with Explorer running:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tests\Smoke.ps1 -Exe build\Release\yeet.exe
```

Close any existing Yeet tray instance first. The script only closes the instance
it starts. Manually check the tray's right-click menu, all four placeholder
dialogs, dismissal by clicking outside the menu, and **Exit Yeet**. To check real
Explorer recovery, restart Windows Explorer in Task Manager while Yeet is running
and confirm that the icon reappears and the menu still works.

## Source layout and limits

* `src/main.cpp`: Windows entry point and GUI/CLI selection.
* `src/core/Win32.h`: small move-only resource owners and Win32 error formatting.
* `src/core/ServiceManager.*`: common placeholder operations used by CLI and UI.
* `src/cli/Cli.*`: argument parsing and console/redirected output.
* `src/ui/Tray.*`: hidden window, message loop, tray lifetime, and native menu.

Phase 2 does not launch, inspect, or stop processes. There is no IPC, configuration
parser, Nginx integration, installer, or automatic PATH modification. CLI status
describes the placeholder backend; it does not query the tray process. Both entry
paths can later use a real service manager, with IPC added when persistent process
ownership is implemented. The 1–3 MB private-memory goal is a design target,
not a guaranteed or artificially forced working-set limit.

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
