@echo off
title SmoothScroll - Install Startup & Start Menu
echo.
echo  ============================================
echo   SmoothScroll  -  Install at Startup & Menu
echo  ============================================
echo.

set "EXE=%~dp0SmoothScroll.exe"
if not exist "%EXE%" (
    echo  [ERROR] SmoothScroll.exe not found.
    echo  Run build.bat first to build it.
    pause & exit /b 1
)

reg add "HKCU\Software\Microsoft\Windows\CurrentVersion\Run" ^
    /v "SmoothScroll" /t REG_SZ /d "\"%EXE%\"" /f >nul

powershell -Command "$ws = New-Object -ComObject WScript.Shell; $s = $ws.CreateShortcut(\"$env:APPDATA\Microsoft\Windows\Start Menu\Programs\SmoothScroll.lnk\"); $s.TargetPath = '%EXE%'; $s.WorkingDirectory = '%~dp0'; $s.Description = 'SmoothScroll'; $s.IconLocation = '%EXE%,0'; $s.Save()" >nul 2>&1

echo  [OK] SmoothScroll registered to start with Windows!
echo  [OK] SmoothScroll shortcut added to Windows Start Menu!
echo.
echo  - To find it: Press Start and search for "SmoothScroll"
echo  - System tray: Look at bottom-right taskbar (click ^ arrow if hidden)
echo  - Click the tray icon anytime to open settings
echo.
echo  To remove: run remove_startup.bat
echo.
pause
