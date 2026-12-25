@echo off
rem Kullanim: build.bat [derleme klasoru]
setlocal
set "VSW=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`call "%VSW%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR ( echo Visual Studio C++ araclari bulunamadi. & exit /b 1 )
set "B=%~1"
if not defined B set "B=%~dp0build"
rem Ninja yollari UTF-8 okur, cl ise konsolun kod sayfasiyla yazar: klasor adinda Turkce harf varsa her sey bastan derlenirdi
for /f "tokens=2 delims=:." %%c in ('chcp') do set "KS=%%c"
chcp 65001 >nul
set "SONUC=0"
call :derle vcvars64.bat "%~dp0." "%B%" %NESTER_CMAKE_ARGS%
rem Hata ayiklayicinin yardimcisi calistirilan programla ayni bitte olur: ikisi de derlenir
if "%SONUC%"=="0" call :derle vcvars64.bat "%~dp0ayikla" "%B%\ayikla64" "-DNESTER_BIN=%B:\=/%/bin"
if "%SONUC%"=="0" call :derle vcvarsamd64_x86.bat "%~dp0ayikla" "%B%\ayikla32" "-DNESTER_BIN=%B:\=/%/bin"
if defined KS chcp %KS% >nul
if not "%SONUC%"=="0" exit /b 1
echo Hazir: %B%\bin
exit /b 0

:derle
setlocal
call "%VSDIR%\VC\Auxiliary\Build\%~1" >nul 2>nul
ver >nul
if not exist "%~3\build.ninja" cmake -S "%~2" -B "%~3" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo %4 %5 %6 %7
if not errorlevel 1 cmake --build "%~3"
endlocal & set "SONUC=%ERRORLEVEL%"
exit /b
