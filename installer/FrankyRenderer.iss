; Inno Setup 7 installer for one compiler's FrankyRenderer build.
; Required defines: CompilerName, CompilerTag, AppId, StageDir, OutputDir, AppVersion

#ifndef CompilerName
  #error CompilerName is required
#endif
#ifndef CompilerTag
  #error CompilerTag is required
#endif
#ifndef AppId
  #error AppId is required
#endif
#ifndef StageDir
  #error StageDir is required
#endif
#ifndef OutputDir
  #error OutputDir is required
#endif
#ifndef AppVersion
  #error AppVersion is required
#endif

#define AppName "FrankyRenderer (" + CompilerName + ")"

[Setup]
AppId={{{#AppId}}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=FrankyRenderer
AppPublisherURL=https://github.com/mryx007/FrankyRenderer
AppSupportURL=https://github.com/mryx007/FrankyRenderer
DefaultDirName={autopf}\FrankyRenderer-{#CompilerName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
LicenseFile={#StageDir}\LICENSE
OutputDir={#OutputDir}
OutputBaseFilename=FrankyRenderer-{#AppVersion}-{#CompilerTag}-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
SetupArchitecture=x64
MinVersion=10.0
UninstallDisplayName={#AppName}
UninstallDisplayIcon={app}\FrankyRenderer.ax
ChangesAssociations=no
CloseApplications=no
RestartIfNeededByRun=no
UsePreviousAppDir=yes
DirExistsWarning=auto

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs; Excludes: "win32\*"
Source: "{#StageDir}\win32\*"; DestDir: "{app}\win32"; Flags: ignoreversion recursesubdirs createallsubdirs; Check: DirExists(ExpandConstant('{#StageDir}\win32'))

[Icons]
Name: "{group}\Uninstall {#AppName}"; Filename: "{uninstallexe}"

[Run]
Filename: "{sys}\regsvr32.exe"; Parameters: "/s ""{app}\FrankyRenderer.ax"""; StatusMsg: "Registering the 64-bit renderer..."; Flags: runhidden
Filename: "{syswow64}\regsvr32.exe"; Parameters: "/s ""{app}\win32\FrankyRenderer.ax"""; StatusMsg: "Registering the 32-bit renderer..."; Flags: runhidden; Check: FileExists(ExpandConstant('{app}\win32\FrankyRenderer.ax'))

[UninstallRun]
Filename: "{sys}\regsvr32.exe"; Parameters: "/s /u ""{app}\FrankyRenderer.ax"""; Flags: runhidden; RunOnceId: "UnregisterX64"
Filename: "{syswow64}\regsvr32.exe"; Parameters: "/s /u ""{app}\win32\FrankyRenderer.ax"""; Flags: runhidden; RunOnceId: "UnregisterX86"; Check: FileExists(ExpandConstant('{app}\win32\FrankyRenderer.ax'))

[Code]
function ProcessRunning(const ProcessName: String): Boolean;
var
  Locator, Service, Processes: Variant;
begin
  Result := False;
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('localhost', 'root\CIMV2');
    Processes := Service.ExecQuery('SELECT Name FROM Win32_Process WHERE Name="' + ProcessName + '"');
    Result := Processes.Count > 0;
  except
    Result := False;
  end;
end;

function AnyPlayerRunning: Boolean;
begin
  Result :=
    ProcessRunning('PotPlayerMini64.exe') or ProcessRunning('PotPlayer64.exe') or
    ProcessRunning('PotPlayerMini.exe') or ProcessRunning('PotPlayer.exe') or
    ProcessRunning('mpc-be64.exe') or ProcessRunning('mpc-be.exe') or
    ProcessRunning('mpc-hc64.exe') or ProcessRunning('mpc-hc.exe');
end;

procedure ClosePlayersOrAbort;
begin
  if AnyPlayerRunning then
  begin
    MsgBox('Close PotPlayer, MPC-BE and MPC-HC, then start Setup again.', mbError, MB_OK);
    Abort;
  end;
end;

procedure RemoveLegacyDvFilter;
begin
  RegDeleteKeyIncludingSubkeys(HKLM, 'SOFTWARE\Classes\CLSID\{40F090C8-E82B-4CE9-931B-A34760E6D49E}');
  RegDeleteKeyIncludingSubkeys(HKCU, 'SOFTWARE\Classes\CLSID\{40F090C8-E82B-4CE9-931B-A34760E6D49E}');
  RegDeleteKeyIncludingSubkeys(HKLM, 'SOFTWARE\Classes\CLSID\{083863F1-70DE-11D0-BD40-00A0C911CE86}\Instance\{40F090C8-E82B-4CE9-931B-A34760E6D49E}');
  RegDeleteKeyIncludingSubkeys(HKCU, 'SOFTWARE\Classes\CLSID\{083863F1-70DE-11D0-BD40-00A0C911CE86}\Instance\{40F090C8-E82B-4CE9-931B-A34760E6D49E}');
end;

function InitializeSetup: Boolean;
begin
  ClosePlayersOrAbort;
  Result := True;
end;

function InitializeUninstall: Boolean;
begin
  ClosePlayersOrAbort;
  Result := True;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssInstall then
    RemoveLegacyDvFilter;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then
    RemoveLegacyDvFilter;
  if CurUninstallStep = usPostUninstall then
  begin
    if MsgBox('Also delete all FrankyRenderer settings?', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
    begin
      DelTree(ExpandConstant('{userappdata}\FrankyRenderer'), True, True, True);
      DelTree(ExpandConstant('{localappdata}\FrankyRenderer'), True, True, True);
      DelTree(ExpandConstant('{localappdata}\PlaceboRenderer'), True, True, True);
      RegDeleteKeyIncludingSubkeys(HKCU, 'Software\PlaceboRenderer');
      RegDeleteKeyIncludingSubkeys(HKCU, 'Software\PlaceboRenderer.Backup');
    end;
  end;
end;
