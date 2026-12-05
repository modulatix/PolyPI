#!/bin/sh
# Cross-build SDL3 for Raspberry Pi. Usage: scripts/build_sdl3.sh [armhf|arm64]   (default: both)
#
# One libSDL3.so for the console and the desktop: KMSDRM + GLES (the console), Wayland (+ libdecor) and X11
# (a desktop session), ALSA, PipeWire and PulseAudio. Everything but ALSA is loaded at run time
# (SDL_DEPS_SHARED), so a Lite image without X11/Wayland/PipeWire libraries runs it unchanged. SDL picks
# the video driver (PolyPI asks for Wayland first in a Wayland session: src/frontend/SdlVideo.cpp).
# Wayland needs a wayland-scanner for this Mac: built here from Debian's wayland source (Homebrew's
# wayland formula is Linux-only) into build/deps/host/bin.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEPS="$ROOT/build/deps"

# ---- host wayland-scanner: scanner.c + wayland-util.c against the macOS SDK's expat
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

for ARCH in ${1:-armhf arm64}; do
  SYSROOT="$DEPS/sysroots/bookworm-$ARCH"
  want="$(sed -n 's/^SYSROOT_VERSION = //p' "$ROOT/scripts/make_sysroot.py")"
  have="$(cat "$SYSROOT/.sysroot-version" 2>/dev/null || echo 1)"
  if [ ! -d "$SYSROOT/usr/include" ] || [ "$have" != "$want" ]; then
    python3 -I "$ROOT/scripts/make_sysroot.py" "$ARCH" "$SYSROOT"
  fi
  cmake -S "$ROOT/external/SDL" -B "$DEPS/sdl3-build/$ARCH" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/rpi-$ARCH.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$DEPS/sdl3/$ARCH" \
    -DSDL_UNIX_CONSOLE_BUILD=ON -DSDL_DEPS_SHARED=ON \
    -DSDL_KMSDRM=ON -DSDL_OPENGLES=ON -DSDL_OPENGL=OFF -DSDL_VULKAN=OFF \
    -DSDL_WAYLAND=ON -DSDL_WAYLAND_LIBDECOR=ON -DWAYLAND_SCANNER="$SCANNER" \
    -DSDL_X11=ON -DSDL_X11_XTEST=OFF -DSDL_FRIBIDI=OFF -DSDL_LIBTHAI=OFF \
    -DSDL_ALSA=ON -DSDL_PULSEAUDIO=ON -DSDL_PIPEWIRE=ON -DSDL_JACK=OFF -DSDL_SNDIO=OFF \
    -DSDL_SHARED=ON -DSDL_STATIC=ON \
    -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
  cmake --build "$DEPS/sdl3-build/$ARCH"
  cmake --install "$DEPS/sdl3-build/$ARCH"
done
