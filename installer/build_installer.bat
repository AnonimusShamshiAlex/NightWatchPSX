@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"
echo ==========================================
echo   NIGHTWATCH PSX  -  build installer
echo ==========================================
if not exist "..\NightWatch_PSX.exe" ( echo [ERROR] ..\NightWatch_PSX.exe not found. Run build.bat first. & pause & exit /b 1 )
if not exist "..\NightWatch_Server.exe" ( echo [ERROR] ..\NightWatch_Server.exe not found. Run build.bat first. & pause & exit /b 1 )

set "ISCC="
for %%P in ("%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe" "%ProgramFiles%\Inno Setup 6\ISCC.exe" "%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe") do (
  if exist "%%~P" set "ISCC=%%~P"
)
if not defined ISCC (
  echo [ERROR] Inno Setup 6 not found. Install it from https://jrsoftware.org/isdl.php and run this file again.
  pause
  exit /b 1
)

rem Optional code signing: set NW_PFX=path\to\cert.pfx and NW_PFX_PASS=password before running.
if defined NW_PFX (
  echo Signing is ON.
  "%ISCC%" /DSignCmd=1 "/Snwsign=signtool.exe sign /f $q%NW_PFX%$q /p $q%NW_PFX_PASS%$q /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 $f" NightWatch_Setup.iss
) else (
  "%ISCC%" NightWatch_Setup.iss
)
if errorlevel 1 ( echo [ERROR] installer build failed & pause & exit /b 1 )
echo.
echo Done: installer\output\NightWatch_PSX_Setup.exe
pause
