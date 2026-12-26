#ifndef YeetVersion
#define YeetVersion "1.0.0"
#endif
#ifndef PayloadDir
#define PayloadDir "..\build\package"
#endif

#ifndef SetupExe
#define SetupExe PayloadDir + "\yeet-setup.exe"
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
DisableStartupPrompt=yes
SetupIconFile=..\resources\yeet.ico
OutputDir=..\build\installer
OutputBaseFilename=Yeet-Setup-v{#YeetVersion}-x64
Compression=lzma2/fast
SolidCompression=yes
WizardStyle=modern

[Files]
Source: "{#SetupExe}"; DestDir: "{tmp}\YeetPackage"; DestName: "yeet-setup.exe"; Flags: dontcopy
Source: "{#PayloadDir}\*"; Excludes: "\yeet-setup.exe"; DestDir: "{tmp}\YeetPackage"; Flags: dontcopy recursesubdirs

[Code]
function InitializeSetup: Boolean;
var
  PackageDir: String;
  ProcessResult: Integer;
begin
  // Keep the embedded package available until the Yeet wizard closes.
  Result := False;
  ExtractTemporaryFiles('{tmp}\YeetPackage\*');
  PackageDir := ExpandConstant('{tmp}\YeetPackage');
  if not Exec(PackageDir + '\yeet-setup.exe', '', PackageDir, SW_SHOWNORMAL,
    ewWaitUntilTerminated, ProcessResult) then
    SuppressibleMsgBox('Could not open the Yeet setup wizard: ' + SysErrorMessage(ProcessResult),
      mbError, MB_OK, IDOK)
  else if ProcessResult <> 0 then
    SuppressibleMsgBox('The Yeet setup wizard closed with code ' + IntToStr(ProcessResult) + '.',
      mbError, MB_OK, IDOK);
end;
