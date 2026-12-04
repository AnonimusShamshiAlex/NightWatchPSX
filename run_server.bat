@echo off
chcp 65001 >nul
cd /d "%~dp0"
title NightWatch PSX server - Mir
if not exist NightWatch_Server.exe (
  echo NightWatch_Server.exe not found. Run build.bat first.
  pause
  exit /b 1
)
rem World Mir, port 7777, no password. Settings: server.cfg (name=, port=, max=, password=)
NightWatch_Server.exe
echo.
pause
