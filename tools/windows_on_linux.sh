#!/bin/sh
# Builds the Windows program on Linux and runs the checks with it in Wine, so that it can be tried without a
# Windows computer and without GitHub's machines.
#   sudo apt install clang lld mingw-w64 cmake ninja-build wine
#   tools/windows_on_linux.sh                  build, then all checks
#   tools/windows_on_linux.sh fractalize bake  only these
#   tools/windows_on_linux.sh --package        no checks: the setup program and the .zip in dist, as build.ps1 -Package makes them
# Wine is not Windows: a check that fails here may still pass there, and the other way around. Wine has no
# tar.exe, which the setup program unpacks with, so the setup program itself can only be tried on Windows.
set -e
cd "$(dirname "$0")/.."
cmake -S . -B build/mingw -G Ninja -DCMAKE_TOOLCHAIN_FILE=tools/mingw.cmake >/dev/null
cmake --build build/mingw
export WINEPREFIX="${WINEPREFIX:-$HOME/.cache/quasivol-wine}" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=" WINEARCH=win64
[ -d "$WINEPREFIX" ] || wineboot -i >/dev/null 2>&1
wrapper="build/mingw/quasivol-wine"
printf '#!/bin/sh\nexec wine "%s" "$@"\n' "$PWD/build/mingw/quasivol.exe" > "$wrapper"
chmod +x "$wrapper"
wine "$PWD/build/mingw/quasivol.exe" --version
if [ "$1" = "--package" ]; then
  version=$(sed -n 's/.*kVersion = "\(.*\)".*/\1/p' engine/version.h)
  d=dist/windows/quasivol-studio
  rm -rf dist/windows && mkdir -p "$d/shaders" "$d/docs"
  cp -R ui kernels integrations examples "$d"
  cp engine/render/shaders/* "$d/shaders"
  cp docs/*.md "$d/docs"
  cp build/mingw/quasivol.exe "build/mingw/QuasiVol Studio.exe" LICENSE THIRD_PARTY.md README.md app/windows/install.ps1 "$d"
  cp build/mingw/setup.exe build/mingw/setup-small.exe
  x86_64-w64-mingw32-strip "$d/quasivol.exe" "$d/QuasiVol Studio.exe" build/mingw/setup-small.exe  # like a release from build.ps1, without what a debugger needs
  find "$d" -name __pycache__ -type d -prune -exec rm -rf {} +
  # The setup program, then the app as a ZIP, its size, and a mark.
  python3 - "$version" <<'PY'
import os, struct, sys, zipfile
version = sys.argv[1]
def pack(path):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for top, dirs, files in os.walk("dist/windows/quasivol-studio"):
            dirs.sort()
            for f in sorted(files):
                full = os.path.join(top, f)
                z.write(full, os.path.relpath(full, "dist/windows"))
pack(f"dist/quasivol-studio-{version}-windows-x64.zip")
pack("build/mingw/setup.zip")
app = open("build/mingw/setup.zip", "rb").read()
with open(f"dist/QuasiVol-Studio-{version}-windows-x64.exe", "wb") as out:
    out.write(open("build/mingw/setup-small.exe", "rb").read() + app + struct.pack("<Q", len(app)) + b"QVSETUP1")
print(f"Built dist/QuasiVol-Studio-{version}-windows-x64.exe and its .zip")
PY
  exit 0
fi
QUASIVOL="$PWD/$wrapper" exec python3 tests/run.py "$@"
