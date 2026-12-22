#!/usr/bin/env bash
# Builds dist/Burrow-<version>-x86_64.AppImage: SDL3 is built in statically (BURROW_VENDOR_SDL),
# so the only runtime needs are glibc, libGLESv2/libEGL (Mesa or the GPU driver) and zlib,
# which every desktop distro ships.
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION=$(sed -n 's/^project(Burrow VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
ARCH=$(uname -m)
cmake -S . -B build-appimage -G Ninja -DCMAKE_BUILD_TYPE=Release -DBURROW_VENDOR_SDL=ON -DBURROW_TESTS=OFF \
      -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build-appimage
rm -rf build-appimage/AppDir dist && mkdir -p dist
DESTDIR=$PWD/build-appimage/AppDir cmake --install build-appimage
cd build-appimage/AppDir
ln -sf usr/share/applications/io.github.nideta231.Burrow.desktop .
ln -sf usr/share/icons/hicolor/scalable/apps/io.github.nideta231.Burrow.svg .
ln -sf io.github.nideta231.Burrow.svg .DirIcon
cat > AppRun <<'EOF'
#!/bin/sh
HERE="$(dirname "$(readlink -f "$0")")"
exec "$HERE/usr/bin/burrow" "$@"
EOF
chmod +x AppRun
cd ../..
TOOL=build-appimage/appimagetool
if [ ! -x "$TOOL" ]; then
  curl -fsSL -o "$TOOL" "https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-${ARCH}.AppImage"
  chmod +x "$TOOL"
fi
OUT="dist/Burrow-${VERSION}-${ARCH}.AppImage"
ARCH=$ARCH "$TOOL" --appimage-extract-and-run build-appimage/AppDir "$OUT"
(cd dist && sha256sum "$(basename "$OUT")" > "$(basename "$OUT").sha256")
ls -la dist
