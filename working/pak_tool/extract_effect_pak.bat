@echo off
rem Drag one or more .pak files onto this file to extract them.
rem Each pak becomes a "<name>_extracted" folder (straight-alpha PNGs + manifest.json) beside it.
setlocal
if "%~1"=="" (
    echo Drag one or more .pak files onto this .bat to extract them.
    echo.
    pause
    exit /b 1
)
py "%~dp0extract_effect_pak.py" %*
echo.
pause
