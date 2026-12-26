<p align="center">
  <img src="resources/yeet-mark.png" alt="Yeet slingshot logo" width="88">
</p>

<h1 align="center">Yeet</h1>

<p align="center"><strong>Your local web stack, in one place.</strong></p>

<p align="center">
  A lightweight native Windows app and CLI for running Nginx, PHP, MySQL,
  MariaDB, and PostgreSQL.
</p>

<p align="center">
  <a href="https://github.com/NME5/Yeet/releases">Download</a> ·
  <a href="#quick-start">Quick start</a> ·
  <a href="docs/GETTING_STARTED.md">Setup guide</a> ·
  <a href="https://github.com/NME5/Yeet/issues">Issues</a>
</p>

## Quick start

1. Run `yeet-setup.exe` and choose an install folder. The default is `C:\Yeet`.
2. Add your Windows runtime distributions under `bin`. Yeet does not download server runtimes.
3. Launch Yeet with no arguments to open the dashboard and tray app.

From PowerShell in the Yeet folder, you can also use the CLI:

```powershell
.\yeet.exe status
.\yeet.exe start nginx
.\yeet.exe start php
.\yeet.exe start mysql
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

## Contributing

Bug reports and feature requests are welcome in [GitHub Issues](https://github.com/NME5/Yeet/issues). See [LICENSE](LICENSE) for the PolyForm Noncommercial License 1.0.0.
