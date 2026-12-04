@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Insiders\VC\Auxiliary\Build\vcvarsall.bat" x64_arm64 >nul
if errorlevel 1 exit /b 1
set "DEST=%~dp0..\..\..\out\qcom-cam\gpu"
if not exist "%DEST%" mkdir "%DEST%"
cl /nologo /std:c++17 /O2 /EHsc /W4 /WX /MT /Fe:"%DEST%\qcom_cam_gpu.exe" /Fo:"%DEST%\service.obj" "%~dp0service.cpp" /link d3d11.lib dxgi.lib d3dcompiler.lib advapi32.lib
exit /b %errorlevel%
