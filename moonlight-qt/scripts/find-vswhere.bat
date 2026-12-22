@echo off

rem Search the PATH first, then well-known paths
where /q vswhere.exe
if %ERRORLEVEL% EQU 0 (
    set VSWHERE=vswhere.exe
) else if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" (
    set VSWHERE="%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
) else if exist "%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe" (
    set VSWHERE="%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
) else (
    exit /b 1
)

rem vswhere skips Build Tools by default. Require the C++ tools so other installs (SSMS etc.) are not picked.
set VSWHERE=%VSWHERE% -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 Microsoft.VisualStudio.Component.VC.Tools.ARM64 -requiresAny

rem Fail here when nothing matches, before the callers delete their output folders
for /f "usebackq delims=" %%i in (`%VSWHERE% -latest -property installationPath`) do exit /b 0
exit /b 1