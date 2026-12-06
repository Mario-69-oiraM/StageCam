; StageCam setup program (Inno Setup 6.3 or later).
;
; Build after `cmake --build build --config Release`:
;   iscc /DArch=x64   Installer\StageCam.iss     (or /DArch=arm64)
; Optional: /DAppVersion=1.2.3  /DBuildDir=path\to\Release  /DOutputDir=path
;
; Everything goes into C:\Program Files\StageCam — the folder the virtual camera's DLL must live in,
; because Windows' Frame Server service can't load it from a user folder. After copying the files,
; setup runs `StageCam.exe --install` to register the camera; uninstalling runs `--uninstall` first.

#ifndef Arch
  #define Arch "x64"
#endif
#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifndef BuildDir
  #define BuildDir "..\build\Release"
#endif
#ifndef OutputDir
  #define OutputDir "..\build\installer"
#endif

#if Arch == "arm64"
  #define ArchAllowed "arm64"
#else
  #define ArchAllowed "x64os"
#endif

[Setup]
AppId={{6C1C3E1E-8B0B-4C6B-9C3B-5D1C2B7A9E41}
AppName=StageCam
AppVersion={#AppVersion}
AppVerName=StageCam {#AppVersion}
AppPublisher=StageCam
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\StageCam
; The camera DLL has to be in Program Files\StageCam, so the folder isn't negotiable.
DisableDirPage=yes
DefaultGroupName=StageCam
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed={#ArchAllowed}
ArchitecturesInstallIn64BitMode={#ArchAllowed}
; Windows 11: the virtual-camera API (MFCreateVirtualCamera) doesn't exist on Windows 10.
MinVersion=10.0.22000
; Close a running StageCam before replacing its files.
AppMutex=StageCamSingleInstance
CloseApplications=yes
RestartApplications=no
SetupIconFile=..\App\StageCam.ico
UninstallDisplayIcon={app}\StageCam.exe
UninstallDisplayName=StageCam
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
OutputDir={#OutputDir}
OutputBaseFilename=StageCam-{#AppVersion}-Setup-{#Arch}

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "startup"; Description: "Start StageCam when I sign in"; GroupDescription: "Startup:"; Flags: unchecked

[Files]
Source: "{#BuildDir}\StageCam.exe"; DestDir: "{app}"; Flags: ignoreversion
; The Frame Server may have the camera DLL loaded while a meeting app uses the camera:
; replace it at the next restart if so.
Source: "{#BuildDir}\StageCamSource.dll"; DestDir: "{app}"; Flags: ignoreversion restartreplace uninsrestartdelete
Source: "{#BuildDir}\onnxruntime.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\onnxruntime_providers_shared.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\DirectML.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\models\*"; DestDir: "{app}\models"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{autoprograms}\StageCam"; Filename: "{app}\StageCam.exe"
Name: "{autodesktop}\StageCam"; Filename: "{app}\StageCam.exe"; Tasks: desktopicon

[Registry]
Root: HKA; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "StageCam"; \
    ValueData: """{app}\StageCam.exe"""; Flags: uninsdeletevalue; Tasks: startup

[Run]
Filename: "{app}\StageCam.exe"; Description: "{cm:LaunchProgram,StageCam}"; \
    Flags: postinstall nowait skipifsilent runasoriginaluser

[UninstallRun]
Filename: "{app}\StageCam.exe"; Parameters: "--uninstall"; RunOnceId: "RemoveCamera"; Flags: runhidden waituntilterminated

[Code]
// After the files are in place, register the virtual camera. `StageCam.exe --install` exits with an
// HRESULT; on failure, say so (StageCam's own Install button can retry later).
procedure CurStepChanged(CurStep: TSetupStep);
var
  ResultCode: Integer;
begin
  if CurStep <> ssPostInstall then Exit;
  WizardForm.StatusLabel.Caption := 'Setting up the StageCam camera...';
  if not Exec(ExpandConstant('{app}\StageCam.exe'), '--install', '', SW_HIDE, ewWaitUntilTerminated, ResultCode) then
    ResultCode := -1;
  if ResultCode <> 0 then
    SuppressibleMsgBox('StageCam was installed, but its camera could not be set up (error 0x' +
      Format('%.8x', [ResultCode]) + ').' + #13#10#13#10 +
      'Open StageCam and click Install to try again. If it keeps failing, restart Windows first.',
      mbError, MB_OK, IDOK);
end;
