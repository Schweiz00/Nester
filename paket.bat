@echo off
rem Kullanim: paket.bat [derleme klasoru]
rem Derler; sonra <derleme klasoru>\paket icine Nester klasorunu, Nester.zip'i ve Nester-Kur.exe'yi koyar
setlocal
set "B=%~1"
if not defined B set "B=%~dp0build"
call "%~dp0build.bat" "%B%"
if errorlevel 1 exit /b 1
set "VSW=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`call "%VSW%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cmake "-DBIN=%B:\=/%/bin" "-DCIK=%B:\=/%/paket" -P "%~dp0kur\paket.cmake"
exit /b %ERRORLEVEL%
