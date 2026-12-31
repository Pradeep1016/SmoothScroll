@echo off
title SmoothScroll Builder
echo.
echo  ============================================
echo   SmoothScroll v5.0  -  Build Script
echo  ============================================
echo.

setlocal enabledelayedexpansion

set "NO_RUN=0"
if /i "%~1"=="--no-run" set "NO_RUN=1"

set "COMPILER="
set "MODE="

where gcc >nul 2>nul
if %errorlevel% equ 0 (
    set "COMPILER=gcc"
    set "MODE=GCC"
    goto :found
)

if exist "C:\msys64\ucrt64\bin\gcc.exe" (
    set "COMPILER=C:\msys64\ucrt64\bin\gcc.exe"
    set "MODE=GCC"
    goto :found
)

where zig >nul 2>nul
if %errorlevel% equ 0 (
    set "COMPILER=zig cc"
    set "MODE=ZIG"
    goto :found
)

for /f "delims=" %%I in ('dir /s /b "%LOCALAPPDATA%\Microsoft\WinGet\Packages\zig.exe" 2^>nul') do (
    set "COMPILER="%%I" cc"
    set "MODE=ZIG"
    goto :found
)

where clang >nul 2>nul
if %errorlevel% equ 0 (
    set "COMPILER=clang"
    set "MODE=CLANG"
    goto :found
)

echo  [ERROR] No C compiler found (GCC, MSYS2, Zig, or Clang).
if "!NO_RUN!"=="0" pause
exit /b 1

:found
echo  [*] Found compiler: !COMPILER!
echo  [*] Compiling resource.rc ...

if "!MODE!"=="ZIG" (
    if exist resource.rc (
        !COMPILER: cc=! rc /fo resource.res resource.rc
        if %errorlevel% neq 0 (
            echo  [WARN] Failed to compile resource.rc, continuing without resources.
        )
    )
    echo  [*] Compiling SmoothScroll.c ...
    if exist resource.res (
        !COMPILER! SmoothScroll.c resource.res -o SmoothScroll.exe -Wl,--subsystem,windows -luser32 -lshell32 -lgdi32 -ldwmapi -lole32 -luuid -O2 -s
    ) else (
        !COMPILER! SmoothScroll.c -o SmoothScroll.exe -Wl,--subsystem,windows -luser32 -lshell32 -lgdi32 -ldwmapi -lole32 -luuid -O2 -s
    )
) else (
    if exist resource.rc (
        where windres >nul 2>nul
        if %errorlevel% equ 0 (
            windres resource.rc -O coff -o resource.res
        ) else if exist "C:\msys64\ucrt64\bin\windres.exe" (
            C:\msys64\ucrt64\bin\windres.exe resource.rc -O coff -o resource.res
        )
    )
    echo  [*] Compiling SmoothScroll.c ...
    if exist resource.res (
        !COMPILER! SmoothScroll.c resource.res -o SmoothScroll.exe -mwindows -static-libgcc -luser32 -lshell32 -lgdi32 -ldwmapi -lole32 -luuid -O2 -s
    ) else (
        !COMPILER! SmoothScroll.c -o SmoothScroll.exe -mwindows -static-libgcc -luser32 -lshell32 -lgdi32 -ldwmapi -lole32 -luuid -O2 -s
    )
)

if %errorlevel% neq 0 (
    echo  [ERROR] Build failed.
    if "!NO_RUN!"=="0" pause
    exit /b 1
)

echo  [OK] Build successful: SmoothScroll.exe
if "!NO_RUN!"=="1" exit /b 0

echo.
echo  [*] Launching SmoothScroll.exe ...
start "" SmoothScroll.exe
echo  [OK] Done. Check your system tray.
echo.
pause
