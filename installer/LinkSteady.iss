#define AppName "LinkSteady"

[Setup]
AppId={{952E6349-A471-4B8A-AABC-CCBFFBDDAC89}
AppName={#AppName}
AppVersion={#ReleaseVersion}
VersionInfoVersion={#NumericVersion}
VersionInfoTextVersion={#ReleaseVersion}
VersionInfoProductVersion={#NumericVersion}
VersionInfoProductTextVersion={#ReleaseVersion}
DefaultDirName={localappdata}\Programs\LinkSteady
UsePreviousAppDir=no
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
SetupArchitecture=x64
ArchitecturesAllowed=x64os
MinVersion=10.0
CloseApplications=force
RestartApplications=no
SetupIconFile=..\src\LinkSteady.ico
UninstallDisplayIcon={app}\LinkSteady.exe

[Files]
Source: "{#PayloadDir}\LinkSteady.exe"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\LinkSteady"; Filename: "{app}\LinkSteady.exe"

[Code]
const
  RunKey = 'Software\Microsoft\Windows\CurrentVersion\Run';
  RunValueName = 'LinkSteady';
  CurrentUserKey = -2147483647;
  RequireRegSz = $10000002;
  RegistryValueMissing = 2;
  RegistryPathMissing = 3;
  RegistryWrongType = 1630;

function ReadRegistryStringSize(RootKey: Int64; SubKey, ValueName: String;
  Flags: Cardinal; ValueType, ValueData: Int64; var ValueBytes: Cardinal): LongInt;
  external 'RegGetValueW@advapi32.dll stdcall uninstallonly';

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  InstalledExe, PreviousHash: String;
begin
  Result := '';
  if CompareText(ExpandConstant('{app}'),
                 ExpandConstant('{localappdata}\Programs\LinkSteady')) <> 0 then
    Result := 'LinkSteady Setup uses the current user''s LocalAppData\Programs\LinkSteady folder.'
  else begin
    InstalledExe := ExpandConstant('{app}\LinkSteady.exe');
    if FileExists(InstalledExe) then begin
      PreviousHash := GetPreviousData('InstalledExeHash', '');
      if (PreviousHash = '') or (CompareText(GetSHA256OfFile(InstalledExe), PreviousHash) <> 0) then
        Result := 'An unrecognized LinkSteady.exe is already in the install folder. Move it before installing.';
    end;
  end;
end;

procedure RegisterPreviousData(PreviousDataKey: Integer);
begin
  SetPreviousData(PreviousDataKey, 'InstalledExeHash', '{#PayloadHash}');
end;

function RemoveInstalledStartup(): Boolean;
var
  Status: LongInt;
  ValueBytes: Cardinal;
  Command, ExpectedCommand: String;
begin
  ValueBytes := 0;
  Status := ReadRegistryStringSize(CurrentUserKey, RunKey, RunValueName, RequireRegSz, 0, 0, ValueBytes);
  Result := (Status = RegistryValueMissing) or (Status = RegistryPathMissing) or (Status = RegistryWrongType);
  if Status <> 0 then
    Exit;
  ExpectedCommand := '"' + ExpandConstant('{app}\LinkSteady.exe') + '"';
  if ValueBytes <> (Length(ExpectedCommand) + 1) * 2 then begin
    Result := True;
    Exit;
  end;
  if not RegQueryStringValue(HKCU, RunKey, RunValueName, Command) then
    Exit;
  Result := CompareText(Command, ExpectedCommand) <> 0;
  if not Result then
    Result := RegDeleteValue(HKCU, RunKey, RunValueName);
end;

var
  DesktopShortcutCheck: TNewCheckBox;
  StartupCheck: TNewCheckBox;
  LaunchNowCheck: TNewCheckBox;

function InitializeSetup(): Boolean;
var
  ResultCode: Integer;
begin
  { Silently close a running LinkSteady so an update can replace it in place. }
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/IM LinkSteady.exe /F', '',
       SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Result := True;
end;

procedure InitializeWizard();
begin
  DesktopShortcutCheck := TNewCheckBox.Create(WizardForm);
  with DesktopShortcutCheck do begin
    Parent := WizardForm.FinishedPage;
    Left := WizardForm.FinishedLabel.Left;
    Top := WizardForm.FinishedLabel.Top + WizardForm.FinishedLabel.Height + ScaleY(24);
    Width := WizardForm.FinishedPage.ClientWidth - Left * 2;
    Height := ScaleY(20);
    Caption := 'Create a &desktop shortcut';
    Checked := False;
  end;
  StartupCheck := TNewCheckBox.Create(WizardForm);
  with StartupCheck do begin
    Parent := WizardForm.FinishedPage;
    Left := DesktopShortcutCheck.Left;
    Top := DesktopShortcutCheck.Top + ScaleY(28);
    Width := DesktopShortcutCheck.Width;
    Height := ScaleY(20);
    Caption := 'Start LinkSteady when I sign in to &Windows';
    Checked := True;
  end;
  LaunchNowCheck := TNewCheckBox.Create(WizardForm);
  with LaunchNowCheck do begin
    Parent := WizardForm.FinishedPage;
    Left := DesktopShortcutCheck.Left;
    Top := StartupCheck.Top + ScaleY(28);
    Width := DesktopShortcutCheck.Width;
    Height := ScaleY(20);
    Caption := '&Launch LinkSteady now';
    Checked := True;
  end;
end;

procedure ApplyFinishChoices(DesktopShortcut, StartupAtLogin, LaunchNow: Boolean);
var
  ResultCode: Integer;
  ExePath, DataDir, LinkFile: String;
begin
  ExePath := ExpandConstant('{app}\LinkSteady.exe');
  if DesktopShortcut then begin
    LinkFile := CreateShellLink(ExpandConstant('{userdesktop}\LinkSteady.lnk'),
      'LinkSteady', ExePath, '', ExpandConstant('{app}'), ExePath, 0, 0);
  end;
  if StartupAtLogin then
    RegWriteStringValue(HKCU, RunKey, RunValueName, '"' + ExePath + '"')
  else
    RegDeleteValue(HKCU, RunKey, RunValueName);
  { Record the choice so the app's first run respects it instead of
    applying its own start-with-Windows default. }
  DataDir := ExpandConstant('{app}\data');
  ForceDirectories(DataDir);
  if StartupAtLogin then
    SaveStringToFile(DataDir + '\startup-choice', 'on', False)
  else
    SaveStringToFile(DataDir + '\startup-choice', 'off', False);
  if LaunchNow then
    Exec(ExePath, '', ExpandConstant('{app}'), SW_SHOWNORMAL, ewNoWait, ResultCode);
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if CurPageID = wpFinished then
    ApplyFinishChoices(DesktopShortcutCheck.Checked, StartupCheck.Checked,
                       LaunchNowCheck.Checked);
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if (CurStep = ssPostInstall) and WizardSilent() then
    ApplyFinishChoices(False, True, False);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then begin
    DeleteFile(ExpandConstant('{userdesktop}\LinkSteady.lnk'));
    if not RemoveInstalledStartup() then begin
      Log('Could not remove the installed LinkSteady startup entry.');
      SuppressibleMsgBox('Could not remove LinkSteady from startup. Turn off Start with Windows in LinkSteady, exit LinkSteady, and retry uninstall.',
                         mbError, MB_OK, IDOK);
      Abort;
    end;
  end;
end;
