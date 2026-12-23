#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"

APP_NAME="FluidCursor"
BUILD_DIR="build"
APP="$BUILD_DIR/$APP_NAME.app"

rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp Resources/Info.plist "$APP/Contents/Info.plist"
cp Resources/FluidCursor.icns "$APP/Contents/Resources/FluidCursor.icns"

echo "== compiling =="
swiftc -O -swift-version 5 -target arm64-apple-macos14.0 \
  -framework AppKit -framework Metal -framework QuartzCore -framework Carbon \
  -o "$APP/Contents/MacOS/$APP_NAME" \
  Sources/*.swift

echo "== signing (ad-hoc) =="
codesign --force --sign - --timestamp=none "$APP" >/dev/null

echo "built: $(pwd)/$APP"
