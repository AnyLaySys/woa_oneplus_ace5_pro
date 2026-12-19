@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Insiders\VC\Auxiliary\Build\vcvarsall.bat" x64_arm64 || exit /b 1
if not exist "%~dp0..\..\..\out\jfp-adapter" mkdir "%~dp0..\..\..\out\jfp-adapter"
cd /d "%~dp0..\..\..\out\jfp-adapter"
call :compile Engine JfpEngine || exit /b 1
call :compile Sensor JfpPanel || exit /b 1
exit /b 0
:compile
cl /nologo /O2 /Os /GL /std:c++17 /W4 /WX /MT /LD "%~dp0%1.cpp" /Fe:%2.dll /link /LTCG /OPT:REF,ICF /INTEGRITYCHECK /EXPORT:WbioQuery%1Interface
