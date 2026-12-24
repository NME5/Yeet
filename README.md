# Yeet

Yeet is a small native Windows tool for running local web development services. It uses a Win32 notification-area app and a CLI built from the same C++ service backend. Yeet does not download or install Nginx, PHP, or databases.

## Current features

- Native Win32 dashboard with Overview, Services, Sites, Databases, and Settings pages. Dashboard service actions run asynchronously and show a busy state while active; the tray remains available for quick access, single-instance launch, and Explorer restart recovery.
- CLI commands: `--help`, `--version`, `start`, `stop`, `restart`, and `status`. Running `yeet.exe` with no arguments opens Services and adds a tray icon.
- Native process launch with explicit working directories, Job Objects, suspended assignment before resume, optional child environment overrides, and per-service stdout/stderr logs.
- Asynchronous process exit notifications from registered thread-pool waits; the tray remains idle without polling.
- Nginx validation before start and reload, graceful `nginx -s quit`, PID and process-creation identity checks, and PHP FastCGI listener checks.
- IPv4 and IPv6 loopback port checks using Winsock with `SO_EXCLUSIVEADDRUSE`; conflicts include the owning PID and executable when Windows exposes them.
- Recursive `www` directory watcher with a 350 ms debounce. Project folders become Nginx site blocks, with `public/` chosen as the document root when present.
- Atomic Nginx site-file writes and a separate elevated helper for the Yeet-owned block in the Windows `hosts` file. Yeet itself and local service processes do not need administrator rights.
- Runtime discovery and version switching for Nginx, PHP, MySQL, MariaDB, and PostgreSQL.
- INI settings for versions, ports, local domain suffix, and tray auto-start.
- Manual first-run database initialization messages. Database shutdown uses `mysqladmin shutdown` or `pg_ctl stop -m fast`; Yeet does not force-kill a database after a failed graceful stop.
- Native Win32 installer wizard with a selectable Yeet folder. It preserves an existing `yeet.ini`, projects, and database data when updating an existing Yeet folder.

## Build

Use Visual Studio 2022 with Desktop development with C++, the Windows SDK, and CMake 3.24 or newer. From a Developer PowerShell:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_COMPILE_WARNING_AS_ERROR=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Release uses C++20, Unicode Win32 APIs, `/MT`, `/O2`, `/GL`, and `/LTCG`. The build produces `build\Release\yeet.exe`, `build\Release\yeet-hosts-helper.exe`, and `build\Release\yeet-setup.exe`. The helper requests UAC only when the tray's Hosts tool is used.

To create an install package, run `cmake --install build --config Release --prefix build\package`. Keep the full package folder together and run `yeet-setup.exe`. The wizard defaults to `%USERPROFILE%\Yeet` and lets you browse to another folder. It installs the Yeet executables and templates. To include local runtimes from `bin/`, configure with `-DYEET_PACKAGE_RUNTIMES=ON`; otherwise they can be added later. Setup does not download runtimes. The selected folder becomes the Yeet root containing `bin`, `config`, `www`, `data`, and `logs`.

The dashboard uses Direct2D and DirectWrite. It follows the Windows app theme and uses a solid sidebar when the Windows backdrop is unavailable.

## Try the app

The build copies a default `yeet.ini` and site template beside the executable. If local runtime folders exist under the project `bin/`, the build stages them beside the executable too. Run Yeet with no arguments to open the dashboard; closing its window hides it to the tray. You can also use the tray menu or CLI:

```powershell
.\build\Release\yeet.exe --help
.\build\Release\yeet.exe status
.\build\Release\yeet.exe start
.\build\Release\yeet.exe stop nginx
.\build\Release\yeet.exe
```

Select a service to inspect its port, version and process ID. Right-click a row or use its (…) menu to start, stop, restart or switch versions. Start all skips running services. The inspector hides automatically in smaller windows. In Sites, select a project and use Open in browser. Local domains need the hosts entries described below.

Use Ctrl+F to search the current list, Esc to clear it, the arrow keys to select a row and Enter to open the selected site or service menu. F5 refreshes service status. Alt+Left and Alt+Right navigate history.

To try real services, put complete Windows distributions in the layout below. A single flat runtime is supported too, such as `bin\nginx\nginx.exe` or `bin\php\php-cgi.exe`.

```text
Yeet/
  yeet.exe
  yeet.ini
  bin/
    nginx/1.27.4/nginx.exe
    php/8.3.15/php-cgi.exe
    mysql/8.4.3/bin/mysqld.exe
    mariadb/11.4/bin/mariadbd.exe
    postgresql/17/bin/postgres.exe
  config/templates/site.conf.tpl
  www/
  data/
  logs/
```

The version directory names are labels chosen by you. Version folders are sorted numerically, so `8.10` follows `8.9`. Use the tray's PHP Version, Database, or Nginx Version menu to switch the selected runtime. The switch stops the old service, tries the requested version, and restores the previous version if startup fails.

## Configuration and Nginx

Yeet reads `yeet.ini` next to `yeet.exe` and creates defaults if it is absent. A typical file is:

```ini
[app]
tld=test
auto_start=0

[ports]
http=8080
https=443
fastcgi=9000
mysql=3306
mariadb=3307
postgresql=5432

[versions]
nginx=default
php=default
mysql=default
mariadb=default
postgresql=default
```

`default` selects a flat installation. If no flat executable exists, Yeet selects the naturally latest version folder and records it in the INI file. A service is available when a matching executable is found under `bin/`.

For Nginx, copy [resources/nginx.conf.example](resources/nginx.conf.example) to the selected runtime's `conf\nginx.conf`. Replace `@YEET_WEB_ROOT@` with the absolute `www` directory and `@YEET_CONFIG_ROOT@` with the absolute project `config` directory, using forward slashes in both paths. Keep the generated-site include and make `ports.http` match its HTTP `listen` directive; Yeet checks that port before starting Nginx. Nginx distributions also need their normal files such as `conf\fastcgi_params`.

For PHP, install a complete PHP distribution with `php-cgi.exe` and its required DLLs. Yeet binds PHP FastCGI to `127.0.0.1` at the configured `fastcgi` port and uses a local `php.ini` if one exists. It does not discover a global PHP configuration.

Each immediate, visible project directory under `www` is mapped to `http://<folder>.test:8080/` by default. Change `tld` or `http` in `yeet.ini` to use another suffix or port. The tray's Tools menu can rescan the runtime registry and site folders. Quick Sites opens a detected project in the default browser.

Generated files are written to `config\generated\sites\`. Hosts updates are manual from Tools and ask for elevation. The helper validates domains, replaces only a whole-line `# >>> YEET START` / `# <<< YEET END` block, writes through an atomic replacement, then attempts to flush the DNS resolver cache. If the marker block is malformed, it stops without changing the file.

## Databases and logs

Database files are kept under `data\mysql\<version>`, `data\mariadb\<version>`, and `data\postgresql\<version>`. Yeet will not initialize them automatically. Unpack a MySQL Windows ZIP distribution to `bin\mysql\<version>\` so `bin\mysql\<version>\bin\mysqld.exe` exists. Yeet binds it to `127.0.0.1` and keeps its data separate from the runtime files.

For the MySQL 9.7.4.1 ZIP, initialize its data directory once from the Yeet root (adjust the version if needed):

```powershell
New-Item -ItemType Directory -Force .\data\mysql | Out-Null
& .\bin\mysql\9.7.4.1\bin\mysqld.exe `
  --basedir="$((Get-Location).Path)\bin\mysql\9.7.4.1" `
  --initialize-insecure `
  --datadir="$((Get-Location).Path)\data\mysql\9.7.4.1" `
  --console
```

Then run `yeet start mysql`, connect with `bin\mysql\9.7.4.1\bin\mysql.exe --protocol=TCP --host=127.0.0.1 --port=3306 -u root`, and stop it with `yeet stop mysql`. The initialization command creates the local `root` account without a password; password management is not yet part of Yeet's database integration. MySQL 9.7 requires the Microsoft Visual C++ 2019 Redistributable on Windows.

Yeet starts MySQL with `--no-monitor` so the process it tracks is the server process. This disables MySQL's SQL `RESTART` behavior, which otherwise forks a separate monitor and server process on Windows.

The bundled PHP Windows build exposes `mysqli` and `PDO_MYSQL` through `mysqlnd`, so it does not need a separate MySQL client library. The MySQL native driver supports the default MySQL 8+ `caching_sha2_password` authentication plugin; this compatibility should still be checked against the exact PHP and MySQL binaries you install.

MariaDB and PostgreSQL use the same versioned runtime discovery. Their initialization tools remain manual. The database service runs as the current Windows user, not as Administrator.

Yeet writes its small rotating app log to `logs\yeet.log`. Child output is directed to `logs\yeet-<service>-stdout.log` and `logs\yeet-<service>-stderr.log` under each runtime's working directory. PHP's own error log is `bin\php\<version>\logs\yeet-php-error.log`.

## Process and privilege behavior

Long-lived tray mode owns a named Job Object with `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`. Its services are assigned while suspended, before their initial thread resumes, so killing the tray process also terminates its managed process trees. Normal tray exit first requests graceful service shutdown. If a database refuses graceful shutdown, Yeet disables kill-on-close for that database job and leaves it running to protect its data files.

CLI commands are short-lived and must leave services running after the command exits. Their Job Objects therefore do not use kill-on-close unless a tray instance already owns that named job. A process started only by CLI can outlive a forced exit of that CLI process; run the tray app when you need Yeet's crash cleanup guarantee.

Hosts editing is isolated in `yeet-hosts-helper.exe`, which has a require-administrator manifest. Nginx, PHP, database processes, the tray, and normal CLI commands run with the user's standard permissions.


## Future ideas

These are possible follow-up features, not current behavior. Yeet will keep `www/` as its shared project directory; project-local configuration would be optional.

- Optional per-project `yeet.json` settings for a document root such as `public/`, a PHP version, or a local hostname. Projects without this file would continue using the current `www/` defaults.
- A guided database setup flow for initializing a selected database, setting credentials, and showing the connection details an app needs.
- Optional runtime download and update support, with the user choosing which versions and database services to install.
- Local HTTPS setup for generated project hostnames.
## Verification and limits

CTest covers the CLI, default INI handling, runtime scanning, numeric version selection, port conflicts, process identity and handle ownership, restricted stdout/stderr inheritance, kill-on-job-close behavior, and real Nginx/PHP integration when those local distributions are installed. The real-runtime tests report `SKIP` when the binaries are absent; they do not download dependencies.

For an installed local stack, use this short manual check:

1. Run Yeet without arguments and confirm the tray menu appears. Restart Windows Explorer and confirm the icon returns.
2. Start, inspect status, restart, and stop the stack. Repeat with a single service command.
3. Occupy PHP's configured FastCGI port, then start PHP and confirm Yeet reports the blocking PID when Windows exposes it.
4. Add a project folder under `www`, wait for the generated site block, then open it from Quick Sites. Check that a `public/` folder is selected when present.
5. Install two PHP versions, switch between them from PHP Version, and verify that Nginx reloads.
6. With a disposable test service running, force-terminate tray mode and verify its Job Object removes the child process tree. Do not use a database with important data for this crash test; a forced crash cleanup can interrupt database writes.

Service start and stop commands perform bounded config checks and readiness waits, so a menu action can pause briefly while a runtime starts or shuts down. There is no automatic runtime installer, HTTPS certificate setup, or database initializer. If multiple database families are installed, `start` starts all detected services; use an individual service command when you want to start only one.
