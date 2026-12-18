; Launchdeck Windows x64 Installer (Inno Setup 6)
; Compiled via native/scripts/build-installer.ps1 or GitHub Release workflow.

#ifndef AppVersion
  #define AppVersion "1.5.0"
#endif
#ifndef AppNumericVersion
  #define AppNumericVersion "1.5.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\..\dist-release"
#endif
#ifndef OutputDir
  #define OutputDir "..\..\dist-installer"
#endif
#ifndef OutputBaseName
  #define OutputBaseName "Launchdeck-Setup-Windows-x64"
#endif
#ifndef IncludeVCRedist
  #define IncludeVCRedist "0"
#endif

[Setup]
AppId={{8F3B9C1A-4D2E-4A7B-9E61-3C8D5F2A1B90}
AppName=Launchdeck
AppVersion={#AppVersion}
AppVerName=Launchdeck {#AppVersion}
AppPublisher=Launchdeck
AppPublisherURL=https://github.com/izzaldin-salah/Project-Launcher
AppSupportURL=https://github.com/izzaldin-salah/Project-Launcher/issues
AppUpdatesURL=https://github.com/izzaldin-salah/Project-Launcher/releases
DefaultDirName={autopf}\Launchdeck
DefaultGroupName=Launchdeck
DisableProgramGroupPage=yes
DisableDirPage=auto
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
SetupIconFile=..\assets\app.ico
UninstallDisplayIcon={app}\ProjectLauncher.exe
UninstallDisplayName=Launchdeck
CloseApplications=yes
CloseApplicationsFilter=*.exe,*.dll
RestartApplications=no
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
OutputDir={#OutputDir}
OutputBaseFilename={#OutputBaseName}
VersionInfoVersion={#AppNumericVersion}
VersionInfoProductName=Launchdeck
VersionInfoDescription=Launchdeck Setup for Windows x64

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "startup"; Description: "Launch Launchdeck minimized at Windows startup"; GroupDescription: "Startup:"; Flags: unchecked

[Files]
Source: "{#SourceDir}\ProjectLauncher.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\slint_cpp.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\licenses\*"; DestDir: "{app}\licenses"; Flags: ignoreversion recursesubdirs createallsubdirs
#if IncludeVCRedist == "1"
Source: "{#SourceDir}\vc_redist.x64.exe"; DestDir: "{tmp}"; Flags: deleteafterinstall; Check: NeedsVCRedist
#endif

[Icons]
Name: "{autoprograms}\Launchdeck"; Filename: "{app}\ProjectLauncher.exe"
Name: "{autodesktop}\Launchdeck"; Filename: "{app}\ProjectLauncher.exe"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "ProjectLauncher"; ValueData: """{app}\ProjectLauncher.exe"" --minimized"; Tasks: startup; Flags: uninsdeletevalue

[Run]
#if IncludeVCRedist == "1"
Filename: "{tmp}\vc_redist.x64.exe"; Parameters: "/install /quiet /norestart"; StatusMsg: "Installing Microsoft Visual C++ 2015-2022 Runtime..."; Flags: shellexec waituntilterminated; Check: NeedsVCRedist
#endif
Filename: "{app}\ProjectLauncher.exe"; Description: "{cm:LaunchProgram,Launchdeck}"; Flags: nowait postinstall skipifsilent
Filename: "{app}\ProjectLauncher.exe"; Flags: nowait; Check: ShouldSilentRelaunch

[Code]
function ShouldSilentRelaunch: Boolean;
var
  I: Integer;
begin
  Result := False;
  if not WizardSilent then Exit;
  for I := 1 to ParamCount do
  begin
    if CompareText(ParamStr(I), '/RELAUNCH') = 0 then
    begin
      Result := True;
      Exit;
    end;
  end;
end;

function NeedsVCRedist: Boolean;
var
  Installed: Cardinal;
  Major: Cardinal;
  Minor: Cardinal;
begin
  Result := True;
  if RegQueryDWordValue(HKLM64, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Installed', Installed) then
  begin
    if (Installed = 1) and
       RegQueryDWordValue(HKLM64, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Major', Major) and
       RegQueryDWordValue(HKLM64, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Minor', Minor) then
    begin
      if (Major > 14) or ((Major = 14) and (Minor >= 36)) then
        Result := False;
    end;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  SettingsDir: String;
begin
  if CurUninstallStep = usPostUninstall then
  begin
    // Remove startup entry even if the user enabled it later from inside Settings.
    RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'ProjectLauncher');

    SettingsDir := ExpandConstant('{localappdata}\ProjectLauncher');
    if DirExists(SettingsDir) and (not UninstallSilent) then
    begin
      if MsgBox('Do you also want to remove your saved Launchdeck preferences and custom project icons?',
                mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
      begin
        DelTree(SettingsDir, True, True, True);
      end;
    end;
  end;
end;
