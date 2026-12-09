@echo off
chcp 65001 >nul
title Instalador - Conexão Smart Meter OBS
set "DLL=conexao-smart-meter.dll"
set "ORIGEM=%~dp0release\conexao-smart-meter\bin\64bit\%DLL%"
if not exist "%ORIGEM%" set "ORIGEM=%~dp0%DLL%"

echo ============================================
echo   CONEXAO SMART METER - INSTALADOR OBS 33
echo ============================================
echo.
if not exist "%ORIGEM%" (
  echo [ERRO] DLL nao encontrada.
  echo Compile o projeto ou coloque %DLL% ao lado deste BAT.
  pause
  exit /b 1
)
if defined OBS_PLUGINS_PATH (
  set "DEST=%OBS_PLUGINS_PATH%\conexao-smart-meter"
) else (
  set "DEST=%ProgramData%\obs-studio\plugins\conexao-smart-meter"
)
set "DESTBIN=%DEST%\bin\64bit"
if not exist "%DESTBIN%" mkdir "%DESTBIN%" 2>nul
copy /Y "%ORIGEM%" "%DESTBIN%\%DLL%" >nul
if not exist "%DESTBIN%\%DLL%" (
  set "DEST=%APPDATA%\obs-studio\plugins\conexao-smart-meter"
  set "DESTBIN=%DEST%\bin\64bit"
  if not exist "%DESTBIN%" mkdir "%DESTBIN%" 2>nul
  copy /Y "%ORIGEM%" "%DESTBIN%\%DLL%" >nul
)
if not exist "%DESTBIN%\%DLL%" (
  echo [ERRO] Nao foi possivel instalar a DLL. Execute como administrador.
  pause
  exit /b 1
)
powershell -NoProfile -Command "Unblock-File -LiteralPath '%DESTBIN%\%DLL%'" >nul 2>nul
echo [OK] Plugin instalado em:
echo %DESTBIN%\%DLL%
echo.
tasklist /FI "IMAGENAME eq obs64.exe" 2>nul | find /I "obs64.exe" >nul
if not errorlevel 1 (
  echo Feche completamente e abra novamente o OBS Studio.
) else (
  echo Pode abrir o OBS Studio.
)
pause
