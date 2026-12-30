; Установщик DiskCity. Собирается через tools/setup.ps1, он передаёт
; AppVersion, Package (папка программы) и Out.
#define AppName "DiskCity"

[Setup]
; AppId не менять: по нему находится прошлая установка, и программа узнаёт,
; что она установлена (app/platform_windows.cpp).
AppId=DiskCity
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
VersionInfoVersion={#AppVersion}
AppPublisher=sergeymkrt
AppPublisherURL=https://github.com/sergeymkrt/diskcity
AppSupportURL=https://github.com/sergeymkrt/diskcity
AppUpdatesURL=https://github.com/sergeymkrt/diskcity/releases/latest
; Только для текущего пользователя: права администратора не нужны.
PrivilegesRequired=lowest
DefaultDirName={localappdata}\Programs\DiskCity
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
DisableWelcomePage=no
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
SetupMutex=DiskCity.Setup
; DiskCity закрываем сами, см. InitializeSetup. Это на случай открытого DiskCityScan.
CloseApplications=yes
RestartApplications=no
SetupIconFile=..\app\DiskCity.ico
UninstallDisplayIcon={app}\DiskCity.exe
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
OutputDir={#Out}
OutputBaseFilename=DiskCity-windows-x64-setup

[Languages]
Name: "ru"; MessagesFile: "compiler:Languages\Russian.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#Package}\*"; DestDir: "{app}"; Excludes: "bench-no-vsync.cmd"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\DiskCity.exe"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\DiskCity.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\DiskCity.exe"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent
Filename: "{app}\DiskCity.exe"; Parameters: "--updated"; Flags: nowait; Check: Reopen

[UninstallDelete]
Type: files; Name: "{localappdata}\DiskCity\settings.txt"
Type: files; Name: "{localappdata}\DiskCity\log.txt"
Type: filesandordirs; Name: "{localappdata}\DiskCity\update"
Type: filesandordirs; Name: "{localappdata}\DiskCity\scans"
Type: dirifempty; Name: "{localappdata}\DiskCity"

[Code]
const
  RunningMutex = 'DiskCity.Running';
  UpdatingMutex = 'DiskCity.Updating';

// Открыть программу после тихого обновления: её об этом попросили кнопкой
// или запустили, пока менялись файлы.
function Reopen: Boolean;
begin
  Result := WizardSilent and ((ExpandConstant('{param:REOPEN|0}') = '1') or
    FileExists(ExpandConstant('{localappdata}\DiskCity\update\reopen')));
end;

function InitializeSetup: Boolean;
var
  I: Integer;
begin
  Result := True;
  if WizardSilent then begin
    // Обновление запускает сама программа и закрывается. Ждём её до 30 секунд.
    CreateMutex(UpdatingMutex);
    for I := 1 to 300 do begin
      if not CheckForMutexes(RunningMutex) then Exit;
      Sleep(100);
    end;
    Log('DiskCity is still running');
    Result := False;
  end else
    while Result and CheckForMutexes(RunningMutex) do
      Result := MsgBox('DiskCity сейчас открыт. Закройте его и нажмите «Повтор».', mbError, MB_RETRYCANCEL) = IDRETRY;
end;

function InitializeUninstall: Boolean;
begin
  Result := True;
  while Result and CheckForMutexes(RunningMutex) do
    Result := (not UninstallSilent) and
      (MsgBox('DiskCity сейчас открыт. Закройте его и нажмите «Повтор».', mbError, MB_RETRYCANCEL) = IDRETRY);
end;

// Пункт меню Проводника добавляет сама программа (set_explorer_menu), убираем его здесь.
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then begin
    RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Classes\Directory\shell\DiskCity');
    RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Classes\Drive\shell\DiskCity');
    RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Classes\Directory\Background\shell\DiskCity');
  end;
end;
