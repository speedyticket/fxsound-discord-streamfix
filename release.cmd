@echo off
setlocal
cd /d "%~dp0" || exit /b 1
if "%VSCMD_ARG_TGT_ARCH%"=="x64" goto ready
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%i"
if not defined VSROOT exit /b 1
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:ready
if not exist build mkdir build
if not exist dist mkdir dist
rc /nologo /i src /fo build\StreamFix.res src\StreamFix.rc || exit /b 1
cl /nologo /std:c++20 /utf-8 /EHsc /permissive- /W4 /O1 /GL /Gy /Gw /MT /guard:cf /DNDEBUG /Fo:build\ /Fe:dist\StreamFix.exe src\StreamFix.cpp build\StreamFix.res user32.lib shell32.lib advapi32.lib wintrust.lib crypt32.lib ole32.lib oleaut32.lib shlwapi.lib uuid.lib version.lib gdi32.lib /link /LTCG /OPT:REF,ICF /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /SUBSYSTEM:WINDOWS
if errorlevel 1 exit /b 1
powershell.exe -NoProfile -NonInteractive -Command "$ErrorActionPreference='Stop'; $file='dist\StreamFix.exe'; $sha=[Security.Cryptography.SHA256]::Create(); $hash=[BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($file))).Replace('-','').ToLowerInvariant(); [IO.File]::WriteAllText($file+'.sha256',$hash+'  StreamFix.exe'+[char]10,[Text.Encoding]::ASCII); $hash"
