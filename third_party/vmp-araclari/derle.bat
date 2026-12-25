@echo off
rem VMProtect araclarini kaynaktan derler: build-vmp\bin altina NoVmp.exe, VMPAttack.exe, VMPDump.exe, vmpfix.exe
rem (Mergen: LLVM 18 gerekir, LLVM_DIR tanimliysa o da derlenir).
rem Araclar ve bagimliliklari (capstone, keystone, VTIL, Zydis...) sabit commitleriyle _bag altina bir kez sig cekilir,
rem Neshter icin yapilan degisiklikler yanlarindaki .patch dosyalarindan uygulanir; derleme agsiz yapilir.
rem Kullanim: derle.bat [depo koku]
setlocal
chcp 65001 >nul
set "KOK=%~1"
if "%KOK%"=="" set "KOK=%~dp0..\.."
rem MSVC'nin kitaplik araci yanit dosyasini ANSI okur: kaynak dizini disindaki dosyalarin nesne adlari tam yolu tasir ve
rem yoldaki Turkce harf bozulur. Derleme ASCII bir baglanti noktasi (junction) uzerinden yapilir, sonunda kaldirilir
set "KISA=%TEMP%\nester-vmp-kok"
if exist "%KISA%" rmdir "%KISA%"
mklink /J "%KISA%" "%KOK%" >nul || (echo baglanti noktasi kurulamadi: %KISA% & exit /b 1)
call :ana "%KISA%"
set SON=%errorlevel%
rmdir "%KISA%"
exit /b %SON%

:ana
set "KOK=%~1"
set "KAY=%KOK%\third_party\vmp-araclari"
set "BAG=%KAY%\_bag"
set "DER=%KOK%\build-vmp"
set "BIN=%DER%\bin"
set "VSW=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`call "%VSW%" -latest -products * -property installationPath`) do set "VSDIR=%%i"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
if not exist "%BIN%" mkdir "%BIN%"
set HATA=0

rem Araclarin kendisi
call :cek NoVmp https://github.com/can1357/NoVmp 6c23c9a335f70e8d5ed6299668fd802f2314c896
call :cek NoVmp\VTIL-Core https://github.com/vtil-project/VTIL-Core 25861ca20e93b48cae746292e1a1108bbd5ee09c
call :cek NoVmp\linux-pe https://github.com/can1357/linux-pe 30aae563eda7c6808ed4a376abee6bfd1a46f00a
call :cek vmpattack https://github.com/0xnobody/vmpattack 74945ac3e05cbcfec549abde72a7667fd92a76cc
call :cek vmpdump https://github.com/0xnobody/vmpdump 386801754de5e65a6b31d5a6549b9d8851d7c983
call :cek vmpfix https://github.com/archercreat/vmpfix 5ccc6bd40be3928a755d14a7f8204b646074c552
call :cek vmpfix\Blackbone https://github.com/DarthTon/Blackbone a672509b5458efeb68f65436259b96fa8cd4dcfc
rem Hazir derlenmis surucu gerekmez
if exist "%BAG%\vmpfix\Blackbone\src\BlackBoneDrv\bin" rmdir /s /q "%BAG%\vmpfix\Blackbone\src\BlackBoneDrv\bin"
if defined LLVM_DIR (
  call :cek Mergen https://github.com/NaC-L/Mergen 199805706ac00e156cc7e2a53ccc647c380f1786
  call :cek Mergen\linux-pe https://github.com/can1357/linux-pe 58249d9aea44c4f52eb1c4350d936545217ee5e3
)
rem NoVmp'in VTIL-Core'u (2021) ile VMPDump ve VMPAttack'in VTIL-Core'u (2020) icin
call :cek capstone-d71c95b https://github.com/capstone-engine/capstone d71c95b09b1fa478c0ab9294b07fd6f2efaa1b31
call :cek keystone-e154785 https://github.com/keystone-engine/keystone e1547852d9accb9460573eb156fc81645b8e1871
call :cek keystone-mrexodia https://github.com/mrexodia/keystone 3ec775081f3936b31f66681a8615d217d0253944
rem VMPDump ve VMPAttack: 2020 VTIL-Core (VMPAttack guncel VTIL-Core ile derlenmiyor: bolum arayuzu degisti)
call :cek VTIL-NativeLifters https://github.com/vtil-project/VTIL-NativeLifters 39e9da9966790d9e117de6af927ef9abb7e7519e
call :cek VTIL-NativeLifters\Dependencies\VTIL-Core https://github.com/vtil-project/VTIL-Core ccd1969997980a1406b5fb527c01ba2fcc15cf49
rem vmpfix
call :cek argparse https://github.com/p-ranav/argparse b0cb28ab177cdbd19d439c02cdc217bdfc508ba9
call :cek linux-pe https://github.com/can1357/linux-pe ce24224dc0f52b2073a28437abd8a8faddbb111a
call :cek zydis https://github.com/zyantific/zydis 9fc98de2e5f7e963dfaf972dcbb51bd316e04f9e
call :cek zydis\dependencies\zycore https://github.com/zyantific/zycore-c 3f2632903fa3573ab135aae5676fb91bb06ffff6
if %HATA% neq 0 exit /b %HATA%
rem CMake 4, capstone ve keystone'un istedigi eski politika davranislarini (CMP0048/CMP0051 OLD) artik tanimiyor: o satirlar kapatilir
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-ChildItem -LiteralPath $env:BAG -Recurse -Filter CMakeLists.txt | ForEach-Object { $t = [IO.File]::ReadAllText($_.FullName); $n = [regex]::Replace($t, '(?m)^(\s*)cmake_policy\s*\(\s*SET\s+CMP00(48|51)\s+OLD\s*\)', '$1# cmake_policy(SET CMP00$2 OLD)'); if ($n -ne $t) { [IO.File]::WriteAllText($_.FullName, $n) } }"

set "AGSIZ=-DFETCHCONTENT_FULLY_DISCONNECTED=ON"
call :bir NoVmp "%BAG%\NoVmp" NoVmp.exe "%AGSIZ% -DFETCHCONTENT_SOURCE_DIR_CAPSTONE=%BAG%\capstone-d71c95b -DFETCHCONTENT_SOURCE_DIR_KEYSTONE=%BAG%\keystone-e154785"
call :bir VMPAttack "%BAG%\vmpattack" VMPAttack.exe "%AGSIZ% -DFETCHCONTENT_SOURCE_DIR_VTIL-CORE=%BAG%\VTIL-NativeLifters\Dependencies\VTIL-Core -DFETCHCONTENT_SOURCE_DIR_CAPSTONE=%BAG%\capstone-d71c95b -DFETCHCONTENT_SOURCE_DIR_KEYSTONE=%BAG%\keystone-mrexodia"
call :bir VMPDump "%BAG%\vmpdump" VMPDump.exe "%AGSIZ% -DFETCHCONTENT_SOURCE_DIR_VTIL-NATIVELIFTERS=%BAG%\VTIL-NativeLifters -DFETCHCONTENT_SOURCE_DIR_CAPSTONE=%BAG%\capstone-d71c95b -DFETCHCONTENT_SOURCE_DIR_KEYSTONE=%BAG%\keystone-mrexodia"
call :bir vmpfix "%BAG%\vmpfix" vmpfix.exe "%AGSIZ% -DFETCHCONTENT_SOURCE_DIR_ARGPARSE=%BAG%\argparse -DFETCHCONTENT_SOURCE_DIR_LINUX-PE=%BAG%\linux-pe -DFETCHCONTENT_SOURCE_DIR_ZYDIS=%BAG%\zydis -DCMKR_SKIP_GENERATION=ON"
if defined LLVM_DIR (
  call :bir Mergen "%BAG%\Mergen" lifter.exe "-DLLVM_DIR=%LLVM_DIR%"
) else (
  echo Mergen: LLVM_DIR tanimli degil, atlandi
)
exit /b %HATA%

:cek
rem %1 klasor (_bag altinda), %2 depo, %3 commit: yalniz o commit sig cekilir
if exist "%BAG%\%~1\.git" (
  git -C "%BAG%\%~1" cat-file -e %3 2>nul && exit /b 0
)
echo --- %1 cekiliyor
if not exist "%BAG%\%~1" mkdir "%BAG%\%~1"
git -C "%BAG%\%~1" init -q
git -C "%BAG%\%~1" remote remove origin 2>nul
git -C "%BAG%\%~1" remote add origin %2
git -C "%BAG%\%~1" fetch -q --depth 1 origin %3
if errorlevel 1 (
  echo %1: cekilemedi
  set HATA=1
  exit /b 0
)
git -C "%BAG%\%~1" -c core.autocrlf=false -c advice.detachedHead=false checkout -q FETCH_HEAD
if not exist "%KAY%\%~1.patch" exit /b 0
git -C "%BAG%\%~1" -c core.autocrlf=false apply --whitespace=nowarn "%KAY%\%~1.patch"
if errorlevel 1 (
  echo %1: degisiklikler uygulanamadi
  rmdir /s /q "%BAG%\%~1\.git"
  set HATA=1
)
exit /b 0

:bir
rem %1 ad, %2 kaynak, %3 cikan exe, %4 ek cmake secenekleri (tirnakli tek dizi)
echo === %1
cmake -S "%~2" -B "%DER%\%~1" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5 %~4 > "%DER%\%~1.log" 2>&1
if errorlevel 1 (
  echo %1: yapilandirma basarisiz, bkz. %DER%\%~1.log
  set HATA=1
  exit /b 0
)
cmake --build "%DER%\%~1" -j 4 >> "%DER%\%~1.log" 2>&1
if errorlevel 1 (
  echo %1: derleme basarisiz, bkz. %DER%\%~1.log
  set HATA=1
  exit /b 0
)
for /r "%DER%\%~1" %%f in (%~3) do copy /y "%%f" "%BIN%\" >nul
echo %1: tamam
exit /b 0
