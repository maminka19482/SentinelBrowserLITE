@echo off
setlocal
cd /d "%~dp0"
if defined VSCMD_VER goto configured
set "VSW=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSW%" exit /b 1
for /f "usebackq tokens=*" %%i in (`"%VSW%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%i"
if not defined VSROOT exit /b 1
call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -no_logo -arch=x64 -host_arch=x64
if errorlevel 1 exit /b 1
:configured
if not defined SBL_BUILD_DIR set "SBL_BUILD_DIR=build-release"
cmake -S . -B "%SBL_BUILD_DIR%" -G Ninja -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 exit /b 1
if not "%~1"=="" goto specific
cmake --build "%SBL_BUILD_DIR%" --parallel 6
if errorlevel 1 exit /b 1
ctest --test-dir "%SBL_BUILD_DIR%" --output-on-failure
exit /b %errorlevel%
:specific
cmake --build "%SBL_BUILD_DIR%" --parallel 6 --target %*
exit /b %errorlevel%
