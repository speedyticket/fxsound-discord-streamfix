@echo off
setlocal
cd /d "%~dp0.." || exit /b 1
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%i"
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not exist build\lab mkdir build\lab
cl /nologo /std:c++20 /utf-8 /EHsc /O1 /MT /Fo:build\lab\ /Fe:build\lab\fixture.exe tests\fixture.cpp user32.lib || exit /b 1
for %%a in (SFTestAudio SFTestPhoenix SFTestMedia SFTestClassic) do copy /y build\lab\fixture.exe build\lab\%%a.exe >nul
cl /nologo /std:c++20 /utf-8 /EHsc /O1 /MT /Isrc /Fo:build\lab\ /Fe:build\lab\SFTestTray.exe build\lab\Lab.cpp user32.lib shell32.lib advapi32.lib wintrust.lib crypt32.lib ole32.lib oleaut32.lib shlwapi.lib uuid.lib version.lib gdi32.lib /link /SUBSYSTEM:WINDOWS
