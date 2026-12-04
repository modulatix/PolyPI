#!/bin/sh
# Cross-build SDL3 for Raspberry Pi. Usage: scripts/build_sdl3.sh [armhf|arm64]   (default: both)
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
for ARCH in ${1:-armhf arm64}; do
  [ -d "$ROOT/build/deps/sysroots/bookworm-$ARCH/usr/include" ] || python3 -I "$ROOT/scripts/make_sysroot.py" "$ARCH" "$ROOT/build/deps/sysroots/bookworm-$ARCH"
  cmake -S "$ROOT/external/SDL" -B "$ROOT/build/deps/sdl3-build/$ARCH" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/rpi-$ARCH.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$ROOT/build/deps/sdl3/$ARCH" \
    -DSDL_UNIX_CONSOLE_BUILD=ON \
    -DSDL_X11=OFF -DSDL_WAYLAND=OFF \
    -DSDL_KMSDRM=ON -DSDL_OPENGLES=ON -DSDL_OPENGL=OFF -DSDL_VULKAN=OFF \
    -DSDL_ALSA=ON -DSDL_PULSEAUDIO=OFF -DSDL_PIPEWIRE=OFF -DSDL_JACK=OFF -DSDL_SNDIO=OFF \
    -DSDL_SHARED=ON -DSDL_STATIC=ON \
    -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
  cmake --build "$ROOT/build/deps/sdl3-build/$ARCH"
  cmake --install "$ROOT/build/deps/sdl3-build/$ARCH"
done
