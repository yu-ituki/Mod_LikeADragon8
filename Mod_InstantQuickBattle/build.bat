@echo off
setlocal

where cl >nul 2>&1
if not errorlevel 1 goto :build

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo [ERROR] cl.exe not found and vswhere.exe is missing. Please install Visual Studio C++ Build Tools.
    exit /b 1
)
set "VSINSTALL="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if not defined VSINSTALL (
    echo [ERROR] Visual Studio with C++ x64 build tools was not found.
    exit /b 1
)
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Failed to initialize MSVC x64 environment.
    exit /b 1
)

:build
cl /nologo /O2 /LD /EHsc /W4 /MT "%~dp0InstantQuickBattle.cpp" /Fe:"%~dp0InstantQuickBattle.asi" /Fo:"%~dp0InstantQuickBattle.obj" /link /DLL user32.lib kernel32.lib
if errorlevel 1 (
    echo [ERROR] Build failed.
    exit /b 1
)
del /q "%~dp0InstantQuickBattle.obj" "%~dp0InstantQuickBattle.exp" "%~dp0InstantQuickBattle.lib" 2>nul
echo [OK] Built %~dp0InstantQuickBattle.asi
