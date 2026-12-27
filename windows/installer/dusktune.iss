; Run it through scripts/build_installer.sh, which calls ISCC /DAppVersion=<version> /DSourceDir=<dist folder>.
; Settings in %APPDATA%\Dusktune stay on uninstall, so a reinstall keeps the library, playlists and EQ.

#ifndef AppVersion
  #define AppVersion "1.4.2"
#endif
#ifndef SourceDir
  #define SourceDir "..\dist"
#endif

#define AppName "Dusktune"
#define AppExe  "dusktune.exe"
; The name before Dusktune.
#define OldName "AudioForge"
#define OldExe  "audioforge.exe"
; Never change this: upgrades find the existing install by it.
#define AppGuid "{736233D9-7BFA-41B4-AA7F-0F6CBDB17A31}"

[Setup]
AppId={{#AppGuid}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=Biasnil
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
; Setup only remembers them from an install of the same kind, so HadDesktopIcon looks at both.
UsePreviousTasks=no
; Lets the user choose between "just for me" (no admin prompt) and all users.
PrivilegesRequiredOverridesAllowed=dialog
; Qt 6 needs 64-bit Windows 10 1809 or newer; ARM PCs run it through x64 emulation.
MinVersion=10.0.17763
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
SetupIconFile=..\resources\dusktune.ico
UninstallDisplayIcon={app}\{#AppExe}
UninstallDisplayName={#AppName}
WizardStyle=modern
Compression=lzma2/ultra64
SolidCompression=yes
OutputDir=Output
OutputBaseFilename=Dusktune-Setup-{#AppVersion}
CloseApplications=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked; Check: not HadDesktopIcon
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Check: HadDesktopIcon

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExe}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent

[Code]
const
  UninstallKey = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{#AppGuid}_is1';

function ThisRoot: Integer;
begin
  if IsAdminInstallMode then
    Result := HKLM64
  else
    Result := HKCU;
end;

function OtherRoot: Integer;
begin
  if IsAdminInstallMode then
    Result := HKCU
  else
    Result := HKLM64;
end;

function HasDesktopIcon(Root: Integer): Boolean;
var
  Tasks: String;
begin
  Result := RegQueryStringValue(Root, UninstallKey, 'Inno Setup: Selected Tasks', Tasks) and
            (Pos('desktopicon', Tasks) > 0);
end;

function HadDesktopIcon: Boolean;
begin
  Result := HasDesktopIcon(ThisRoot) or HasDesktopIcon(OtherRoot);
end;

// Upgrades stay in their folder, except that one with the old name gets the new name.
procedure InitializeWizard;
var
  Folder: String;
begin
  Folder := RemoveBackslashUnlessRoot(WizardForm.DirEdit.Text);
  if (ExpandConstant('{param:DIR}') = '') and (CompareText(ExtractFileName(Folder), '{#OldName}') = 0) then
    WizardForm.DirEdit.Text := ExtractFilePath(Folder) + '{#AppName}';
end;

function IsRunning(Exe: String): Boolean;
var
  Locator, Services: Variant;
begin
  Result := False;
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Services := Locator.ConnectServer('.', 'root\CIMV2');
    Result := Services.ExecQuery('SELECT ProcessId FROM Win32_Process WHERE Name="' + Exe + '"').Count > 0;
  except
    Log('Could not look for a running app: ' + GetExceptionMessage);
  end;
end;

// An empty result means it is gone, or was never there; any text says why not.
function RemoveInstall(Root: Integer): String;
var
  Name, Uninstaller: String;
  Code, Waited: Integer;
begin
  Result := '';
  if not RegQueryStringValue(Root, UninstallKey, 'UninstallString', Uninstaller) then
    Exit;
  Uninstaller := RemoveQuotes(Uninstaller);
  if not FileExists(Uninstaller) then
  begin
    // Its folder was deleted by hand. For all users, only an admin can delete the entry left in Windows' list.
    if not RegDeleteKeyIncludingSubkeys(Root, UninstallKey) then
      Log('Could not delete the entry of an install that is gone: ' + Uninstaller);
    Exit;
  end;
  if not RegQueryStringValue(Root, UninstallKey, 'DisplayName', Name) then
    Name := '{#AppName}';
  Log('Removing an install: ' + Uninstaller);
  if Exec(Uninstaller, '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART', '', SW_HIDE, ewWaitUntilTerminated, Code) and
     (Code = 0) then
  begin
    // The uninstaller goes on from a copy of itself and deletes its own .exe last. The new one may go to the same place.
    Waited := 0;
    while (RegKeyExists(Root, UninstallKey) or FileExists(Uninstaller)) and (Waited < 60000) do
    begin
      Sleep(250);
      Waited := Waited + 250;
    end;
  end;
  if RegKeyExists(Root, UninstallKey) then
    Result := Name + ' is already installed on this PC and could not be removed. ' +
              'Uninstall it in Windows Settings > Apps, then try again.';
end;

// Any text stops Setup and is shown. Settings, library and playlists are in %APPDATA% and stay.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Name: String;
begin
  // Neither Setup nor the old uninstaller can replace a running program.
  Result := '';
  if IsRunning('{#AppExe}') then
    Result := '{#AppName} is running. Close it, also in the tray, then try again.'
  else if IsRunning('{#OldExe}') then
    Result := '{#OldName} is running. Close it, also in the tray, then try again.';
  if Result <> '' then
    Exit;
  // Windows keeps "just for me" and "all users" installs apart, so one of the other kind goes first.
  Result := RemoveInstall(OtherRoot);
  if Result <> '' then
    Exit;
  // Setup would leave the old .exe and its shortcuts beside the new ones.
  if RegQueryStringValue(ThisRoot, UninstallKey, 'DisplayName', Name) and (Name <> '{#AppName}') then
    Result := RemoveInstall(ThisRoot);
end;
