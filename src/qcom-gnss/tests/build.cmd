@echo off
setlocal EnableExtensions DisableDelayedExpansion
for %%I in ("%~dp0..\..\..") do set "ROOT=%%~fI"
set "OUTPUT=%ROOT%\out\qcom-gnss\tests\x64"
if not exist "%OUTPUT%" mkdir "%OUTPUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Insiders\VC\Auxiliary\Build\vcvarsall.bat" x64 >nul
if errorlevel 1 exit /b 1
cl /nologo /O1 /W4 /WX /EHsc /std:c++20 /DUNICODE /D_UNICODE /FI"%~dp0precomp.h" "%~dp0loc-test.cpp" "%~dp0..\loc.cpp" "%~dp0..\nmea.cpp" "%ROOT%\src\qcom-modem\proto.c" /Fo"%OUTPUT%/" /Fe:"%OUTPUT%\loc-test.exe"
if errorlevel 1 exit /b 1
"%OUTPUT%\loc-test.exe"
exit /b %errorlevel%
