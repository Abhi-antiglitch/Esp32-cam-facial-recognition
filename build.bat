@echo off
setlocal

where gcc >nul 2>nul
if errorlevel 1 (
    echo ERROR: gcc was not found in PATH.
    echo Install MinGW-w64/MSYS2 and make sure gcc is available.
    pause
    exit /b 1
)

if not exist main.c (
    echo ERROR: main.c not found.
    pause
    exit /b 1
)

if not exist picornt.c (
    echo ERROR: picornt.c not found.
    echo Run setup.bat first.
    pause
    exit /b 1
)

if not exist models\facefinder (
    echo ERROR: models\facefinder not found.
    echo Run setup.bat first.
    pause
    exit /b 1
)

echo Compiling ONLY C source files...
gcc -std=c11 -O2 -Wall -Wextra -o face_detector.exe main.c picornt.c -lgdi32 -luser32

if errorlevel 1 (
    echo.
    echo BUILD FAILED.
    pause
    exit /b 1
)

echo.
echo BUILD SUCCESSFUL.
echo.
echo Next:
echo   1. Run: ffmpeg -list_devices true -f dshow -i dummy
echo   2. Find your camera name.
echo   3. Run: face_detector.exe "Camera Name"
echo.
pause
