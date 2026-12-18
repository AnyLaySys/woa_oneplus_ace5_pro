@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Insiders\VC\Auxiliary\Build\vcvarsall.bat" x64_arm64 || exit /b 1
if not exist "%~dp0..\..\..\out\jfp-adapter" mkdir "%~dp0..\..\..\out\jfp-adapter"
cd /d "%~dp0..\..\..\out\jfp-adapter"
cl /nologo /O2 /std:c++17 /W4 /WX /MT /LD "%~dp0engine.cpp" /Fe:JfpEngine.dll /link /INTEGRITYCHECK /EXPORT:WbioQueryEngineInterface || exit /b 1
cl /nologo /O2 /std:c++17 /W4 /WX /MT /LD "%~dp0sensor.cpp" /Fe:JfpPanel.dll /link /INTEGRITYCHECK /EXPORT:WbioQuerySensorInterface || exit /b 1
