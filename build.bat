@echo off
chcp 65001 >nul
setlocal EnableDelayedExpansion
cd /d "%~dp0"
echo ==========================================
echo   NIGHTWATCH PSX  -  build (game + server)
echo ==========================================

rem --- look for a MinGW-w64 compiler in PATH and in the usual places ---
where g++ >nul 2>nul
if errorlevel 1 (
  for %%D in ("C:\w64devkit\bin" "C:\raylib\w64devkit\bin" "C:\msys64\ucrt64\bin" "C:\msys64\mingw64\bin" "C:\mingw64\bin" "C:\MinGW\bin" "%USERPROFILE%\w64devkit\bin") do (
    if exist "%%~D\g++.exe" ( set "PATH=%%~D;!PATH!" & goto :found )
  )
  echo.
  echo [ERROR] g++ not found. Install MinGW-w64, for example w64devkit:
  echo         https://github.com/skeeto/w64devkit/releases  ^(unpack to C:\w64devkit^)
  echo         or MSYS2 ^(pacman -S mingw-w64-ucrt-x86_64-gcc^) and run build.bat again.
  echo.
  pause
  exit /b 1
)
:found
echo Compiler:
g++ --version | findstr /n "g++" | findstr "1:"

echo [1/4] Compiling icon resource...
windres resources\app.rc -O coff -o resources\app_res.o
if errorlevel 1 (
  echo [WARN] version info resource failed, building with the icon only...
  windres resources\app_icon_only.rc -O coff -o resources\app_res.o
  if errorlevel 1 ( echo [ERROR] windres failed & pause & exit /b 1 )
)

echo [2/4] Compiling game...
g++ -std=c++17 -O2 -s -Wall -Wno-unused-parameter -DNW_EMBED src\main.cpp src\net.cpp src\serverlist.cpp server\server.cpp resources\app_res.o -Ilibs\raylib\include -Llibs\raylib\lib -lraylib -lopengl32 -lgdi32 -lwinmm -lshell32 -lws2_32 -static -mwindows -o NightWatch_PSX.exe
if errorlevel 1 ( echo [ERROR] game compile failed & pause & exit /b 1 )

echo [3/4] Compiling dedicated server...
g++ -std=c++17 -O2 -s -Wall server\server.cpp src\serverlist.cpp -lws2_32 -static -o NightWatch_Server.exe
if errorlevel 1 ( echo [ERROR] server compile failed & pause & exit /b 1 )

echo [bore] checking bore.exe ^(free tunnel for online play^)...
if exist bore.exe (
  echo bore.exe already here
) else (
  powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0get_bore.ps1"
  if not exist bore.exe (
    echo [WARN] bore.exe was not downloaded. Get bore-v0.6.0-x86_64-pc-windows-msvc.zip from github.com/ekzhang/bore/releases
    echo        and put bore.exe next to NightWatch_PSX.exe. The game itself is built fine.
  )
)

echo [4/4] Done!
echo     NightWatch_PSX.exe     - the game (one file, assets are embedded)
echo     NightWatch_Server.exe  - online server (start it with run_server.bat)
echo.
set /p RUN=Run the game now? (y/n): 
if /i "!RUN!"=="y" start "" NightWatch_PSX.exe
endlocal
