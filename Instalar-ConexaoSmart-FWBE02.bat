@echo off
setlocal EnableExtensions
 title Instalador Conexao Smart FW-BE02

net session >nul 2>&1
if %errorlevel% neq 0 (
 echo Solicitando permissao de administrador...
 powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
 exit /b
)

set "OBS=%ProgramFiles%\obs-studio"
set "DLLSRC=%~dp0conexao-smart-fwbe02\bin\64bit\conexao-smart-fwbe02.dll"
set "LOCALESRC=%~dp0data\obs-plugins\conexao-smart-fwbe02\locale\pt-BR.ini"
set "DLLDIR=%OBS%\obs-plugins\64bit"
set "DLLDST=%DLLDIR%\conexao-smart-fwbe02.dll"
set "LOCALEDIR=%OBS%\data\obs-plugins\conexao-smart-fwbe02\locale"
set "LOCALEDST=%LOCALEDIR%\pt-BR.ini"

if not exist "%~dp0ConexaoSmart-FWBE02-Setup.exe" (
 echo ERRO: instalador base nao encontrado.
 pause
 exit /b 1
)
if not exist "%DLLSRC%" (
 echo ERRO: DLL nao encontrada no pacote.
 pause
 exit /b 1
)
if not exist "%OBS%" (
 echo ERRO: OBS Studio nao encontrado em "%OBS%".
 echo Instale o OBS Studio no caminho padrao ou ajuste o caminho no arquivo BAT.
 pause
 exit /b 1
)

echo Feche o OBS antes de continuar.
pause
start /wait "" "%~dp0ConexaoSmart-FWBE02-Setup.exe"
if not exist "%DLLDIR%" mkdir "%DLLDIR%"
if exist "%DLLDST%" copy /y "%DLLDST%" "%DLLDST%.backup" >nul
copy /y "%DLLSRC%" "%DLLDST%" >nul
if errorlevel 1 (
 echo ERRO ao copiar a DLL.
 pause
 exit /b 1
)
if exist "%LOCALESRC%" (
 if not exist "%LOCALEDIR%" mkdir "%LOCALEDIR%"
 copy /y "%LOCALESRC%" "%LOCALEDST%" >nul
)
echo.
echo Instalacao concluida. Abra o OBS e verifique a fonte FW-BE02.
echo Backup da DLL anterior: %DLLDST%.backup
pause
