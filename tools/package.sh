#!/usr/bin/env bash
# Puts everything the app needs into dist/. Called by "make app".
#   macOS: dist/QuasiVol Studio.app
#   Linux: dist/quasivol-studio/ and dist/quasivol-studio-VERSION-linux-ARCH.tar.gz
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION=$(sed -n 's/.*kVersion = "\(.*\)".*/\1/p' engine/version.h)
[ -x build/quasivol ] || { echo "Run \"make\" first." >&2; exit 1; }

resources() {
  mkdir -p "$1/shaders"
  cp -R ui kernels integrations examples "$1/"
  cp engine/render/shaders/* "$1/shaders/"
  cp LICENSE THIRD_PARTY.md README.md "$1/"
  mkdir -p "$1/docs"
  cp docs/*.md "$1/docs/"
  find "$1" \( -name __pycache__ -o -name .DS_Store \) -prune -exec rm -rf {} +
}

if [ "$(uname -s)" = Darwin ]; then
  APP="dist/QuasiVol Studio.app"
  rm -rf "$APP"
  mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
  resources "$APP/Contents/Resources"
  sed "s/@VERSION@/$VERSION/g" app/macos/Info.plist > "$APP/Contents/Info.plist"
  cp app/macos/icon.icns "$APP/Contents/Resources/"
  window() { swiftc -O -swift-version 5 -target "$1-apple-macosx13.3" -o "$2" app/macos/main.swift; }
  if [ -n "${UNIVERSAL:-}" ]; then  # for Apple and Intel chips; from "make installer"
    lipo -create build/quasivol "$UNIVERSAL" -output "$APP/Contents/MacOS/quasivol"
    window arm64 build/window-arm64
    window x86_64 build/window-x86_64
    lipo -create build/window-arm64 build/window-x86_64 -output "$APP/Contents/MacOS/QuasiVol Studio"
  else
    cp build/quasivol "$APP/Contents/MacOS/quasivol"
    window "$(uname -m)" "$APP/Contents/MacOS/QuasiVol Studio"
  fi
  # Signed for this computer only. Set SIGN_IDENTITY to a Developer ID to give the app to others.
  codesign --force --options runtime --sign "${SIGN_IDENTITY:--}" --entitlements app/macos/entitlements.plist "$APP/Contents/MacOS/quasivol" 2>/dev/null
  codesign --force --options runtime --sign "${SIGN_IDENTITY:--}" --entitlements app/macos/entitlements.plist "$APP" 2>/dev/null
  codesign --verify --strict "$APP"
  echo "Built $APP"
else
  D=dist/quasivol-studio
  rm -rf "$D"
  mkdir -p "$D"
  resources "$D"
  cp build/quasivol "$D/"
  cp app/linux/quasivol-studio.png app/linux/quasivol-studio.desktop app/linux/quasivol-studio.xml app/linux/install.sh "$D/"
  chmod +x "$D/install.sh" "$D/quasivol"
  T="dist/quasivol-studio-$VERSION-linux-$(uname -m).tar.gz"
  tar -C dist -czf "$T" quasivol-studio
  echo "Built $D and $T"
fi
