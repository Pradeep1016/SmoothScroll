@echo off
:: remove_startup.bat  -  Unregister SmoothScroll from Windows startup and Start Menu
set "KEY=HKCU\Software\Microsoft\Windows\CurrentVersion\Run"
reg delete "%KEY%" /v "SmoothScroll" /f >nul 2>&1
if %errorlevel% equ 0 (
    echo [OK] SmoothScroll removed from startup registry.
) else (
    echo [INFO] SmoothScroll was not in startup registry.
)

if exist "%APPDATA%\Microsoft\Windows\Start Menu\Programs\SmoothScroll.lnk" (
    del "%APPDATA%\Microsoft\Windows\Start Menu\Programs\SmoothScroll.lnk" >nul 2>&1
    echo [OK] SmoothScroll shortcut removed from Start Menu.
)

pause
