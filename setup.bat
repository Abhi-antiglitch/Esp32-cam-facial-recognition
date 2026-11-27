@echo off
setlocal

echo ==========================================
echo Pure C Face Detector - Windows Setup
echo ==========================================
echo.

where curl >nul 2>nul
if errorlevel 1 (
    echo ERROR: curl was not found.
    echo Windows 10/11 normally includes curl.
    pause
    exit /b 1
)

if not exist models mkdir models

echo Downloading the PICO C runtime...
curl -L --fail -o picornt.c https://raw.githubusercontent.com/nenadmarkus/pico/master/rnt/picornt.c
if errorlevel 1 goto :fail

echo Downloading the PICO header...
curl -L --fail -o picornt.h https://raw.githubusercontent.com/nenadmarkus/pico/master/rnt/picornt.h
if errorlevel 1 goto :fail

echo Downloading the pretrained face detector...
curl -L --fail -o models\facefinder https://raw.githubusercontent.com/nenadmarkus/pico/master/rnt/cascades/facefinder
if errorlevel 1 goto :fail

echo.
echo Setup files downloaded successfully.
echo.
echo You still need FFmpeg and MinGW GCC.
echo See README.md for installation instructions.
pause
exit /b 0

:fail
echo.
echo ERROR: A download failed.
echo Check your Internet connection and try setup.bat again.
pause
exit /b 1
