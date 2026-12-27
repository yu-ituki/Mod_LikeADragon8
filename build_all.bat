@echo off
setlocal

call "%~dp0Mod_RadioOverhaul\build.bat"
if errorlevel 1 exit /b 1

call "%~dp0Mod_InstantQuickBattle\build.bat"
if errorlevel 1 exit /b 1

call "%~dp0Mod_ItemHighlight\build.bat"
if errorlevel 1 exit /b 1

echo.
echo [OK] All 3 mods built successfully.
