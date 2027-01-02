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

rem jom compiles in parallel, nmake does not. It is looked for where scripts\build-arch.bat does
set MAKE_CMD=nmake
for /f "delims=" %%i in ('where qmake') do set QT_BIN=%%~dpi
for %%j in ("%QT_BIN%..\..\..\Tools\jom\jom.exe" "%QT_BIN%..\..\..\Tools\QtCreator\bin\jom.exe" "%QT_BIN%..\..\..\Tools\QtCreator\bin\jom\jom.exe") do if exist %%j set MAKE_CMD=%%j
where /q jom.exe && set MAKE_CMD=jom
%MAKE_CMD% /nologo || exit /b 1

set PATH=%ROOT%\libs\windows\lib\x64;%PATH%
.\tst_remote_ultra.exe %*
exit /b !ERRORLEVEL!
