; The installer, for Inno Setup 6. scripts/build-desktop-app.sh runs it:
;   ISCC /DVersion=1.2.3 /DFrom=<the folder of what is to be installed> /O<folder> /F<name> fpvdroid.iss
;
; For the user who runs it alone, so with no administrator's rights. They are asked for once, for the adapter's driver
; (fpvdroid_driver.exe): at the end of the installation where its box is ticked, else by the app's button. The driver
; stays until it is given back: by the Start menu's entry for that, in the app, or as this is uninstalled.

; (what a newer version knows this one by: never another)
#define Id "{6C3D8B0E-6B52-4E0F-9A55-6E1B5B0E7C41}"

[Setup]
AppId={{#Id}
AppName=fpvDROID
AppVersion={#Version}
AppVerName=fpvDROID {#Version}
VersionInfoVersion={#Version}
AppPublisher=fpvDROID
AppPublisherURL=https://github.com/Auburn/fpvDROID
AppSupportURL=https://github.com/Auburn/fpvDROID/issues
AppUpdatesURL=https://github.com/Auburn/fpvDROID/releases/latest
; (there while the app runs: shell/one_app_win.cpp. The user is asked to close it first, and no clip is cut off)
AppMutex=Local\fpvdroid.running
PrivilegesRequired=lowest
; (Windows on ARM would run it, but takes no driver that Microsoft has not signed)
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0
DefaultDirName={autopf}\fpvDROID
DisableProgramGroupPage=yes
DisableDirPage=auto
SetupIconFile=fpvdroid.ico
UninstallDisplayIcon={app}\fpvdroid.exe
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "adapter"; GroupDescription: "The adapter:"; Description: "Set up my adapter for fpvDROID. It then stops working for Wi-Fi, and so does every other adapter of its kind on this PC. You can reset the adapter back to the default Wi-Fi driver from within fpvDROID."; Check: AsksForAdapter
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked

[Files]
Source: "{#From}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{autoprograms}\fpvDROID"; Filename: "{app}\fpvdroid.exe"
; (shell/give_back.h. With "fpvDROID" in its name, a search for that finds it)
Name: "{autoprograms}\Give the adapter back to Wi-Fi (fpvDROID)"; Filename: "{app}\fpvdroid.exe"; Parameters: "--give-back"; Comment: "Removes fpvDROID's driver for the adapter"
Name: "{autodesktop}\fpvDROID"; Filename: "{app}\fpvdroid.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\fpvdroid.exe"; Description: "{cm:LaunchProgram,fpvDROID}"; Flags: nowait postinstall skipifsilent

[Code]
const
  { The driver program's exit codes (driver/install.h, Exit) }
  Done = 0;
  Refused = 3;
  RestartNeeded = 5;
  OthersLeft = 6;
  { Windows': the user said No to its question }
  Cancelled = 1223;

var
  FirstTime: Boolean;

{ Whether Windows has the driver package (driver/fpvdroid_winusb.inf) that the set-up puts there. By its folder: Windows
  has files with such names too, which may outlive it. }
function DriverIsThere: Boolean;
var
  Found: TFindRec;
begin
  Result := False;
  if not FindFirst(ExpandConstant('{sys}\DriverStore\FileRepository\fpvdroid_winusb.inf_*'), Found) then
    exit;
  try
    repeat
      Result := Found.Attributes and FILE_ATTRIBUTE_DIRECTORY <> 0;
    until Result or not FindNext(Found);
  finally
    FindClose(Found);
  end;
end;

{ The box is there at the first installation alone. An update asks nothing: the driver is in place, or whoever said no or
  gave the adapter back since did so on purpose, and the app has a button for it. }
function InitializeSetup: Boolean;
begin
  FirstTime := not RegKeyExists(HKA, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{#Id}_is1') and
    not DriverIsThere;
  Result := True;
end;

function AsksForAdapter: Boolean;
begin
  Result := FirstTime;
end;

{ By the shell: the program asks for an administrator's rights, which starting it by itself does not get it. False: Code
  says why it did not start, else how it ended. }
function RunDriver(Command: String; var Code: Integer): Boolean;
begin
  Result := ShellExec('', ExpandConstant('{app}\fpvdroid_driver.exe'), Command, '', SW_HIDE, ewWaitUntilTerminated, Code);
end;

procedure SetUpAdapter;
var
  Code: Integer;
  Why: String;
begin
  WizardForm.StatusLabel.Caption := 'Setting up the adapter. Allow it when Windows asks...';
  WizardForm.FilenameLabel.Caption := '';
  WizardForm.ProgressGauge.Style := npbstMarquee;
  if RunDriver('install', Code) then
    case Code of
      Done: exit;
      RestartNeeded:
        begin
          MsgBox('Restart the PC to finish setting up the adapter.', mbInformation, MB_OK);
          exit;
        end;
      Refused: Why := 'this PC is on a network through it. Disconnect it from the Wi-Fi first.';
    else
      Why := 'Windows did not take the driver.';
    end
  else if Code = Cancelled then
    Why := 'it was not allowed.'
  else
    Why := SysErrorMessage(Code);
  MsgBox('fpvDROID is installed, but the adapter was not set up: ' + Why + #13#10#13#10 +
    'To do it later, start fpvDROID, plug the adapter in and press Install driver.', mbInformation, MB_OK);
end;

procedure CurStepChanged(Step: TSetupStep);
begin
  { A silent installation leaves the adapter alone: nobody is there to be asked, by this or by Windows. }
  if (Step = ssPostInstall) and WizardIsTaskSelected('adapter') and not WizardSilent then
    SetUpAdapter;
end;

procedure CurUninstallStepChanged(Step: TUninstallStep);
var
  Code: Integer;
begin
  { A silent uninstall leaves the driver: nobody is there to be asked, by this or by Windows. }
  if (Step <> usUninstall) or UninstallSilent or not DriverIsThere then
    exit;
  if MsgBox('Give the adapter back to Wi-Fi?' + #13#10#13#10 +
      'fpvDROID gave it another driver. Yes takes that away again, so that Windows can use the adapter for Wi-Fi. ' +
      'Windows asks for your permission first.', mbConfirmation, MB_YESNO) <> IDYES then
    exit;
  if not RunDriver('remove', Code) or ((Code <> Done) and (Code <> RestartNeeded) and (Code <> OthersLeft)) then
    MsgBox('The adapter was not given back. To do it later: open Device Manager, right-click the adapter ' +
      '(its name ends in "(fpvDROID)"), choose Uninstall device, tick the box that removes the driver, and plug the ' +
      'adapter in again.', mbInformation, MB_OK)
  else if Code = RestartNeeded then
    MsgBox('Restart the PC to finish giving the adapter back to Wi-Fi.', mbInformation, MB_OK)
  else if Code = OthersLeft then
    MsgBox('fpvDROID''s driver is gone. Another program''s driver for the adapter (Zadig''s or Play RX''s) is still on ' +
      'this PC, and the adapter may get that one when it is plugged in again. If it doesn''t work for Wi-Fi then, open ' +
      'Device Manager, right-click the adapter, choose Uninstall device, tick the box that removes the driver, and ' +
      'plug the adapter in again. Do that once more if it still doesn''t.', mbInformation, MB_OK);
end;
