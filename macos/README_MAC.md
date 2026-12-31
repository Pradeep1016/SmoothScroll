# SmoothScroll for macOS

Native port of SmoothScroll v5.0 (Windows) to macOS.

## Windows → macOS mapping

| Windows | macOS |
|---|---|
| `WH_MOUSE_LL` hook | `CGEventTap` on `kCGEventScrollWheel` |
| `DwmFlush()` vsync | `CVDisplayLink` vsync |
| `SendInput(MOUSEEVENTF_WHEEL)` | `CGEventCreateScrollWheelEvent` + `CGEventPost` |
| Atomic Ctrl+Wheel batch | Scroll event with `kCGEventFlagMaskControl` |
| `ALT+Scroll → Ctrl+Wheel` | `⌥ Option+Scroll → Ctrl+Scroll` (TradingView Y-zoom) |
| Registry settings | `NSUserDefaults` |
| `HKCU\...\Run` startup | `SMAppService.mainApp` Login Item |
| System tray icon | Menu-bar `NSStatusItem` (`⇅`) |
| GDI settings window | Native Cocoa settings window |
| `QueryPerformanceCounter` dt | `mach_absolute_time()` dt |

Same physics: `friction = exp(-4.6 * dt / duration)`, same Speed /
Duration / Easing (Smooth / Natural / Snappy) model.

Trackpads and Magic Mouse are left untouched — only discrete mouse
wheels are smoothed. Continuous + momentum-phase events pass through.

## Build (on a Mac)

```sh
cd macos
./build_mac.sh
open SmoothScroll.app
```

Or with make:

```sh
cd macos && make app && open SmoothScroll.app
```

Requires Xcode Command Line Tools: `xcode-select --install`.

## First run

1. Open `SmoothScroll.app`.
2. macOS prompts for Accessibility permission → allow it.
   (System Settings → Privacy & Security → Accessibility →
   enable SmoothScroll, then relaunch.)
3. A `⇅` icon appears in the menu bar:
   - Click → open settings
   - Right-click → Pause / Quit
4. Tick "Start with macOS" for login-item autostart.

## Files

- `SmoothScroll.m` — entire app (physics + event tap + UI), ARC, no nib
- `Info.plist` — app bundle metadata (`com.smoothscroll.macos`)
- `Makefile`, `build_mac.sh` — builds binary + `.app` bundle

## Notes

- You cannot build the macOS binary on Windows — copy the `macos/`
  folder to a Mac and build there.
- If the hook stops after a macOS timeout, the built-in 2 s watchdog
  re-enables the event tap automatically.
- Injected events are tagged with `0xBEEFDEAD` userData and never
  re-intercepted, so there is no feedback loop.
