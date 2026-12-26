#ifndef YeetVersion
#define YeetVersion "1.0.0"
#endif
#ifndef PayloadDir
#define PayloadDir "..\build\package"
#endif

[Setup]
AppId=Yeet.StandaloneSetup
AppName=Yeet
AppVersion={#YeetVersion}
AppPublisher=Timothy Juwono
AppPublisherURL=https://github.com/NME5/Yeet
VersionInfoVersion={#YeetVersion}.0
VersionInfoProductVersion={#YeetVersion}.0
VersionInfoProductName=Yeet
DefaultDirName={tmp}\YeetPackage
CreateAppDir=no
Uninstallable=no
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DisableWelcomePage=yes
DisableDirPage=yes
DisableReadyPage=yes
DisableFinishedPage=yes
SetupIconFile=..\resources\yeet.ico
OutputDir=..\build\installer
OutputBaseFilename=Yeet-Setup-v{#YeetVersion}-x64
Compression=lzma2/fast
SolidCompression=yes
WizardStyle=modern

[Files]
Source: "{#PayloadDir}\*"; DestDir: "{tmp}\YeetPackage"; Flags: ignoreversion recursesubdirs createallsubdirs

[Run]
Filename: "{tmp}\YeetPackage\yeet-setup.exe"; WorkingDir: "{tmp}\YeetPackage"; Flags: runascurrentuser waituntilterminated
