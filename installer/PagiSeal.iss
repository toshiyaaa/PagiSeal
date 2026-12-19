; PagiSeal のインストーラー（Inno Setup 6）。scripts\windows\package.ps1 から作る。
; /DAppVersion=… /DStageDir=… /DOutputDir=… 署名するときは /DSign と /Spagisealsign=… を受け取る

#ifndef AppVersion
  #error AppVersion がありません。scripts\windows\package.ps1 から作ってください
#endif

#define AppName "PagiSeal"
#define AppPublisher "Fukuoka Shimin Hall Service, Inc."
#define AppExeName "pagiseal.exe"

[Setup]
AppId={{7E3C5A14-92BD-4D0F-8B61-0F4AC2D7E935}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
AppCopyright=Copyright (C) 2026 TOSHIYA INOUE
VersionInfoVersion={#AppVersion}
VersionInfoCompany={#AppPublisher}
VersionInfoDescription={#AppName} Setup
DefaultDirName={autopf}\{#AppName}
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\{#AppExeName}
UninstallDisplayName={#AppName}
#ifdef Arm64
ArchitecturesAllowed=arm64
ArchitecturesInstallIn64BitMode=arm64
OutputBaseFilename=PagiSeal-{#AppVersion}-arm64-Setup
#else
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputBaseFilename=PagiSeal-{#AppVersion}-Setup
#endif
MinVersion=10.0.22000
PrivilegesRequired=admin
LicenseFile={#StageDir}\licenses\LICENSE.txt
OutputDir={#OutputDir}
SetupIconFile=..\assets\icon\pagiseal.ico
SolidCompression=yes
Compression=lzma2/ultra64
WizardStyle=modern
CloseApplications=yes
ChangesAssociations=yes
#ifdef Sign
SignTool=pagisealsign
SignedUninstaller=yes
#endif

[Languages]
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

; 前の版にだけあった部品が残らないようにする
[InstallDelete]
Type: files; Name: "{app}\*.dll"
Type: filesandordirs; Name: "{app}\plugins"
Type: filesandordirs; Name: "{app}\licenses"
Type: filesandordirs; Name: "{app}\manual"

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExeName}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExeName}"; Tasks: desktopicon

; PDF の右クリックの［プログラムから開く］に出す。いつも使うアプリは変えない
[Registry]
Root: HKA; Subkey: "Software\Classes\PagiSeal.pdf"; ValueType: string; ValueData: "PDF 文書"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\PagiSeal.pdf\DefaultIcon"; ValueType: string; ValueData: "{app}\{#AppExeName},0"
Root: HKA; Subkey: "Software\Classes\PagiSeal.pdf\shell\open\command"; ValueType: string; ValueData: """{app}\{#AppExeName}"" ""%1"""
Root: HKA; Subkey: "Software\Classes\.pdf\OpenWithProgids"; ValueType: string; ValueName: "PagiSeal.pdf"; ValueData: ""; Flags: uninsdeletevalue

[Run]
Filename: "{app}\{#AppExeName}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent
