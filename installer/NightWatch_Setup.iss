; =====================================================================
;  NightWatch PSX - установщик (Inno Setup 6.3 или новее: https://jrsoftware.org/isdl.php)
;  Сборка: build_installer.bat (сначала должен быть собран build.bat)
; =====================================================================
#define AppName      "NightWatch PSX"
#define AppVersion   "1.0.14"
#define AppPublisher "NightWatch PSX"
#define AppExe       "NightWatch_PSX.exe"
#define SrvExe       "NightWatch_Server.exe"

; --- Настройте под себя ------------------------------------------------
; Адрес вашего сервера: он попадёт в игру как адрес по умолчанию.
#define ServerAddr   "26.248.161.138:7777"
; Radmin VPN: имя и пароль сети (установщик покажет их друзьям в конце).
#define RadminNet    "MirGamePSX"
#define RadminPass   "12345678"
; ZeroTier (полностью автоматическое подключение). Создайте сеть на my.zerotier.com,
; включите Access Control = Public и вставьте сюда 16-значный Network ID. Пусто = вариант ZeroTier скрыт.
#define ZtNetwork    ""
; Откуда скачать VPN. Если загрузка не удалась, установщик откроет официальную страницу.
#define ZtMsiUrl     "https://download.zerotier.com/dist/ZeroTier%20One.msi"
#define ZtPage       "https://www.zerotier.com/download"
#define RadminUrl    "https://download.radmin-vpn.com/download/files/Radmin_VPN_1.4.4642.1.exe"
#define RadminPage   "https://www.radmin-vpn.com/"
; -----------------------------------------------------------------------
; Надёжнее скачивания: положите скачанные вручную файлы в installer\vpn\ и они войдут в установщик:
;   installer\vpn\RadminVPN.exe   (Radmin VPN с radmin-vpn.com)
;   installer\vpn\ZeroTierOne.msi  (ZeroTier с zerotier.com/download)
#if FileExists(SourcePath + "\vpn\RadminVPN.exe")
  #define BundledRadmin
#endif
#if FileExists(SourcePath + "\vpn\ZeroTierOne.msi")
  #define BundledZt
#endif

[Setup]
AppId={{4388E0AB-FF57-48F9-A235-813EF0E16097}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#SourcePath}\output
OutputBaseFilename=NightWatch_PSX_Setup
SetupIconFile={#SourcePath}\..\resources\app.ico
UninstallDisplayIcon={app}\{#AppExe}
UninstallDisplayName={#AppName}
VersionInfoVersion={#AppVersion}
VersionInfoProductName={#AppName}
VersionInfoDescription={#AppName} Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
#ifdef SignCmd
SignTool=nwsign
SignedUninstaller=yes
#endif

[Languages]
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Components]
Name: "game";   Description: "Игра NightWatch PSX"; Types: full compact custom; Flags: fixed
Name: "server"; Description: "Сервер для хоста (run_server.bat, правило брандмауэра для порта 7777)"; Types: full

[Tasks]
Name: "desktopicon"; Description: "Создать ярлык на рабочем столе"; GroupDescription: "Ярлыки:"

[Dirs]
; Игра сохраняет настройки и мир кубов рядом с exe, поэтому обычным пользователям нужна запись в папку.
Name: "{app}"; Permissions: users-modify

[Files]
Source: "{#SourcePath}\..\{#AppExe}"; DestDir: "{app}"; Flags: ignoreversion; Components: game
Source: "{#SourcePath}\..\{#SrvExe}"; DestDir: "{app}"; Flags: ignoreversion; Components: server
Source: "{#SourcePath}\..\run_server.bat"; DestDir: "{app}"; Flags: ignoreversion; Components: server

#ifdef BundledRadmin
Source: "{#SourcePath}\vpn\RadminVPN.exe"; DestDir: "{tmp}"; Flags: deleteafterinstall
#endif
#ifdef BundledZt
Source: "{#SourcePath}\vpn\ZeroTierOne.msi"; DestDir: "{tmp}"; Flags: deleteafterinstall
#endif

[Icons]
Name: "{group}\{#AppName}"; Filename: "{app}\{#AppExe}"; WorkingDir: "{app}"
Name: "{group}\{#AppName} - сервер"; Filename: "{app}\run_server.bat"; WorkingDir: "{app}"; IconFilename: "{app}\{#AppExe}"; Components: server
Name: "{group}\Удалить {#AppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExe}"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "netsh"; Parameters: "advfirewall firewall add rule name=""NightWatch PSX Server"" dir=in action=allow program=""{app}\{#SrvExe}"" enable=yes protocol=TCP localport=7777"; Flags: runhidden; Components: server
Filename: "{app}\{#AppExe}"; Description: "Запустить игру"; WorkingDir: "{app}"; Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallRun]
Filename: "netsh"; Parameters: "advfirewall firewall delete rule name=""NightWatch PSX Server"""; Flags: runhidden; RunOnceId: "DelFwRule"

[Code]
var
  VpnPage: TInputOptionWizardPage;
  DownloadPage: TDownloadWizardPage;
  VpnFailed: Boolean;
  ZtJoined: Boolean;
  NeedDl: Boolean;
  VpnWhy: String;

function ZtEnabled: Boolean;
begin
  Result := '{#ZtNetwork}' <> '';
end;

{ 0 = ZeroTier, 1 = Radmin, 2 = VPN не нужен }
function ChosenVpn: Integer;
begin
  Result := VpnPage.SelectedValueIndex;
  if not ZtEnabled then Result := Result + 1;
end;

function OnDownloadProgress(const Url, FileName: String; const Progress, ProgressMax: Int64): Boolean;
begin
  Result := True;
end;

procedure InitializeWizard;
begin
  VpnPage := CreateInputOptionPage(wpSelectTasks, 'VPN для игры с друзьями',
    'Чтобы играть по сети, нужна общая виртуальная сеть.', 'Что установить вместе с игрой?', True, False);
  if ZtEnabled then
    VpnPage.Add('ZeroTier: установить и подключиться к сети игры автоматически (рекомендуется)');
  VpnPage.Add('Radmin VPN: установить (имя сети и пароль для входа покажу в конце)');
  VpnPage.Add('Ничего: VPN уже установлен или я играю без друзей');
  VpnPage.SelectedValueIndex := 0;
  DownloadPage := CreateDownloadPage(SetupMessage(msgWizardPreparing), SetupMessage(msgPreparingDesc), @OnDownloadProgress);
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if CurPageID = wpReady then
  begin
    DownloadPage.Clear;
    NeedDl := False;
    if ChosenVpn = 0 then
    begin
#ifndef BundledZt
      DownloadPage.Add('{#ZtMsiUrl}', 'ZeroTierOne.msi', ''); NeedDl := True;
#endif
    end;
    if ChosenVpn = 1 then
    begin
#ifndef BundledRadmin
      DownloadPage.Add('{#RadminUrl}', 'RadminVPN.exe', ''); NeedDl := True;
#endif
    end;
    if NeedDl then
    begin
      DownloadPage.Show;
      try
        try
          DownloadPage.Download;
        except
          if DownloadPage.AbortedByUser then
            Result := False
          else
            VpnFailed := True;   { игру всё равно установим, VPN предложим поставить вручную }
        end;
      finally
        DownloadPage.Hide;
      end;
    end;
  end;
end;

procedure OpenUrl(const Url: String);
var RC: Integer;
begin
  ShellExec('open', Url, '', '', SW_SHOWNORMAL, ewNoWait, RC);
end;

procedure InstallZeroTier;
var
  RC: Integer;
  Msi, NetDir: String;
begin
  Msi := ExpandConstant('{tmp}\ZeroTierOne.msi');
  if VpnFailed or (not FileExists(Msi)) then
  begin
    VpnFailed := True;
    OpenUrl('{#ZtPage}');
    Exit;
  end;
  WizardForm.StatusLabel.Caption := 'Устанавливаю ZeroTier...';
  if Exec('msiexec.exe', '/i "' + Msi + '" /qn /norestart', '', SW_HIDE, ewWaitUntilTerminated, RC) and ((RC = 0) or (RC = 3010)) then
  begin
    WizardForm.StatusLabel.Caption := 'Подключаюсь к сети игры...';
    NetDir := ExpandConstant('{commonappdata}\ZeroTier\One\networks.d');
    ForceDirectories(NetDir);
    SaveStringToFile(NetDir + '\{#ZtNetwork}.conf', '', False);
    Exec('net.exe', 'stop ZeroTierOneService', '', SW_HIDE, ewWaitUntilTerminated, RC);
    Exec('net.exe', 'start ZeroTierOneService', '', SW_HIDE, ewWaitUntilTerminated, RC);
    ZtJoined := True;
  end
  else
  begin
    VpnFailed := True;
    OpenUrl('{#ZtPage}');
  end;
end;

function RadminInstalled: Boolean;
begin
  Result := FileExists(ExpandConstant('{commonpf32}\Radmin VPN\RvRvpnGui.exe')) or
            FileExists(ExpandConstant('{commonpf64}\Radmin VPN\RvRvpnGui.exe')) or
            DirExists(ExpandConstant('{commonpf32}\Radmin VPN'));
end;

procedure InstallRadmin;
var
  RC: Integer;
  Exe: String;
  Ran: Boolean;
begin
  Exe := ExpandConstant('{tmp}\RadminVPN.exe');
  if not FileExists(Exe) then
  begin
    VpnFailed := True;
    VpnWhy := 'файл установщика Radmin не найден (' + Exe + ')';
    OpenUrl('{#RadminPage}');
    Exit;
  end;
  WizardForm.StatusLabel.Caption := 'Устанавливаю Radmin VPN...';
  Ran := Exec(Exe, '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP-', '', SW_HIDE, ewWaitUntilTerminated, RC);
  if RadminInstalled then Exit;                 { главное - что он реально появился на диске }
  if Ran and (RC = 0) then Exit;
  { тихий режим не сработал: запускаем обычный мастер Radmin, пользователю остаётся нажать "Далее" }
  VpnWhy := 'тихая установка не сработала (код ' + IntToStr(RC) + '), открыт обычный установщик Radmin';
  WizardForm.StatusLabel.Caption := 'Radmin VPN: нажмите Далее в окне установки...';
  Ran := Exec(Exe, '', '', SW_SHOWNORMAL, ewWaitUntilTerminated, RC);
  if not (RadminInstalled or (Ran and (RC = 0))) then
  begin
    VpnFailed := True;
    VpnWhy := VpnWhy + '; повторно тоже не вышло (код ' + IntToStr(RC) + ')';
    OpenUrl('{#RadminPage}');
  end
  else
    VpnWhy := '';
end;

procedure WriteDefaultConfig;
var Cfg: String;
begin
  { адрес сервера по умолчанию: друзьям не нужно его вводить; существующие настройки не трогаем }
  Cfg := ExpandConstant('{app}\online.cfg');
  if not FileExists(Cfg) then
    SaveStringToFile(Cfg, 'Player' + #10 + '{#ServerAddr}' + #10 + 'My server' + #10 + #10, False);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var Msg: String;
begin
  if CurStep = ssPostInstall then
  begin
    WriteDefaultConfig;
    case ChosenVpn of
      0: InstallZeroTier;
      1: InstallRadmin;
    end;
    Msg := '';
    if (ChosenVpn = 0) and ZtJoined then
      Msg := 'ZeroTier установлен и подключён к сети игры. Если игра не видит сервер, подождите минуту и откройте Онлайн - Найти сервер.'
    else if (ChosenVpn = 1) and (not VpnFailed) then
      Msg := 'Radmin VPN установлен. Войти в сеть игры нужно один раз вручную (Radmin не умеет этого автоматически):' + #13#10#13#10 +
             '1. Откройте Radmin VPN и включите его (кнопка ON).' + #13#10 +
             '2. Меню Сеть - Присоединиться к сети.' + #13#10 +
             '3. Имя сети: {#RadminNet}' + #13#10 +
             '4. Пароль: {#RadminPass}'
    else if VpnFailed then
      Msg := 'VPN не удалось установить автоматически. Я открыл страницу загрузки в браузере: установите его оттуда.' + #13#10 +
             'Игра установлена и работает без VPN в одиночном режиме.' + #13#10#13#10 + 'Причина: ' + VpnWhy;
    if Msg <> '' then
      SuppressibleMsgBox(Msg, mbInformation, MB_OK, IDOK);
  end;
end;
