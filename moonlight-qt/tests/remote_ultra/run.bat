@echo off
rem Builds and runs the client's unit tests (x64). Needs Qt's bin directory on PATH and setup-deps.ps1 done.
setlocal enableDelayedExpansion
set ROOT=%~dp0..\..

call "%ROOT%\scripts\find-vswhere.bat"
if !ERRORLEVEL! NEQ 0 exit /b 1
for /f "usebackq delims=" %%i in (`%VSWHERE% -latest -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvarsall.bat" AMD64
if !ERRORLEVEL! NEQ 0 exit /b 1

if not exist "%ROOT%\build\tests" mkdir "%ROOT%\build\tests"
cd /d "%ROOT%\build\tests" || exit /b 1
qmake "%~dp0remote_ultra.pro" CONFIG+=release || exit /b 1
nmake /nologo || exit /b 1

set PATH=%ROOT%\libs\windows\lib\x64;%PATH%
.\tst_remote_ultra.exe %*
exit /b !ERRORLEVEL!
