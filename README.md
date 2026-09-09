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

**Phase 6: PHP integration.** Both the tray and CLI load the same `yeet.json`
and call the same service backend.
Running `yeet` without arguments launches the notification-area UI; right-click
its icon for Start, Stop, Restart, Status, and Exit. Windows may put the icon in
the overflow area. Exiting the tray leaves services running; use `yeet stop` to stop them.
Yeet blocks in its Win32 message loop when idle, with no monitoring threads or timers.

## Build and try it (Windows x64)

Install Visual Studio 2022 with Desktop development with C++, a Windows SDK,
and CMake 3.24+. From a Developer PowerShell in this repository:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_COMPILE_WARNING_AS_ERROR=ON
cmake --build build --config Release
Copy-Item yeet.json build\Release\yeet.json
ctest --test-dir build -C Release --output-on-failure
.\build\Release\yeet.exe --help | Out-Host
.\build\Release\yeet.exe
```

The executable is `build\Release\yeet.exe`. C++20, Unicode Win32 APIs, and
MSVC /W4 are enabled. Release uses /MT, so Yeet needs no separate MSVC runtime DLLs.

Nginx is **not downloaded or bundled**. Manually place a complete Windows Nginx
distribution (1.19.5 or newer, for the `-e` option) beside the executable:

```text
build/Release/
├── yeet.exe
├── yeet.json
└── bin/nginx/
    ├── nginx.exe
    ├── conf/nginx.conf
    ├── logs/
    └── ...other distribution files...
```

Use a writable directory; administrator privileges are not required. The default
configuration path is derived from `GetModuleFileNameW`, never the caller's current directory.
Moving the application requires moving its runtime with it, after stopping Nginx.

Keep your own configuration, or manually copy
[resources/nginx.conf.example](resources/nginx.conf.example) to the runtime's
`conf/nginx.conf` for the PHP development site at http://127.0.0.1:8080/.
Yeet never overwrites your config. Remove/comment any active `pid` directive:
Yeet supplies its own reserved `logs/yeet-nginx.pid` through `-g`.
The example already follows this convention.

```powershell
.\build\Release\yeet.exe start nginx | Out-Host
.\build\Release\yeet.exe status | Out-Host
.\build\Release\yeet.exe restart | Out-Host
.\build\Release\yeet.exe stop nginx | Out-Host
```

The optional `nginx` or `php` suffix is accepted for all four service commands.
`--help` / `-h` and `--version` are also supported. Unknown commands/services
return exit code 2; runtime failures and duplicate starts return 1; success and
stopping an already stopped service return 0. Missing Nginx produces a setup
error on start; status reports stopped/not installed.

Normal output goes to stdout, errors to stderr. Redirected output is UTF-8.
Yeet is a GUI-subsystem executable to avoid console flashes. Piping to Out-Host
makes PowerShell wait for output; to inspect its exit code reliably:

```powershell
$p = Start-Process .\build\Release\yeet.exe -ArgumentList 'status' -NoNewWindow -Wait -PassThru
$p.ExitCode
```

In cmd.exe use `start /wait "" yeet.exe status`. You can add the executable's
directory to PATH yourself; Yeet does not change PATH.

## Configuration

Copy the repository's [yeet.json](yeet.json) beside your built executable once.
Subsequent builds do not overwrite it. A missing or unreadable config produces an
error; Yeet never generates one at runtime. Help and version work without a config.
The CLI returns 1 for configuration failures; tray startup shows a native error
dialog and exits after dismissal.

```json
{
  "services": [
    {
      "name": "nginx",
      "executable": "bin/nginx/nginx.exe",
      "workingDirectory": "bin/nginx",
      "arguments": ""
    },
    {
      "name": "php",
      "executable": "bin/php/php-cgi.exe",
      "workingDirectory": "bin/php",
      "arguments": "-b 127.0.0.1:9000"
    }
  ]
}
```

`name`, `executable`, and `workingDirectory` are required nonempty strings.
`arguments` defaults to empty, which is valid for Nginx. PHP requires
`-b 127.0.0.1:<port>` with a port from 1 through 65535. Names must be unique.
Only `nginx` and `php` are supported; either or both may be configured.
Other names are rejected, not ignored.
The Nginx backend reserves lifecycle, prefix, configuration, and PID options;
Nginx `arguments` accepts only an empty string or `-q` (quiet config checks).
This prevents configured control options from targeting another instance.

`ConfigLoader` centrally resolves relative executable and working-directory paths
against the directory containing `yeet.json` (the executable directory in normal
use), using `std::filesystem::path`. Fully absolute drive and UNC paths are also
accepted. Ambiguous drive-relative paths such as `C:nginx.exe` and root-relative
paths such as `\nginx.exe` are rejected. Paths are JSON strings: use forward
slashes or escape backslashes. Executable existence is checked at start, so status
and an already-stopped stop remain useful before Nginx is installed.

An internal, schema-directed JSON parser adds no dependencies. It accepts UTF-8
with an optional BOM, JSON escapes and Unicode surrogate pairs. It rejects wrong
types, unknown or repeated fields, trailing content/commas, malformed encoding,
unpaired surrogates, NUL values, and files exceeding 1 MiB. Parse errors include
line and column. Its fixed schema needs no recursive JSON traversal.

Configuration contains data only, never process handles. It is read once per CLI
command or tray startup, with no watchers or automatic reload. Stop the service
before changing its paths; restart the tray after editing the config. Changing
paths while Nginx runs can leave its old runtime outside the active configuration.

## PHP and the development site

Place a complete local Windows PHP distribution containing `php-cgi.exe` and
its required DLLs in `build/Release/bin/php`. Nothing is downloaded or installed
automatically. Existing Nginx-only configurations still work; add the PHP entry
above to enable the stack. Preserve your existing configuration when upgrading.

The default site layout is:

```text
<yeet-directory>/
  yeet.exe
  yeet.json
  www/index.php
  bin/nginx/conf/nginx.conf
  bin/php/php-cgi.exe
  bin/php/php.ini          (optional)
```

Copy the repository's `www/index.php` into this web root if no user file exists.
Manually install `resources/nginx.conf.example` as the runtime's `conf/nginx.conf`
only if you want to replace that configuration. It uses `root ../../www`, relative
to the default Nginx working directory, and sends PHP requests to
`127.0.0.1:9000` using FastCGI. It includes the distribution's `fastcgi_params`,
sets SCRIPT_FILENAME from the absolute `$realpath_root` and supplies REDIRECT_STATUS,
and rejects missing scripts. The absolute root follows the
[Nginx variable definition](https://nginx.org/en/docs/http/ngx_http_core_module.html#variables).
Adjust the root if you configure a different Nginx directory layout. Match fastcgi_pass
to the PHP port in `yeet.json` if you change it. No dynamic port selection occurs.

```powershell
.\build\Release\yeet.exe start | Out-Host
.\build\Release\yeet.exe status | Out-Host
# Open http://127.0.0.1:8080/index.php -- expected: Yeet PHP is working
.\build\Release\yeet.exe restart | Out-Host
.\build\Release\yeet.exe stop | Out-Host
.\build\Release\yeet.exe start php | Out-Host
.\build\Release\yeet.exe stop php | Out-Host
```

The service list explicitly starts PHP before Nginx and stops Nginx before PHP,
regardless of JSON order. Restart stops the whole stack before starting it again.
If startup fails, the error and earlier results are returned; already-running
services are left running. If shutdown fails, later services are left running so
PHP is not removed from under a draining Nginx. Individual commands intentionally
affect only their named configured service. A session-wide named mutex serializes
complete commands; per-runtime state files additionally protect process identities.

PHP uses CreateProcessW without a shell or console, in its configured working
directory. The backend explicitly passes `-c <workingDirectory>/php.ini` when
that file exists, or `-n` for defaults when absent. It enables error logging to
the absolute `logs/yeet-php-error.log` path. The optional
`resources/php.ini.example` provides a few development settings. PHP's inherited
environment otherwise remains intact, including any extra ini-scan settings;
Yeet does not change global environment variables. These switches follow the
[official PHP command-line documentation](https://www.php.net/manual/en/features.commandline.options.php).

Startup observes the process for 1.5 seconds and checks one TCP ownership snapshot
for the configured loopback listener. It never accepts another process's listener
as PHP readiness. Failure stops only the just-launched child. This bounded check
can reject a very slow initialization; it is not an HTTP application-health test.
PHP stop uses the generic owned-process termination with a five-second wait; it
does not drain requests, so use stack shutdown to drain Nginx first.
`logs/yeet-php.state` stores the PID and creation time. Every later command checks
those values and the executable path before acting. A dead PHP process or reused
PID is reported stopped and its stale record cleared without touching the new owner.

If a page returns 502, run `yeet status`, check the FastCGI port on both sides,
and inspect Nginx's error log and PHP's log. Missing DLLs, early exits, inaccessible
ini files, invalid arguments and occupied endpoints produce failures rather than
a successful startup message. Some PHP configuration warnings are nonfatal and
appear in PHP's log. Service status reports processes, not page health. PHP's own
request-limit/environment behavior still applies; there is no automatic respawn.

## Nginx lifecycle details

Startup runs `nginx -t` first (five-second timeout), removes only the empty PID
artifact that this check can create, launches the master with CreateProcessW,
and observes it for three seconds to detect early failures such as an occupied
port. Every invocation uses the runtime directory as its working directory,
`-p ./`, `-c conf/nginx.conf`, and the reserved PID directive.
Errors identify `logs/yeet-nginx-error.log` and any configured error_log.
The startup check is not an HTTP readiness or ongoing worker-health probe.

Windows Nginx uses a master and workers. Stop validates the recorded master's
PID, creation time, executable path, and reserved PID file before invoking
`nginx -s quit`. It then waits up to ten seconds for the master to drain workers
and exit. Restart completes that shutdown before starting again.
A shutdown timeout retains the identity for later status/stop attempts.
Yeet does not force-kill the master or kill processes by name, because killing
only a master could strand workers. Only a timed-out short-lived configuration
or control child may be terminated through its exact owned handle.

Status checks the recorded master on demand. It reports running, stopping,
stopped, or an identity/abnormal-exit error; it does not enumerate unrelated
Nginx installations. The reserved PID file prevents the normal control command
from targeting a manually launched stock instance using `logs/nginx.pid`.

The small `logs/yeet-nginx.state` record stores PID and creation time.
An exclusive file handle serializes CLI/tray commands, including both halves
of restart. A concurrent command fails promptly and can be retried.
Unexpected master exit, PID reuse, malformed state, or an unverified PID file
fails conservatively and retains recovery information. Inspect the logs and
confirm that this runtime's master and workers have all stopped before manually
removing stale `yeet-nginx.state` and `yeet-nginx.pid` files. Never remove live
service bookkeeping. This is local coordination, not a security boundary.

The design follows the official [Nginx Windows documentation](https://nginx.org/en/docs/windows.html),
[command-line options](https://nginx.org/en/docs/switches.html), and
[Windows master/worker implementation](https://github.com/nginx/nginx/blob/master/src/os/win32/ngx_process_cycle.c).
Configuration-test PID handling follows [Nginx's cycle implementation](https://github.com/nginx/nginx/blob/master/src/core/ngx_cycle.c).

## Validation

CTest includes:

* `cli_smoke`: help/version, optional service names, exit codes and output
  streams, missing/invalid executables, state locking, malformed state, and
  reserved PID protection. It uses an isolated directory with spaces and Unicode
  and deliberately launches from a different working directory.
  It also checks missing/malformed configuration, required fields and types,
  duplicate names, UTF-8 and escapes, file-size limits, and configured paths.
* `process_lifecycle`: native launch/wait/termination, early exits including
  exit code 259, move semantics, quoting, working directories, and handle counts
  across 40 start/stop cycles.
* `nginx_runtime`: uses a real local binary in an isolated copy to test start,
  status, HTTP response, duplicate start, restart, graceful stop, invalid config,
  occupied port, and a different working directory. **Skipped with code 77 when
  the binary is absent.** It downloads nothing and preserves files on failure
  for recovery and diagnosis.
* `php_nginx_stack`: uses local PHP and Nginx copies with the fixed sample ports
  9000/8080. It checks startup/shutdown ordering, PHP output through HTTP, local
  ini discovery, individual commands, restart, a stopped backend's HTTP 502,
  occupied PHP port, partial startup and unexpected PHP exit. It skips when
  either runtime is missing and preserves failed test artifacts for recovery.

No Nginx binary is tracked or downloaded by Yeet. The Phase 5 verification used
an existing local Windows Nginx binary and passed startup, HTTP, status, duplicate
start, restart, graceful stop, invalid-config and occupied-port checks. On this
build, an exclusively occupied port is rejected by `nginx -t` itself.
PowerShell is used only by tests. `-DBUILD_TESTING=OFF` builds only Yeet.

For additional hidden-window, single-instance, icon cleanup, and idle checks
on an interactive desktop with Explorer running:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tests\Smoke.ps1 -Exe build\Release\yeet.exe
```

Close an existing tray instance first. Manually exercise the tray menu against
your installed runtime and confirm CLI status reflects those actions. Explorer
restart recovery can be checked manually by restarting Explorer in Task Manager.

## Source layout and limits

* `src/core/ServiceManager.*`: shared named/stack commands and explicit service ordering.
* `src/core/ServiceRuntime.*`: per-service state locking and persistent process identity.
* `src/core/PhpService.*`: PHP launch options and on-demand listener ownership check.
* `src/core/NginxService.*`: Nginx arguments, config validation, startup
  observation, PID-file validation, and graceful shutdown.
* `src/core/Process.*`: generic move-only native process abstraction and bounded
  waits; no Nginx-specific knowledge.
* `src/core/Win32.h`: RAII handles and Windows error formatting.
* `src/core/Config.*`: plain config models, strict parser, validation and path resolution.
* `yeet.json`: example application configuration, copied manually beside the executable.
* `src/cli/Cli.*`: dependency-free argument parsing and output.
* `src/ui/Tray.*` and `src/main.cpp`: existing native UI and mode selection.
* `resources/nginx.conf.example`: optional minimal development configuration.

The Phase 3 test service is replaced by Nginx. Stop any old Phase 3 test child
using the old build before upgrading. No migration or runtime adoption is attempted.

There is no resident supervisor, process-tree recovery, or guaranteed crash
atomicity between launching a child and saving its identity. A crash or storage
failure in that interval can require manual recovery. Tray commands run
synchronously and can block the UI for their bounded startup/shutdown waits.
Future phases can add stronger recovery and readiness checks. MySQL,
runtime switching, domains, hosts edits, HTTPS, installers,
IPC, and automatic downloads remain outside this phase.

## License

Yeet uses the [PolyForm Noncommercial License 1.0.0](LICENSE).
