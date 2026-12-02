@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Insiders\VC\Auxiliary\Build\vcvarsall.bat" x64_arm64 >nul
if errorlevel 1 exit /b 1
for %%I in ("%~dp0..\..\..\out\qcom-cam\diagnostics") do set "QCAM_DIAGNOSTICS_OUT=%%~fI"
if not exist "%QCAM_DIAGNOSTICS_OUT%" mkdir "%QCAM_DIAGNOSTICS_OUT%"
cl /nologo /O2 /W4 /EHsc /std:c++20 /DUNICODE /D_UNICODE "%~dp0source-reader.cpp" /Fo"%QCAM_DIAGNOSTICS_OUT%\source-reader.obj" /Fe"%QCAM_DIAGNOSTICS_OUT%\qcom_cam_source_reader.exe" /link mf.lib mfplat.lib mfreadwrite.lib mfuuid.lib ole32.lib
exit /b %errorlevel%
