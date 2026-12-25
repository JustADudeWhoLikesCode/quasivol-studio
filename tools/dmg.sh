#!/usr/bin/env bash
# Puts "dist/QuasiVol Studio.app" into a disk image: open it and drag the app onto Applications.
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION=$(sed -n 's/.*kVersion = "\(.*\)".*/\1/p' engine/version.h)
OUT="dist/QuasiVol-Studio-$VERSION-mac.dmg"
ROOM=$(mktemp -d)
trap 'rm -rf "$ROOM"' EXIT
ditto "dist/QuasiVol Studio.app" "$ROOM/QuasiVol Studio.app"
ln -s /Applications "$ROOM/Applications"
rm -f "$OUT"
hdiutil create -quiet -volname "QuasiVol Studio" -srcfolder "$ROOM" -fs HFS+ -format UDZO -imagekey zlib-level=9 "$OUT"
hdiutil verify -quiet "$OUT"
echo "Built $OUT"
