<p align="center">
  <img src="resources/yeet-banner.png" alt="Yeet, a local web stack for Windows" width="100%">
</p>

<p align="center">
  A lightweight native Windows app and CLI for running Nginx, PHP, MySQL,
  MariaDB, and PostgreSQL.
</p>

<p align="center">
  <a href="https://github.com/NME5/Yeet/releases/download/v1.0.0/Yeet-Setup-v1.0.0-x64.exe">Download</a> ·
  <a href="#quick-start">Quick start</a> ·
  <a href="docs/GETTING_STARTED.md">Setup guide</a> ·
  <a href="https://github.com/NME5/Yeet/issues">Issues</a>
</p>

## Quick start

1. Download and run [Yeet Setup for Windows x64](https://github.com/NME5/Yeet/releases/download/v1.0.0/Yeet-Setup-v1.0.0-x64.exe). Choose an install folder in the wizard. The default is `C:\Yeet`.
2. The one-file offline setup includes Nginx, PHP, and MySQL. You can select phpMyAdmin as an optional component.
3. Open a new CMD or PowerShell window. Run `yeet` with no arguments to open the dashboard and tray app.

From any folder in a new CMD or PowerShell window, use the CLI:

```powershell
yeet status
yeet start nginx
yeet start php
yeet start mysql
```

See the [setup guide](docs/GETTING_STARTED.md) for runtime layout, Nginx, phpMyAdmin, and database initialization.

## What Yeet does

- Manage local services from a native dashboard, the Windows tray, or the CLI.
- Switch between installed runtime versions.
- Create local Nginx sites from folders in `www`.
- Install phpMyAdmin as an optional setup component.
- Add local project domains to the Windows hosts file with an elevated helper.

## Build from source

Use Windows x64, Visual Studio 2022 with Desktop development with C++, the Windows SDK, and CMake 3.24 or newer:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

To include the local `bin` runtimes in the installer package, configure with `-DYEET_PACKAGE_RUNTIMES=ON` before building. See the setup guide for the packaging command.

To build the standalone setup from a package folder or ZIP, run [packaging/build-installer.ps1](packaging/build-installer.ps1) after configuring Yeet with MSVC. The script adds the bundled phpMyAdmin component, embeds the offline package in the native wizard, and writes one installer under `build/installer`.

## Contributing

Bug reports and feature requests are welcome in [GitHub Issues](https://github.com/NME5/Yeet/issues). See [LICENSE](LICENSE) for the PolyForm Noncommercial License 1.0.0.
