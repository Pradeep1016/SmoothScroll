# SmoothScroll

Silky-smooth, display-synced mouse wheel scrolling for **Windows 10/11** (plus a native **macOS** port).

One tiny standalone `.exe` file. No installer, no setup wizard, no dependencies, no bloat.

---

## Download (Windows) — 1-Click

> **Just want to use it? You only need ONE file!**

### **[⬇️ Download SmoothScroll.exe (Latest Release)](https://github.com/Pradeep1016/SmoothScroll/releases/latest/download/SmoothScroll.exe)**

*(Or browse all releases on the [Releases page](https://github.com/Pradeep1016/SmoothScroll/releases).)*

### How to run (takes 10 seconds)
1. Click the **Download SmoothScroll.exe** link above.
2. Double-click **`SmoothScroll.exe`** — that's it! Smooth scrolling starts immediately everywhere on your PC.
3. Optional: check **"Start with Windows"** inside the settings window if you want it to start automatically when you turn on your PC.
4. Click **"Minimize to Tray"** (or the `×` button) to keep it running quietly in the background.

> **Windows SmartScreen note:** Because this is a free, open-source, unsigned app, Windows may show a *"Windows protected your PC"* popup the first time you run it. Click **More info → Run anyway**. You can inspect the full source code right here in this repository (and the `.exe` is built directly from it).

### Finding the tray icon
Look at the bottom-right corner of your taskbar (click the `^` arrow if hidden):
- **Single-click** the SmoothScroll icon to open or hide settings.
- **Right-click** the icon to **Pause / Resume**, **Open Settings**, or **Exit**.

---

## Features

- **Display-Sync Physics (`DwmFlush`)** — Syncs every scroll frame directly to your monitor's refresh rate (60Hz, 120Hz, 144Hz, 240Hz+) for zero stutter and zero timer drift.
- **Ultra-Lightweight & Portable** — Native Win32 C app (~60 KB single `.exe`), zero runtime libraries or installers required.
- **Customizable Feel**
  - **Scroll Speed** (`1.0×` – `8.0×`)
  - **Glide Duration** (`80 ms` – `400 ms`)
  - **Easing Style**: `Smooth`, `Natural`, or `Snappy`
- **ALT + Scroll → Ctrl+Wheel** — Built-in atomic modifier injection so holding `Alt` while scrolling zooms the Y-axis smoothly in TradingView, charts, and maps.
- **Start with Windows (Optional)** — Off by default so trying the app leaves your PC untouched. Enable it anytime with one click (and uncheck to cleanly remove both the startup entry and Start Menu shortcut).
- **Saves Settings Locally** — Settings are stored in `HKCU\Software\SmoothScroll`. No telemetry, no internet access, no background services.

---

## macOS

A native Objective-C Cocoa port (`CGEventTap` + `CVDisplayLink`) is included in the [`macos/`](macos/) folder. Trackpads and Magic Mouse gestures are left untouched — only discrete mouse wheels are smoothed.

See [`macos/README_MAC.md`](macos/README_MAC.md) for macOS build and Accessibility setup instructions.

---

## Build From Source (Developers)

### Windows
Requires **MinGW GCC** (with `windres`), **MSYS2**, or **Zig**:

```bat
build.bat
```

Or compile without launching:

```bat
build.bat --no-run
```

Manual GCC command:

```bat
windres resource.rc -O coff -o resource.res
gcc SmoothScroll.c resource.res -o SmoothScroll.exe -mwindows -static-libgcc -luser32 -lshell32 -lgdi32 -ldwmapi -lole32 -luuid -O2 -s
```

### macOS
```sh
cd macos
./build_mac.sh
open SmoothScroll.app
```

---

## Project Structure

```text
SmoothScroll/
├── SmoothScroll.c              # Complete Windows app (physics hook, DwmFlush, GDI UI, tray)
├── resource.rc                 # Embedded icon & Windows version metadata
├── app.ico                     # App & system tray icon
├── build.bat                   # One-click Windows build script
├── install_startup.bat         # Optional script to add Startup + Start Menu shortcut
├── remove_startup.bat          # Optional script to remove Startup + Start Menu shortcut
├── README.txt                  # Plain-text quick start guide
├── macos/                      # Native macOS port (Objective-C / Cocoa / CVDisplayLink)
└── .github/workflows/          # Automated GitHub Actions builds & release uploads
```

---

## License

Released under the [MIT License](LICENSE). Free for personal and commercial use.
