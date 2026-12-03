@echo off
chcp 65001 >nul
cd /d "%~dp0"
title NightWatch PSX server
if not exist NightWatch_Server.exe (
  echo NightWatch_Server.exe not found. Run build.bat first.
  pause
  exit /b 1
)
rem Никаких вопросов: порт 7777, без пароля. Свои настройки - в server.cfg (port=, max=, password=)
NightWatch_Server.exe
echo.
pause
