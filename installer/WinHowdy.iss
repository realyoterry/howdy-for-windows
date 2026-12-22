; WinHowdy Inno Setup Installer Script
; Compiles into a single standalone WinHowdy-Setup-x64.exe

#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif

#ifndef StageDir
  #define StageDir "..\dist\WinHowdy-win-x64"
#endif

#ifndef OutputDir
  #define OutputDir "..\dist"
#endif

#define AppName "WinHowdy"
#define AppPublisher "WinHowdy Contributors"
#define AppURL "https://github.com/realyoterry/howdy-for-windows"
#define AppExeName "WinHowdyUI.exe"
#define Clsid "{{A7C8E4B2-5F19-4D3A-9C61-2B8E4F7D0A15}"

[Setup]
AppId={{A7C8E4B2-5F19-4D3A-9C61-2B8E4F7D0A15}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppURL}
AppSupportURL={#AppURL}/issues
AppUpdatesURL={#AppURL}/releases
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
PrivilegesRequired=admin
OutputDir={#OutputDir}
OutputBaseFilename=WinHowdy-Setup-x64
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
UninstallDisplayName={#AppName} RGB Face Unlock
UninstallDisplayIcon={app}\{#AppExeName}
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Dirs]
Name: "{commonappdata}\{#AppName}"; Permissions: system-full admins-full users-modify

[Files]
Source: "{#StageDir}\WinHowdyCP.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\WinHowdyUI.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\WinHowdyCLI.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\onnxruntime.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\models\yunet.onnx"; DestDir: "{app}\models"; Flags: ignoreversion
Source: "{#StageDir}\models\sface.onnx"; DestDir: "{app}\models"; Flags: ignoreversion
Source: "{#StageDir}\scripts\Install.ps1"; DestDir: "{app}\scripts"; Flags: ignoreversion
Source: "{#StageDir}\scripts\Uninstall.ps1"; DestDir: "{app}\scripts"; Flags: ignoreversion

[Registry]
; Register Windows Credential Provider V2
Root: HKLM64; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\{#Clsid}"; ValueType: string; ValueName: ""; ValueData: "WinHowdy Face Unlock Provider"; Flags: uninsdeletekey
; Register COM CLSID pointing to installed WinHowdyCP.dll
Root: HKLM64; Subkey: "SOFTWARE\Classes\CLSID\{#Clsid}"; ValueType: string; ValueName: ""; ValueData: "WinHowdy Face Unlock Provider"; Flags: uninsdeletekey
Root: HKLM64; Subkey: "SOFTWARE\Classes\CLSID\{#Clsid}\InprocServer32"; ValueType: string; ValueName: ""; ValueData: "{app}\WinHowdyCP.dll"; Flags: uninsdeletekey
Root: HKLM64; Subkey: "SOFTWARE\Classes\CLSID\{#Clsid}\InprocServer32"; ValueType: string; ValueName: "ThreadingModel"; ValueData: "Apartment"; Flags: uninsdeletekey

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExeName}"; WorkingDir: "{app}"; Comment: "WinHowdy RGB Face Unlock Manager"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExeName}"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#AppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(AppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent

[Code]
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  DataDir: String;
begin
  if CurUninstallStep = usPostUninstall then
  begin
    DataDir := ExpandConstant('{commonappdata}\{#AppName}');
    if DirExists(DataDir) then
    begin
      if MsgBox('Do you also want to delete your enrolled face profiles, settings, and encrypted Windows password vault?',
                mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
      begin
        DelTree(DataDir, True, True, True);
      end;
    end;
  end;
end;
