#!/bin/sh
# Build SmoothScroll.app on macOS (run this ON a Mac, not Windows).
# Usage: cd macos && ./build_mac.sh
set -e
cd "$(dirname "$0")"

APP="SmoothScroll.app"
BIN="$APP/Contents/MacOS/SmoothScroll"

echo "[*] Compiling SmoothScroll.m ..."
clang -x objective-c -fobjc-arc SmoothScroll.m -o SmoothScroll \
  -framework Cocoa -framework CoreGraphics -framework QuartzCore \
  -framework CoreVideo -framework ServiceManagement \
  -framework ApplicationServices -O2

echo "[*] Bundling $APP ..."
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp SmoothScroll "$BIN"
cp Info.plist "$APP/Contents/Info.plist"
chmod +x "$BIN"

# Optional ad-hoc signature (helps with Accessibility approval + Login Item)
codesign --force --deep --sign - "$APP" 2>/dev/null || true

echo "[OK] Built: macos/$APP"
echo "     Run: open $APP"
echo "     Then enable: System Settings -> Privacy & Security -> Accessibility"
