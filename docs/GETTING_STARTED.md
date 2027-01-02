# Yeet setup guide

Yeet is a native Windows dashboard, tray app, and CLI for local web development services. It manages local runtime folders; it does not download Nginx, PHP, or database servers. Database files need one-time initialization before a database can start.

## Install and launch

Download [Yeet Setup for Windows x64](https://github.com/NME5/Yeet/releases/download/v1.1.0/Yeet-Setup-v1.1.0-x64.exe) and run it. The one-file offline setup contains Nginx, PHP, MySQL, and optional phpMyAdmin. Choose an install folder or use the default `C:\Yeet`.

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

Put a project in an immediate subfolder of www. If it has a public directory, Yeet serves files from that directory. Open Sites in the dashboard to see the project address. For example, www\demo opens at http://demo.test:8080 once you add the host entry through the tray menu **Tools → Update .test Hosts (Administrator)**.

Use http://localhost:8080 for the Yeet landing page and localhost tools. Open project folders through their own hostnames. URLs such as http://localhost:8080/demo/ return 404, so they cannot serve the same project's non-public files through a different root.

Yeet renders its managed Nginx configuration on start and reload. If you already have a custom nginx.conf, keep its listen ports and FastCGI target in sync manually. The stock Nginx distribution includes conf\fastcgi_params and conf\mime.types, which Yeet uses.

### Project settings

Nginx does not read Apache .htaccess files. For a Yeet-managed site, dotfiles, .lock files, common archives and backups, and folders named config, private, vendor, node_modules or ending in (REFERENCE) are blocked. PHP execution is also blocked in upload, uploads, cache and songs folders. Static files in those upload folders are still reachable. Move sensitive content outside the document root or list the directory in private_dirs if you want to block all of its contents.

To customize a project, create yeet-site.ini in the project root, next to public if present:

'
$replacement += @'

```ini
[site]
private_dirs=config,private,node_modules,vendor,pentanova (REFERENCE)
no_php_dirs=storage
front_controller=1
cross_origin_isolation=0
```

private_dirs replaces the default list of directory names. no_php_dirs adds to the default PHP execution blocks. Both settings match folder names within the site's document root. Set front_controller=1 to send clean URLs to index.php. Set cross_origin_isolation=1 for COOP/COEP when a project needs SharedArrayBuffer and its subresources support cross-origin isolation.

## phpMyAdmin

Choose phpMyAdmin in the installer to add it under www\phpmyadmin. Open it from **Sites**, **Databases → Open phpMyAdmin**, or http://localhost:8080/phpmyadmin/. Use the HTTP port shown in Settings if you changed it. Start Nginx, PHP, and MySQL first. The built-in route stays available when you add another project.

A fresh local MySQL instance uses root with a blank password, and the setup-managed phpMyAdmin config signs in automatically. That configuration reads the MySQL port from yeet.ini. If you change the root password or use your own phpMyAdmin config, update its login settings.

## MySQL first start

Yeet initializes MySQL automatically the first time you start it, provided its data folder is new or empty. It creates the system tables under `data\mysql\<version>` and then starts the server. You can use the dashboard or run `yeet start mysql`.

The first-run initializer uses MySQL's `--initialize-insecure` option. Yeet binds MySQL to `127.0.0.1`. Set a root password or create an application account before making the database available beyond your local machine.

Yeet will not initialize a non-empty incomplete data folder because that could overwrite or conflict with existing data. Back up and review that folder before you retry. MariaDB and PostgreSQL still need their own one-time initialization tools.

## Configuration

Yeet reads `yeet.ini` beside `yeet.exe`. Use **Settings** in the dashboard to edit the Nginx HTTP, PHP FastCGI, and MySQL ports. Stop the affected Yeet services, save, and start them again. Yeet checks changed ports for conflicts before saving. Projects and phpMyAdmin use the new HTTP port, and database clients should use the new MySQL port.

A typical yeet.ini looks like this:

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

[web]
max_body_mb=64
fastcgi_read_timeout=180
php_workers=2
access_log=0

[versions]
nginx=default
php=default
mysql=default
mariadb=default
postgresql=default
```

Put a local `php.ini` in the selected PHP runtime folder to configure PHP. The request body limit includes multipart overhead. FastCGI read timeout is the maximum gap between reads from PHP, so PHP can still enforce a shorter script time limit. When enabled, the Nginx access log goes to logs\nginx-access.log. The dashboard and tray rotate it around 8 MiB with one backup. If you only use the CLI, rotation runs at the next Nginx start.

PHP FastCGI listens on `127.0.0.1` at the configured `fastcgi` port.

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

For the single-file installer, run packaging/build-installer.ps1 from the repository root with -PackagePath build\package. If that folder is absent, the script uses the matching build/Yeet-v<version>-windows-x64.zip. It adds phpMyAdmin as an optional component, embeds the package in the native Yeet wizard, and creates build/installer/Yeet-Setup-v<version>-x64.exe. The build and installer do not download runtimes.
