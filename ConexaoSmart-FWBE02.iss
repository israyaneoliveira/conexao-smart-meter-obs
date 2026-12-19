#define AppName "Conexão Smart FW-BE02 para OBS"
#define AppVersion "1.0.1"
#define AppPublisher "Conexão Smart"

[Setup]
AppId={{C7A6E42D-51F9-4D7C-9B82-2D8A7FBE0202}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher={#AppPublisher}
DefaultDirName={autopf}\obs-studio
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
OutputDir=Output
OutputBaseFilename=ConexaoSmart-FWBE02-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=admin
ArchitecturesInstallIn64BitMode=x64

[Languages]
Name: "brazilian Portuguese"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"

[Files]
Source: "..\release\conexao-smart-fwbe02\bin\64bit\conexao-smart-fwbe02.dll"; DestDir: "{app}\obs-plugins\64bit"; Flags: ignoreversion
Source: "..\release\data\obs-plugins\conexao-smart-fwbe02\locale\pt-BR.ini"; DestDir: "{app}\data\obs-plugins\conexao-smart-fwbe02\locale"; Flags: ignoreversion

[Run]
Filename: "{app}\bin\64bit\obs64.exe"; Description: "Abrir o OBS Studio"; Flags: postinstall nowait skipifsilent unchecked
