#define AppName "Conexão Smart Meter para OBS"
#define AppVersion "1.0.0"
#define AppPublisher "Conexão Smart"

[Setup]
AppId={{A9D3C6B1-8F2E-4E6D-9C41-5A7E3B2F1098}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher={#AppPublisher}
DefaultDirName={autopf}\obs-studio
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
OutputDir=Output
OutputBaseFilename=ConexaoSmartMeter-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=admin
ArchitecturesInstallIn64BitMode=x64
UninstallDisplayIcon={app}\bin\64bit\obs64.exe

[Languages]
Name: "brazilian Portuguese"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"

[Files]
Source: "release\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Run]
Filename: "{app}\bin\64bit\obs64.exe"; Description: "Abrir o OBS Studio"; Flags: postinstall nowait skipifsilent unchecked
