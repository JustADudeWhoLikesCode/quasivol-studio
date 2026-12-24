#!/usr/bin/env bash
# Adds QuasiVol Studio to the applications menu of this user and links .quasi files to it.
#   ./install.sh            install into ~/.local
#   ./install.sh --remove   remove it again (projects and settings stay)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
base=${XDG_DATA_HOME:-$HOME/.local/share}
target=$HOME/.local/lib/quasivol-studio
entry=$base/applications/quasivol-studio.desktop
mime=$base/mime/packages/quasivol-studio.xml
refresh() {
  if command -v update-mime-database >/dev/null; then update-mime-database "$base/mime" >/dev/null 2>&1 || true; fi
  if command -v update-desktop-database >/dev/null; then update-desktop-database "$base/applications" >/dev/null 2>&1 || true; fi
}
if [ "${1:-}" = --remove ]; then
  rm -rf "$target"
  rm -f "$entry" "$mime" "$HOME/.local/bin/quasivol"
  refresh
  echo "Removed."
  exit 0
fi
[ "$here" != "$target" ] || { echo "It is installed already."; exit 0; }
mkdir -p "$HOME/.local/lib" "$HOME/.local/bin" "$base/applications" "$base/mime/packages"
rm -rf "$target"
cp -R "$here" "$target"
ln -sf "$target/quasivol" "$HOME/.local/bin/quasivol"
cat > "$entry" <<D
[Desktop Entry]
Type=Application
Name=QuasiVol Studio
Comment=Make, bake and render volume fractals
Exec="$target/quasivol" open %f
Icon=$target/quasivol-studio.png
Terminal=false
Categories=Graphics;3DGraphics;
MimeType=application/x-quasivol;
D
cat > "$mime" <<'M'
<?xml version="1.0" encoding="UTF-8"?>
<mime-info xmlns="http://www.freedesktop.org/standards/shared-mime-info">
  <mime-type type="application/x-quasivol">
    <comment>QuasiVol Studio project</comment>
    <glob pattern="*.quasi"/>
  </mime-type>
</mime-info>
M
refresh
echo "Installed. Open QuasiVol Studio from the applications menu, or run: quasivol"
