#!/usr/bin/env bash
# Linux: the app as one file for every distribution (AppImage), and a package for Debian and Ubuntu (.deb).
# Called by "make installer". Needs squashfs-tools and dpkg-deb. Build on an old system, such as Ubuntu 22.04:
# the app then runs on everything that is newer.
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION=$(sed -n 's/.*kVersion = "\(.*\)".*/\1/p' engine/version.h)
ARCH=$(uname -m)
APP=dist/quasivol-studio
ROOM=$(mktemp -d)
trap 'rm -rf "$ROOM"' EXIT

# The small program at the start of every AppImage. It is the only thing downloaded here.
RUNTIME=build/appimage-runtime-$ARCH
case "$ARCH" in
  x86_64) SUM=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d ;;
  aarch64) SUM=00cbdfcf917cc6c0ff6d3347d59e0ca1f7f45a6df1a428a0d6d8a78664d87444 ;;
  *) echo "There is no AppImage for $ARCH." >&2; exit 1 ;;
esac
[ -f "$RUNTIME" ] || curl -sSfL -o "$RUNTIME" "https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-$ARCH"
echo "$SUM  $RUNTIME" | sha256sum -c --quiet

DIR=$ROOM/AppDir
cp -R "$APP" "$DIR"
rm "$DIR/install.sh"
cp app/linux/AppRun app/linux/quasivol-studio.desktop "$DIR/"
ln -s quasivol-studio.png "$DIR/.DirIcon"
mksquashfs "$DIR" "$ROOM/app.squashfs" -root-owned -noappend -quiet -no-progress -comp zstd
IMAGE=dist/QuasiVol-Studio-$VERSION-linux-$ARCH.AppImage
cat "$RUNTIME" "$ROOM/app.squashfs" > "$IMAGE"
chmod +x "$IMAGE"
echo "Built $IMAGE"

D=$ROOM/deb
case "$ARCH" in x86_64) DEB=amd64 ;; aarch64) DEB=arm64 ;; esac
mkdir -p "$D/DEBIAN" "$D/usr/bin" "$D/usr/lib" "$D/usr/share/applications" "$D/usr/share/mime/packages" "$D/usr/share/icons/hicolor/256x256/apps" "$D/usr/share/doc/quasivol-studio"
cp -R "$APP" "$D/usr/lib/quasivol-studio"
rm "$D/usr/lib/quasivol-studio/install.sh"
ln -s ../lib/quasivol-studio/quasivol "$D/usr/bin/quasivol"
# Not the name install.sh uses: an entry in the home folder hides the system's one of the same name.
cp app/linux/quasivol-studio.desktop "$D/usr/share/applications/quasivol-studio-app.desktop"
cp app/linux/quasivol-studio.xml "$D/usr/share/mime/packages/"
cp app/linux/quasivol-studio.png "$D/usr/share/icons/hicolor/256x256/apps/"
cp LICENSE "$D/usr/share/doc/quasivol-studio/copyright"
LIBC=$(objdump -T "$APP/quasivol" | grep -o 'GLIBC_[0-9.]*' | sort -Vu | tail -1 | cut -d_ -f2)
# The "2:" makes every version from 0.1.42 on count as newer than 0.1.412 (412 is more than 42). It must stay.
cat > "$D/DEBIAN/control" <<C
Package: quasivol-studio
Version: 2:$VERSION
Architecture: $DEB
Maintainer: JustADudeWhoLikesCode <JustADudeWhoLikesCode@users.noreply.github.com>
Installed-Size: $(du -sk "$D/usr" | cut -f1)
Depends: libc6 (>= $LIBC)
Recommends: xdg-utils, zenity | kdialog
Suggests: blender, ffmpeg, chromium
Section: graphics
Priority: optional
Homepage: https://github.com/JustADudeWhoLikesCode/quasivol-studio
Description: Make, bake and render volume fractals
 Fractals as OpenVDB volumes, with a renderer, an animation timeline, and formulas
 of your own in C++, Python or Lean. Works without the internet.
C
chmod -R u=rwX,go=rX "$D"
dpkg-deb --root-owner-group --build "$D" "dist/quasivol-studio_${VERSION}_$DEB.deb" >/dev/null
echo "Built dist/quasivol-studio_${VERSION}_$DEB.deb (needs glibc $LIBC or newer)"
