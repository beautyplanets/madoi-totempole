; Copyright (c) 2026 Madoi Mihoshi
; GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
; MadoiTotemPole のインストーラー(Inno Setup 6.7 以降)
; 普段は tools\make-installer.cmd から呼ぶ。直接コンパイルする場合は、先に Release|x64 をビルドしておく。
#ifndef AppVersion
  #define AppVersion "0.2.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\dist\MadoiTotemPole"
#endif
; ビルドに使った libobs のヘッダの major.minor。OBS は自分より新しいヘッダで作られたプラグインを読み込まない
#define MinObsMajor 33
#define MinObsMinor 0
#define AppUrl "https://github.com/beautyplanets/madoi-totempole"

[Setup]
AppId={{5D2B7C94-1E63-4A8F-B0C7-93E4A6F1D825}
AppName=MadoiTotemPole
AppVersion={#AppVersion}
AppPublisher=Madoi Mihoshi
AppPublisherURL={#AppUrl}
AppCopyright=Copyright (c) 2026 Madoi Mihoshi
AppComments=VST3プラグインホスト for OBS Studio
AppSupportURL={#AppUrl}
VersionInfoVersion={#AppVersion}
DefaultDirName={commonappdata}\obs-studio\plugins\MadoiTotemPole
; 置き場所は OBS が決めているので、フォルダ選択の代わりに「通常版 / ポータブル版」のページを出す
DisableDirPage=yes
DisableProgramGroupPage=yes
DirExistsWarning=no
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
PrivilegesRequired=admin
; OBS が DLL を掴んでいるときは、閉じるように案内する
CloseApplications=yes
RestartApplications=no
OutputDir=..\build\installer
OutputBaseFilename=MadoiTotemPole-{#AppVersion}-setup
UninstallDisplayName=MadoiTotemPole
UninstallFilesDir={app}\uninstall
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ShowLanguageDialog=auto

[Languages]
Name: "ja"; MessagesFile: "compiler:Languages\Japanese.isl"
Name: "en"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
ja.ObsPageTitle=OBS Studio の種類
en.ObsPageTitle=OBS Studio installation type
ja.ObsPageDesc=プラグインを入れる OBS Studio を選んでください。
en.ObsPageDesc=Select the OBS Studio installation to add the plug-in to.
ja.ObsNormal=通常版(OBS Studio を入れたフォルダがどこでも、普通はこちら)
en.ObsNormal=Standard (usual choice, wherever OBS Studio is installed)
ja.ObsPortable=ポータブル版(OBS Studio のフォルダに portable_mode.txt がある)
en.ObsPortable=Portable mode (the OBS Studio folder contains portable_mode.txt)
ja.ObsBrowse=参照...
en.ObsBrowse=Browse...
ja.ObsBrowseTitle=OBS Studio のフォルダ(bin フォルダが入っている場所)を選んでください
en.ObsBrowseTitle=Select the OBS Studio folder (the one that contains the "bin" folder)
ja.ObsNotFound=選んだフォルダに bin\64bit\obs64.exe がありません。OBS Studio のフォルダを選んでください。
en.ObsNotFound=bin\64bit\obs64.exe was not found in the selected folder. Please select the OBS Studio folder.
ja.ObsNotPortable=選んだ OBS Studio はポータブル版ではないようです(portable_mode.txt がありません)。このフォルダに入れても、普通に起動した OBS Studio には読み込まれません。%n%n通常版として入れますか?%n%n「いいえ」を選ぶと、このフォルダに入れます(--portable を付けて起動している場合)。
en.ObsNotPortable=The selected OBS Studio does not seem to be in portable mode (portable_mode.txt was not found). A plug-in in this folder is not loaded when OBS Studio is started normally.%n%nInstall as a standard installation instead?%n%nChoose No to use this folder anyway (if you start OBS Studio with --portable).
ja.ObsStillRunning=OBS Studio がまだ動いているので、更新を始められません。OBS Studio を閉じてから「再試行」を押してください。「キャンセル」を押すと、更新せずに終わります。
en.ObsStillRunning=OBS Studio is still running, so the update cannot start. Close OBS Studio and choose Retry, or choose Cancel to leave the current version as it is.
ja.ObsTooOld=見つかった OBS Studio は %1 です。このプラグインは {#MinObsMajor}.{#MinObsMinor} 以降でないと読み込まれません。このまま続けますか?
en.ObsTooOld=OBS Studio %1 was found, but this plug-in is only loaded by version {#MinObsMajor}.{#MinObsMinor} or later. Continue anyway?

; 旧名(obs-vst3-host)の版。両方あると同じフィルタが二重に読み込まれるので外す。
; インストーラーで入れたものは [Code] の CurStepChanged が先に消す。ここではビルド時のコピーで置いたものを片付ける
[InstallDelete]
Type: files; Name: "{app}\..\obs-vst3-host\obs-vst3-host.dll"
Type: files; Name: "{app}\..\obs-vst3-host\obs-vst3-host.pdb"
Type: files; Name: "{app}\..\obs-vst3-host\obs-vst3-scanner.exe"
Type: files; Name: "{app}\..\obs-vst3-host\obs-vst3-scanner.pdb"
Type: files; Name: "{app}\..\obs-vst3-host\data\locale\en-US.ini"
Type: files; Name: "{app}\..\obs-vst3-host\data\locale\ja-JP.ini"
Type: dirifempty; Name: "{app}\..\obs-vst3-host\data\locale"
Type: dirifempty; Name: "{app}\..\obs-vst3-host\data"
Type: dirifempty; Name: "{app}\..\obs-vst3-host"

[Files]
Source: "{#SourceDir}\MadoiTotemPole.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\MadoiTotemPoleScanner.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\data\*"; DestDir: "{app}\data"; Flags: ignoreversion recursesubdirs
Source: "..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "..\THIRD_PARTY_NOTICES.md"; DestDir: "{app}"; DestName: "THIRD_PARTY_NOTICES.txt"; Flags: ignoreversion

; OBS の画面から更新したときは、終わったら OBS を開き直す(管理者ではなく、元の利用者として)
[Run]
Filename: "{param:OPENOBS}"; WorkingDir: "{code:OpenObsDir}"; Flags: nowait runasoriginaluser; Check: ShouldOpenObs

[Code]
const
  PluginSubDir = 'plugins\MadoiTotemPole';
  { 旧名の版 }
  OldSubDir = 'plugins\obs-vst3-host';
  OldUninstallKey = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{8E0C5B1D-4F7A-4B63-9D0E-2A6C71F3B958}_is1';
  { この版 }
  ThisUninstallKey = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{5D2B7C94-1E63-4A8F-B0C7-93E4A6F1D825}_is1';

var
  ObsPage: TWizardPage;
  NormalRadio, PortableRadio: TNewRadioButton;
  PortableEdit: TNewEdit;
  BrowseButton: TNewButton;

{ --- OBS の画面から更新したとき(src\obs\UpdateCheck.cpp の launchInstaller)に付く引数 ---
  /WAITPID=(番号)  このプロセス(OBS)が終わるのを待ってから始める
  /OPENOBS=(場所)  終わったら、この obs64.exe を開く }
const
  SYNCHRONIZE = $00100000;
  WAIT_TIMEOUT = 258;

function OpenProcess(Access: LongWord; Inherit: BOOL; Pid: LongWord): THandle;
  external 'OpenProcess@kernel32.dll stdcall';
function WaitForSingleObject(Handle: THandle; Milliseconds: LongWord): LongWord;
  external 'WaitForSingleObject@kernel32.dll stdcall';
function CloseHandle(Handle: THandle): BOOL;
  external 'CloseHandle@kernel32.dll stdcall';

function InitializeSetup: Boolean;
var
  Pid: Integer;
  Process: THandle;
begin
  Result := True;
  Pid := StrToIntDef(ExpandConstant('{param:WAITPID|0}'), 0);
  if Pid = 0 then
    Exit;
  Process := OpenProcess(SYNCHRONIZE, False, Pid);
  if Process = 0 then { もう終わっている }
    Exit;
  while Result and (WaitForSingleObject(Process, 30000) = WAIT_TIMEOUT) do
    Result := SuppressibleMsgBox(CustomMessage('ObsStillRunning'), mbError, MB_RETRYCANCEL, IDCANCEL) = IDRETRY;
  CloseHandle(Process);
end;

function ShouldOpenObs: Boolean;
var
  Exe: String;
begin
  Exe := ExpandConstant('{param:OPENOBS}');
  Result := (Exe <> '') and FileExists(Exe);
end;

function OpenObsDir(Param: String): String;
begin
  Result := ExtractFileDir(ExpandConstant('{param:OPENOBS}')); { OBS は自分のフォルダを起点にファイルを探す }
end;

function NormalDir: String;
begin
  Result := ExpandConstant('{commonappdata}\obs-studio\plugins\MadoiTotemPole');
end;

function InstalledObsDir: String;
begin
  Result := '';
  if not RegQueryStringValue(HKLM64, 'SOFTWARE\OBS Studio', '', Result) then
    if not RegQueryStringValue(HKLM32, 'SOFTWARE\OBS Studio', '', Result) then
      Result := ExpandConstant('{commonpf64}\obs-studio');
  Result := RemoveBackslashUnlessRoot(Result);
end;

function ObsExe(const ObsDir: String): String;
begin
  Result := AddBackslash(ObsDir) + 'bin\64bit\obs64.exe';
end;

{ OBS がポータブル版として動くフォルダか(OBS の obs-main.cpp と同じ目印。--portable で起動したことがあれば config フォルダがある) }
function IsPortableObs(const ObsDir: String): Boolean;
var
  Base: String;
begin
  Base := AddBackslash(ObsDir);
  Result := FileExists(Base + 'portable_mode') or FileExists(Base + 'portable_mode.txt') or
            FileExists(Base + 'obs_portable_mode') or FileExists(Base + 'obs_portable_mode.txt') or
            DirExists(Base + 'config\obs-studio');
end;

{ Dir が (OBS のフォルダ)\SubDir なら OBS のフォルダを、違えば空文字を返す }
function StripSubDir(const Dir, SubDir: String): String;
begin
  Result := '';
  if CompareText(Copy(Dir, Length(Dir) - Length(SubDir), MaxInt), '\' + SubDir) = 0 then
    Result := Copy(Dir, 1, Length(Dir) - Length(SubDir) - 1);
end;

{ 前回ポータブル版に入れていたら、その OBS のフォルダを返す(旧名の版で入れたときも含む) }
function PreviousPortableDir: String;
var
  Dir: String;
begin
  Result := StripSubDir(RemoveBackslashUnlessRoot(WizardForm.DirEdit.Text), PluginSubDir);
  if (Result = StripSubDir(NormalDir, PluginSubDir)) and
     RegQueryStringValue(HKLM64, OldUninstallKey, 'Inno Setup: App Path', Dir) then
    Result := StripSubDir(RemoveBackslashUnlessRoot(Dir), OldSubDir);
  if CompareText(Result, StripSubDir(NormalDir, PluginSubDir)) = 0 then
    Result := '';
end;

{ Key で登録されている版をアンインストールする(設定は残る) }
procedure UninstallByKey(const Key: String);
var
  Cmd: String;
  Code, I: Integer;
begin
  if not RegQueryStringValue(HKLM64, Key, 'UninstallString', Cmd) then
    Exit;
  Cmd := RemoveQuotes(Cmd);
  if not Exec(Cmd, '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART', '', SW_HIDE, ewWaitUntilTerminated, Code) then
    Exit;
  { アンインストーラーは自分の写しに仕事を渡して先に終わるので、消えるまで待つ }
  for I := 1 to 150 do
  begin
    if not FileExists(Cmd) then
      Break;
    Sleep(200);
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Dir: String;
begin
  if CurStep <> ssInstall then
    Exit;
  { 旧名の版 }
  UninstallByKey(OldUninstallKey);
  { この版が別の場所(ポータブル版 ⇔ 通常版)に入っていたら、そちらは外す }
  if RegQueryStringValue(HKLM64, ThisUninstallKey, 'Inno Setup: App Path', Dir) then
    if CompareText(RemoveBackslashUnlessRoot(Dir), RemoveBackslashUnlessRoot(ExpandConstant('{app}'))) <> 0 then
      UninstallByKey(ThisUninstallKey);
end;

{ 旧名の DLL を掴んでいる OBS も、閉じる案内の対象にする }
procedure RegisterExtraCloseApplicationsResources;
var
  Dir: String;
begin
  RegisterExtraCloseApplicationsResource(False, ExpandConstant('{app}\..\obs-vst3-host\obs-vst3-host.dll'));
  if RegQueryStringValue(HKLM64, OldUninstallKey, 'Inno Setup: App Path', Dir) then
    RegisterExtraCloseApplicationsResource(False, AddBackslash(Dir) + 'obs-vst3-host.dll');
  if RegQueryStringValue(HKLM64, ThisUninstallKey, 'Inno Setup: App Path', Dir) then
    RegisterExtraCloseApplicationsResource(False, AddBackslash(Dir) + 'MadoiTotemPole.dll');
end;

procedure UpdatePortableControls(Sender: TObject);
begin
  PortableEdit.Enabled := PortableRadio.Checked;
  BrowseButton.Enabled := PortableRadio.Checked;
end;

procedure BrowseClick(Sender: TObject);
var
  Dir: String;
begin
  Dir := PortableEdit.Text;
  if BrowseForFolder(CustomMessage('ObsBrowseTitle'), Dir, False) then
    PortableEdit.Text := Dir;
end;

procedure InitializeWizard;
var
  Prev: String;
begin
  { 前にポータブル版のフォルダへ入れていても、OBS がポータブル版でなければ通常版を選んでおく }
  Prev := PreviousPortableDir;
  if (Prev <> '') and not IsPortableObs(Prev) then
    Prev := '';
  ObsPage := CreateCustomPage(wpWelcome, CustomMessage('ObsPageTitle'), CustomMessage('ObsPageDesc'));

  NormalRadio := TNewRadioButton.Create(ObsPage);
  NormalRadio.Parent := ObsPage.Surface;
  NormalRadio.Caption := CustomMessage('ObsNormal');
  NormalRadio.SetBounds(0, ScaleY(8), ObsPage.SurfaceWidth, ScaleY(20));
  NormalRadio.Checked := Prev = '';
  NormalRadio.OnClick := @UpdatePortableControls;

  PortableRadio := TNewRadioButton.Create(ObsPage);
  PortableRadio.Parent := ObsPage.Surface;
  PortableRadio.Caption := CustomMessage('ObsPortable');
  PortableRadio.SetBounds(0, ScaleY(36), ObsPage.SurfaceWidth, ScaleY(20));
  PortableRadio.Checked := Prev <> '';
  PortableRadio.OnClick := @UpdatePortableControls;

  BrowseButton := TNewButton.Create(ObsPage);
  BrowseButton.Parent := ObsPage.Surface;
  BrowseButton.Caption := CustomMessage('ObsBrowse');
  BrowseButton.SetBounds(ObsPage.SurfaceWidth - ScaleX(90), ScaleY(62), ScaleX(90), ScaleY(25));
  BrowseButton.OnClick := @BrowseClick;

  PortableEdit := TNewEdit.Create(ObsPage);
  PortableEdit.Parent := ObsPage.Surface;
  PortableEdit.SetBounds(ScaleX(18), ScaleY(63), ObsPage.SurfaceWidth - ScaleX(118), ScaleY(23));
  PortableEdit.Text := Prev;

  UpdatePortableControls(nil);
end;

{ 古い OBS なら確認を出す。OBS が見つからないときは何も言わない }
function ConfirmObsVersion(const ObsDir: String): Boolean;
var
  MS, LS: Cardinal;
begin
  Result := True;
  if GetVersionNumbers(ObsExe(ObsDir), MS, LS) then
    if (MS shr 16 < {#MinObsMajor}) or
       ((MS shr 16 = {#MinObsMajor}) and (MS and $FFFF < {#MinObsMinor})) then
      Result := SuppressibleMsgBox(
        FmtMessage(CustomMessage('ObsTooOld'), [Format('%d.%d', [MS shr 16, MS and $FFFF])]),
        mbConfirmation, MB_YESNO, IDYES) = IDYES;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  ObsDir: String;
begin
  Result := True;
  { サイレント実行では /DIR= の指定をそのまま使う }
  if (CurPageID <> ObsPage.ID) or WizardSilent then
    Exit;

  if PortableRadio.Checked then
  begin
    ObsDir := RemoveBackslashUnlessRoot(Trim(PortableEdit.Text));
    if (ObsDir = '') or not FileExists(ObsExe(ObsDir)) then
    begin
      MsgBox(CustomMessage('ObsNotFound'), mbError, MB_OK);
      Result := False;
      Exit;
    end;
    if not IsPortableObs(ObsDir) then
      if MsgBox(CustomMessage('ObsNotPortable'), mbConfirmation, MB_YESNO) = IDYES then
      begin
        NormalRadio.Checked := True;
        UpdatePortableControls(nil);
      end;
  end;

  if PortableRadio.Checked then
    WizardForm.DirEdit.Text := AddBackslash(ObsDir) + PluginSubDir
  else
  begin
    ObsDir := InstalledObsDir;
    WizardForm.DirEdit.Text := NormalDir;
  end;

  Result := ConfirmObsVersion(ObsDir);
end;
