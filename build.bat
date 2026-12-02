@echo off
chcp 65001 >nul
setlocal EnableDelayedExpansion
cd /d "%~dp0"
echo ==========================================
echo   NIGHTWATCH PSX  -  build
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

echo [1/3] Compiling icon resource...
windres resources\app.rc -O coff -o resources\app_res.o
if errorlevel 1 ( echo [ERROR] windres failed & pause & exit /b 1 )

echo [2/3] Compiling game...
g++ -std=c++17 -O2 -s -Wall -Wno-unused-parameter src\main.cpp resources\app_res.o -Ilibs\raylib\include -Llibs\raylib\lib -lraylib -lopengl32 -lgdi32 -lwinmm -lshell32 -static -mwindows -o NightWatch_PSX.exe
if errorlevel 1 ( echo [ERROR] compile failed & pause & exit /b 1 )

echo [3/3] Done!  NightWatch_PSX.exe created next to the "assets" folder.
echo.
set /p RUN=Run the game now? (y/n): 
if /i "!RUN!"=="y" start "" NightWatch_PSX.exe
endlocal
