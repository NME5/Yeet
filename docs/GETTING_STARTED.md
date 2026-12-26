# Yeet setup guide

Yeet is a native Windows dashboard, tray app, and CLI for local web development services. It manages local runtime folders; it does not download Nginx, PHP, or database servers. Database files need one-time initialization before a database can start.

## Install and launch

Download [Yeet Setup for Windows x64](https://github.com/NME5/Yeet/releases/download/v1.0.0/Yeet-Setup-v1.0.0-x64-offline.exe) and run it. It contains Nginx, PHP, MySQL, and optional phpMyAdmin, and opens the Yeet wizard after unpacking locally. Click Next and choose the install folder or use the default on the Windows drive (for example, `C:\Yeet`).

The installer adds the Yeet folder to your user PATH and creates a Desktop shortcut by default. Both options can be unchecked on the component page. Open a new CMD or PowerShell window for the PATH change to take effect. The uninstaller removes the Yeet PATH entry and Desktop shortcut.

Run yeet with no arguments to open the dashboard. From any folder, use the CLI:

```powershell
yeet --help
yeet status
yeet start
yeet stop nginx
yeet restart mysql
```

A service name is optional for `start`, `stop`, and `restart`; without one, the command acts on configured services. Run the tray app when you want its crash cleanup behavior for managed process trees.

## Add runtimes

Place complete Windows runtime distributions under `bin`. Yeet recognizes flat installs and version folders. A typical layout is:

```text
Yeet/
  yeet.exe
  yeet.ini
  bin/
    nginx/1.27.4/nginx.exe
    php/8.3.15/php-cgi.exe
    mysql/9.7.4.1/bin/mysqld.exe
    mariadb/11.4/bin/mariadbd.exe
    postgresql/17/bin/postgres.exe
  config/templates/site.conf.tpl
  www/
  data/
  logs/
```

Use complete Windows runtime distributions, including their required configuration files and DLLs. Version folder names are labels. Yeet sorts version folders naturally, so `8.10` follows `8.9`. The `default` setting chooses a flat runtime when present; otherwise it selects the naturally latest version folder.

## Nginx and projects

Put each project in an immediate subfolder of `www`. If the project contains `public`, Yeet uses it as the document root. The default local address is `http://localhost:8080`; a project named `demo` is also available at `http://demo.test:8080` after its hosts entry is added.

Start with [the example Nginx configuration](../resources/nginx.conf.example). Copy it to the selected Nginx runtime's `conf\nginx.conf`, replace `@YEET_WEB_ROOT@` and `@YEET_CONFIG_ROOT@` with absolute Yeet paths, and keep the generated-site include. Use forward slashes in Nginx paths. Keep the HTTP `listen` port in sync with `ports.http` in `yeet.ini`. A normal Nginx distribution also needs files such as `conf\fastcgi_params`.

Yeet writes generated site files to `config\generated\sites`. In the dashboard's Sites page, select a project and choose Open in browser. Use the Hosts tool to add Yeet domains to the Windows hosts file; that helper requests administrator permission only when needed.

## phpMyAdmin

phpMyAdmin is an optional setup component. The installer places version 5.2.3 in `www\phpmyadmin` and creates cookie-auth configuration. After Nginx is configured to serve Yeet's `www` folder and Nginx, PHP, and MySQL are running, open `http://localhost:8080/phpmyadmin`.

Sign in with a MySQL account you created. Yeet does not create database users or passwords. The generated phpMyAdmin configuration reads the MySQL port from `yeet.ini`; if you change that port later, update `www\phpmyadmin\config.inc.php` as well.

## Initialize MySQL

Yeet does not initialize database files automatically. Unpack MySQL under `bin\mysql\<version>` and run this once from the Yeet folder. Update the version if your folder name differs:

```powershell
$version = '9.7.4.1'
$root = (Get-Location).Path
New-Item -ItemType Directory -Force ".\data\mysql\$version" | Out-Null
& ".\bin\mysql\$version\bin\mysqld.exe" `
  "--basedir=$root\bin\mysql\$version" `
  --initialize-insecure `
  "--datadir=$root\data\mysql\$version" `
  --console
```

This creates the local `root` account without a password. Set a password for `root` or create a separate application account before using it. Yeet binds local database services to loopback. MariaDB and PostgreSQL also require manual initialization with their own tools.

## Configuration

Yeet reads `yeet.ini` beside `yeet.exe`. It stores service ports, the local domain suffix, selected runtime versions, and tray auto-start settings. A typical file looks like this:

```ini
[app]
tld=test
auto_start=0

[ports]
http=8080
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

Put a local `php.ini` in the selected PHP runtime folder to configure PHP. PHP FastCGI listens on `127.0.0.1` at the configured `fastcgi` port.

## Build and package

Build with Windows x64, Visual Studio 2022 with Desktop development with C++, the Windows SDK, and CMake 3.24 or newer. From a Developer PowerShell:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

To copy local runtimes from `bin` into the installer package:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DYEET_PACKAGE_RUNTIMES=ON
cmake --build build --config Release
cmake --install build --config Release --prefix build\package
```

For a single-file installer, install Inno Setup 7 and run packaging/build-installer.ps1 from the repository root with -PackagePath build\package. If that folder is absent, the script uses the matching build/Yeet-v<version>-windows-x64.zip. It creates build/installer/Yeet-Setup-v<version>-x64.exe and launches the existing Yeet install wizard; the custom Yeet uninstaller remains the only uninstall entry. The build and installer do not download runtimes.
