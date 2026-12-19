@echo off
setlocal
where cmake >nul 2>nul || (echo ERRO: instale CMake e adicione ao PATH.& exit /b 1)
if "%OBS_CMAKE_PREFIX_PATH%"=="" (
  echo Defina OBS_CMAKE_PREFIX_PATH apontando para a pasta que contem libobsConfig.cmake.
  echo Exemplo: set OBS_CMAKE_PREFIX_PATH=C:\OBS-SDK\lib\cmake
  exit /b 1
)
cmake -S . -B build -A x64 -DCMAKE_PREFIX_PATH="%OBS_CMAKE_PREFIX_PATH%"
if errorlevel 1 exit /b 1
cmake --build build --config Release
if errorlevel 1 exit /b 1
echo Build concluido. DLL esperada: build\Release\conexao-smart-fwbe02.dll
endlocal
