@echo off
setlocal
for %%I in ("%~dp0..\..") do set "ROOT=%%~fI"
set "OUTPUT=%ROOT%\out\browser-gpu"
if not exist "%OUTPUT%" mkdir "%OUTPUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Insiders\VC\Auxiliary\Build\vcvarsall.bat" x64_arm64 >nul
if errorlevel 1 exit /b 1
cl.exe /nologo /O1 /MT /EHsc /std:c++17 /W4 /WX /DUNICODE /D_UNICODE /Fo"%OUTPUT%\browser-gpu.obj" /Fe"%OUTPUT%\browser-gpu.exe" "%~dp0browser-gpu.cpp" /link /INCREMENTAL:NO shell32.lib ole32.lib uuid.lib advapi32.lib
exit /b %errorlevel%
