#define AppName "Conexão Smart Meter para OBS"
#define AppVersion "1.0.6"
#define AppPublisher "Conexão Smart"
#define PluginFolder "conexao-smart-meter"

[Setup]
AppId={{A9D3C6B1-8F2E-4E6D-9C41-5A7E3B2F1098}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher={#AppPublisher}
; Instalação padrão de plugins do OBS para todos os usuários.
DefaultDirName={commonappdata}\obs-studio\plugins
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
Uninstallable=yes
OutputDir=Output
OutputBaseFilename=ConexaoSmartMeter-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=admin
ArchitecturesInstallIn64BitMode=x64
CloseApplications=yes
RestartApplications=no
UninstallDisplayIcon={app}\{#PluginFolder}\bin\64bit\conexao-smart-meter.dll

[Languages]
Name: "brazilianportuguese"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"

[Files]
Source: "release\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Code]
procedure RemoveOldPluginCopies;
var
  Root: string;
begin
  { Remove apenas arquivos/pastas pertencentes a este plugin. }
  Root := ExpandConstant('{commonappdata}\obs-studio\plugins\conexao-smart-meter');
  if DirExists(Root) then DelTree(Root, True, True, True);

  Root := ExpandConstant('{userappdata}\obs-studio\plugins\conexao-smart-meter');
  if DirExists(Root) then DelTree(Root, True, True, True);

  Root := ExpandConstant('{commonpf}\obs-studio\conexao-smart-meter');
  if DirExists(Root) then DelTree(Root, True, True, True);

  Root := ExpandConstant('{commonpf}\obs-studio\obs-plugins\64bit\conexao-smart-meter.dll');
  if FileExists(Root) then DeleteFile(Root);

  Root := ExpandConstant('{commonpf}\obs-studio\data\obs-plugins\conexao-smart-meter');
  if DirExists(Root) then DelTree(Root, True, True, True);

  Root := ExpandConstant('{commonpf}\obs-studio\obs-plugins\64bit\conexao-smart-meter.dll');
  if FileExists(Root) then DeleteFile(Root);

  Root := ExpandConstant('{commonpf}\obs-studio\data\obs-plugins\conexao-smart-meter.dll');
  if FileExists(Root) then DeleteFile(Root);
end;

function InitializeSetup(): Boolean;
begin
  Result := True;
  if MsgBox('A instalação irá remover somente cópias antigas do plugin Conexão Smart Meter em locais conhecidos do OBS e instalar a nova versão. Suas cenas e configurações do OBS não serão apagadas.' + #13#10 + #13#10 + 'Feche o OBS Studio antes de continuar. Deseja prosseguir?', mbConfirmation, MB_YESNO) = IDNO then
    Result := False;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssInstall then
    RemoveOldPluginCopies;
end;

[Run]
Filename: "{commonpf}\obs-studio\bin\64bit\obs64.exe"; Description: "Abrir o OBS Studio"; Flags: postinstall nowait skipifsilent unchecked
