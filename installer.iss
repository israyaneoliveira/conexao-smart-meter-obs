#define AppName "Conexão Smart Meter para OBS"
#define AppVersion "1.0.4"
#define AppPublisher "Conexão Smart"

[Setup]
AppId={{A9D3C6B1-8F2E-4E6D-9C41-5A7E3B2F1098}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher={#AppPublisher}
DefaultDirName={commonappdata}\obs-studio\plugins\conexao-smart-meter
DisableProgramGroupPage=yes
Uninstallable=yes
OutputDir=Output
OutputBaseFilename=ConexaoSmartMeter-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=admin
ArchitecturesInstallIn64BitMode=x64

[Languages]
Name: "brazilianportuguese"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"

[Files]
Source: "release\conexao-smart-meter\bin\64bit\conexao-smart-meter.dll"; DestDir: "{app}\bin\64bit"; Flags: ignoreversion

[Code]
procedure CurStepChanged(CurStep: TSetupStep);
var
  DllPath: String;
  ResultCode: Integer;
begin
  if CurStep = ssPostInstall then
  begin
    DllPath := ExpandConstant('{app}\bin\64bit\conexao-smart-meter.dll');
    if FileExists(DllPath) then
      Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
        '-NoProfile -ExecutionPolicy Bypass -Command "Unblock-File -LiteralPath ''' + DllPath + '''"',
        '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  end;
end;
