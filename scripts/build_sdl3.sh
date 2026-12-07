#!/bin/sh
# Cross-build SDL3 for Raspberry Pi and the Linux PC.
# Usage: scripts/build_sdl3.sh [armhf|arm64|amd64|i386|macos]...   (default: armhf arm64)
#   armhf, arm64: the Pi (cmake/rpi-<arch>.cmake); amd64, i386: a Linux PC (cmake/linux-x86_64.cmake, linux-i686.cmake)
#
# macos: SDL3 for the macOS app that is handed out (scripts/make_macos_package.sh) instead of Homebrew's, which
# is built for the macOS it runs on: arm64 + x86_64, for macOS $POLYPI_MACOS_MIN (default 13.0) and later,
# into build/deps/sdl3/macos.
#
# One libSDL3.so for the console and the desktop: KMSDRM + GLES (the console), Wayland (+ libdecor) and X11
# (a desktop session), ALSA, PipeWire and PulseAudio; a PC's also has desktop OpenGL. Everything but ALSA is loaded at run time
# (SDL_DEPS_SHARED), so a Lite image without X11/Wayland/PipeWire libraries runs it unchanged. SDL picks
# the video driver (PolyPI asks for Wayland first in a Wayland session: src/frontend/SdlVideo.cpp).
# Wayland needs a wayland-scanner for this Mac: built here from Debian's wayland source (Homebrew's
# wayland formula is Linux-only) into build/deps/host/bin.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEPS="$ROOT/build/deps"
ARCHS="${*:-armhf arm64}"

case " $ARCHS " in
  *" macos "*)
    MIN="${POLYPI_MACOS_MIN:-13.0}"
    cmake -S "$ROOT/external/SDL" -B "$DEPS/sdl3-build/macos" -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX="$DEPS/sdl3/macos" \
      -DCMAKE_OSX_DEPLOYMENT_TARGET="$MIN" -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" \
      -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
    cmake --build "$DEPS/sdl3-build/macos"
    cmake --install "$DEPS/sdl3-build/macos"
    ARCHS="$(echo " $ARCHS " | sed 's/ macos / /g')"
    ;;
esac
[ -n "$(echo "$ARCHS" | tr -d ' ')" ] || exit 0

# ---- host wayland-scanner: scanner.c + wayland-util.c against expat (the macOS SDK; Linux: libexpat1-dev)
SCANNER="$DEPS/host/bin/wayland-scanner"
if [ ! -x "$SCANNER" ]; then
  WL=wayland-1.21.0
  mkdir -p "$DEPS/host/src" "$DEPS/host/bin"
  if [ ! -d "$DEPS/host/src/$WL" ]; then
    curl -fsSL -o "$DEPS/host/src/$WL.tar.gz" "https://deb.debian.org/debian/pool/main/w/wayland/wayland_1.21.0.orig.tar.gz"
    tar -xzf "$DEPS/host/src/$WL.tar.gz" -C "$DEPS/host/src"
  fi
  S="$DEPS/host/src/$WL"
  sed -e 's/@WAYLAND_VERSION_MAJOR@/1/' -e 's/@WAYLAND_VERSION_MINOR@/21/' -e 's/@WAYLAND_VERSION_MICRO@/0/' \
    -e 's/@WAYLAND_VERSION@/1.21.0/' "$S/src/wayland-version.h.in" > "$DEPS/host/src/wayland-version.h"
  cc -O2 -o "$SCANNER" -I"$DEPS/host/src" -I"$S/src" -I"$S" -DHAVE_STRNDUP \
    "$S/src/scanner.c" "$S/src/wayland-util.c" -lexpat
fi

for ARCH in $ARCHS; do
  SYSROOT="$DEPS/sysroots/bookworm-$ARCH"
  want="$(sed -n 's/^SYSROOT_VERSION = //p' "$ROOT/scripts/make_sysroot.py")"
  have="$(cat "$SYSROOT/.sysroot-version" 2>/dev/null || echo 1)"
  if [ ! -d "$SYSROOT/usr/include" ] || [ "$have" != "$want" ]; then
    python3 -I "$ROOT/scripts/make_sysroot.py" "$ARCH" "$SYSROOT"
  fi
  case "$ARCH" in
    armhf|arm64) TOOLCHAIN="rpi-$ARCH"; GL=OFF ;;   # the Pi: OpenGL ES only
    amd64) TOOLCHAIN=linux-x86_64; GL=ON ;;         # a PC: desktop OpenGL too (GLX, NVIDIA's driver...)
    i386) TOOLCHAIN=linux-i686; GL=ON ;;
    *) echo "build_sdl3: unknown architecture $ARCH (armhf, arm64, amd64, i386, macos)" >&2; exit 2 ;;
  esac
  cmake -S "$ROOT/external/SDL" -B "$DEPS/sdl3-build/$ARCH" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/$TOOLCHAIN.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$DEPS/sdl3/$ARCH" \
    -DSDL_UNIX_CONSOLE_BUILD=ON -DSDL_DEPS_SHARED=ON \
    -DSDL_KMSDRM=ON -DSDL_OPENGLES=ON -DSDL_OPENGL=$GL -DSDL_VULKAN=OFF \
    -DSDL_WAYLAND=ON -DSDL_WAYLAND_LIBDECOR=ON -DWAYLAND_SCANNER="$SCANNER" \
    -DSDL_X11=ON -DSDL_X11_XTEST=OFF -DSDL_FRIBIDI=OFF -DSDL_LIBTHAI=OFF \
    -DSDL_ALSA=ON -DSDL_PULSEAUDIO=ON -DSDL_PIPEWIRE=ON -DSDL_JACK=OFF -DSDL_SNDIO=OFF \
    -DSDL_SHARED=ON -DSDL_STATIC=ON \
    -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
  cmake --build "$DEPS/sdl3-build/$ARCH"
  cmake --install "$DEPS/sdl3-build/$ARCH"
done
