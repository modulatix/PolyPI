#!/usr/bin/env bash
# Builds the PolyPI Debian package for Raspberry Pi OS (trixie and bookworm), on macOS or Linux.
#
#   scripts/make_deb.sh <armhf|arm64> [--no-build] [--out DIR]
#     armhf       32-bit Raspberry Pi OS (Pi 2 and later); arm64: 64-bit (Pi 3 and later)
#     --no-build  package what build/rpi-<arch> already has
#     --out DIR   where the .deb goes (default build/packages)
#   -> build/packages/polypi_<version>_<arch>.deb   (version: scripts/version.sh)
#
# Needs: the cross toolchain (clang, lld, LLVM tools: cmake/rpi-common.cmake), dpkg-deb (macOS: brew install
# dpkg). The sysroot and SDL3 are made by scripts/build_sdl3.sh when missing.
#
# What the package installs (nothing is switched on: "sudo polypi-setup" does that, packaging/pi/setup_pi.sh):
#   /usr/lib/polypi/polypi, libSDL3.so.0   the program and its own SDL 3.4 (found through RUNPATH $ORIGIN;
#                                          Debian's SDL3 is older)
#   /usr/lib/polypi/plugins/               PolyPI's synths and effects for this architecture: the program copies them
#                                          to the card (src/plugins/BundledPlugins)
#   /usr/lib/polypi/pi/                    setup_pi.sh and what it installs: the service template, helpers
#   /usr/bin/polypi -> ../lib/polypi/polypi, /usr/sbin/polypi-setup
#   /usr/share/polypi/sd-card              the firmware's card files: a new card is filled from them at start
#                                          (src/storage/CardSeed)
#   /usr/share/polypi/sdk, /usr/bin/polypi-build-plugin   for people who write synths (sdk/README.md)
#   /usr/share/applications/polypi.desktop, the icon, /etc/default/polypi, /etc/security/limits.d/95-polypi.conf
#   /usr/share/doc/polypi/                 copyright, changelog, polypi.ini.example; man pages
set -euo pipefail
umask 022 # the files written here (control, copyright, man pages...) must be 0644 whatever the shell had
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH=""
BUILD=1
OUT="$ROOT/build/packages"
while [ $# -gt 0 ]; do
  case "$1" in
    armhf|arm64) ARCH="$1"; shift ;;
    --no-build) BUILD=0; shift ;;
    --out) OUT="$2"; shift 2 ;;
    -h|--help) sed -n '2,25p' "$0"; exit 0 ;;
    *) echo "make_deb: unknown option $1" >&2; exit 2 ;;
  esac
done
[ -n "$ARCH" ] || { echo "usage: scripts/make_deb.sh <armhf|arm64> [--no-build] [--out DIR]" >&2; exit 2; }
command -v dpkg-deb >/dev/null || { echo "make_deb: dpkg-deb not found (macOS: brew install dpkg)" >&2; exit 1; }

BUILD_DIR="$ROOT/build/rpi-$ARCH"
SDL_LIB="$ROOT/build/deps/sdl3/$ARCH/lib"
if [ "$BUILD" = 1 ]; then
  [ -f "$SDL_LIB/libSDL3.so.0" ] || "$ROOT/scripts/build_sdl3.sh" "$ARCH"
  [ -f "$BUILD_DIR/build.ninja" ] || cmake --preset "rpi-$ARCH" -S "$ROOT" >/dev/null
  cmake --build "$BUILD_DIR" --target polypi
fi
BIN="$BUILD_DIR/bin/polypi"
[ -x "$BIN" ] || { echo "make_deb: $BIN is missing (build it, or drop --no-build)" >&2; exit 1; }

cache() { sed -n "s|^$1:[A-Z]*=||p" "$BUILD_DIR/CMakeCache.txt"; }
STRIP="$(cache CMAKE_STRIP)"
READELF="$(dirname "$STRIP")/llvm-readelf"
[ -x "$READELF" ] || READELF="$(command -v llvm-readelf || command -v readelf)"
VERSION="$("$ROOT/scripts/version.sh")"
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || date +%s)}"

STAGE="$ROOT/build/deb/$ARCH"
P="$STAGE/root"
rm -rf "$STAGE"
mkdir -p "$P/DEBIAN" "$P/usr/lib/polypi/pi" "$P/usr/lib/polypi/plugins" "$P/usr/bin" "$P/usr/sbin" "$P/usr/share/polypi" \
  "$P/usr/share/applications" "$P/usr/share/icons/hicolor/scalable/apps" "$P/usr/share/doc/polypi" \
  "$P/etc/default" "$P/etc/security/limits.d"

# ---- the program and its SDL3 (stripped: the package is for running, not debugging)
install -m 755 "$BIN" "$P/usr/lib/polypi/polypi"
install -m 644 "$(cd "$SDL_LIB" && pwd -P)/$(readlink "$SDL_LIB/libSDL3.so.0" || echo libSDL3.so.0)" \
  "$P/usr/lib/polypi/libSDL3.so.0"
"$STRIP" --strip-all --remove-section=.comment "$P/usr/lib/polypi/polypi"
"$STRIP" --strip-unneeded --remove-section=.comment "$P/usr/lib/polypi/libSDL3.so.0"
ln -s ../lib/polypi/polypi "$P/usr/bin/polypi"

# ---- its synths and effects, and the kit to build more
install -m 644 "$BUILD_DIR"/plugins/* "$P/usr/lib/polypi/plugins/"
"$ROOT/scripts/make_plugin_sdk.sh" "$P/usr/share/polypi/sdk" "$BUILD_DIR/tracker-src" >/dev/null
chmod -R u=rwX,go=rX "$P/usr/share/polypi/sdk"
ln -s ../share/polypi/sdk/build_plugin.sh "$P/usr/bin/polypi-build-plugin"

# ---- setup (packaging/pi, the same files scripts/deploy_pi.sh copies to ~/polypi/pi)
for f in setup_pi.sh governor.sh stopped.sh desktop_start.sh; do
  install -m 755 "$ROOT/packaging/pi/$f" "$P/usr/lib/polypi/pi/$f"
done
for f in polypi.service polypi.desktop polypi.default; do
  install -m 644 "$ROOT/packaging/pi/$f" "$P/usr/lib/polypi/pi/$f"
done
install -m 755 "$ROOT/packaging/deb/polypi-setup" "$P/usr/sbin/polypi-setup"
install -m 644 "$ROOT/packaging/pi/polypi.default" "$P/etc/default/polypi"
install -m 644 "$ROOT/packaging/deb/95-polypi.conf" "$P/etc/security/limits.d/95-polypi.conf"

# ---- the desktop: menu entry and icon
sed -e 's|@DIR@/polypi|/usr/bin/polypi|g' -e 's|^TryExec=.*|TryExec=polypi|' \
  -e '/^# Skipped when the program is gone/d' "$ROOT/packaging/pi/polypi.desktop" \
  > "$P/usr/share/applications/polypi.desktop"
install -m 644 "$ROOT/packaging/macos/PolyPI.svg" "$P/usr/share/icons/hicolor/scalable/apps/polypi.svg"

# ---- the firmware's card files
# (only files: the firmware makes its directories itself, and CardSeed copies files)
rsync -a --exclude .gitkeep --exclude .DS_Store --exclude '._*' "$ROOT/external/tracker-ce/sd-card/" \
  "$P/usr/share/polypi/sd-card/"
find "$P/usr/share/polypi/sd-card" -type f -exec chmod 644 {} +
find "$P/usr/share/polypi/sd-card" -depth -type d -empty -delete

# ---- documentation
mkdir -p "$P/usr/share/man/man1" "$P/usr/share/man/man8" "$P/usr/share/lintian/overrides"
gzip -9n < "$ROOT/packaging/deb/polypi.1" > "$P/usr/share/man/man1/polypi.1.gz"
gzip -9n < "$ROOT/packaging/deb/polypi-build-plugin.1" > "$P/usr/share/man/man1/polypi-build-plugin.1.gz"
gzip -9n < "$ROOT/packaging/deb/polypi-setup.8" > "$P/usr/share/man/man8/polypi-setup.8.gz"
install -m 644 "$ROOT/packaging/deb/lintian-overrides" "$P/usr/share/lintian/overrides/polypi"
D="$P/usr/share/doc/polypi"
install -m 644 "$ROOT/packaging/polypi.ini.example" "$D/polypi.ini.example"
awk -v lic="$ROOT/external/tracker-ce/LICENSE" '
  $0 == "@POLYPI_TRACKER_LICENSE@" {
    while ((getline line < lic) > 0) { sub(/\r$/, "", line); print (line == "" ? " ." : " " line) }
    next }
  { print }' "$ROOT/packaging/deb/copyright.in" > "$D/copyright"
{
  echo "polypi ($VERSION) unstable; urgency=medium"
  echo
  echo "  * Built from $(git -C "$ROOT" describe --tags --match 'v[0-9]*' --always --dirty 2>/dev/null || echo "a source tree")."
  echo "    Changes: https://github.com/modulatix/PolyPI/commits"
  echo
  echo " -- ${DEB_MAINTAINER:-PolyPI <modulatix@users.noreply.github.com>}  $(LC_ALL=C date -u -r "$SOURCE_DATE_EPOCH" '+%a, %d %b %Y %H:%M:%S +0000' 2>/dev/null || LC_ALL=C date -u -d "@$SOURCE_DATE_EPOCH" '+%a, %d %b %Y %H:%M:%S +0000')"
} | gzip -9n > "$D/changelog.gz"

# ---- dependencies: the libraries the program, SDL3 and the plugins are linked against (everything SDL loads at run time
# is below). An unknown library fails the build, so a new one cannot slip into the package unnoticed.
"$ROOT/scripts/plugin_modules.sh" "$STAGE/modules" "$P"/usr/lib/polypi/plugins/*
binaries=("$P/usr/lib/polypi/polypi" "$P/usr/lib/polypi/libSDL3.so.0" "$STAGE"/modules/*)
needed="$("$READELF" -d "${binaries[@]}" |
  sed -n 's/.*(NEEDED).*\[\(.*\)\].*/\1/p' | sort -u)"
glibc="$("$READELF" -V "${binaries[@]}" |
  grep -oE 'GLIBC_[0-9]+\.[0-9]+' | sed 's/GLIBC_//' | sort -t. -k1,1n -k2,2n | tail -1)"
deps=("libc6 (>= $glibc)")
for lib in $needed; do
  case "$lib" in
    libc.so.6|libm.so.6|libpthread.so.0|libdl.so.2|librt.so.1|ld-linux*) ;;
    libSDL3.so.0) ;;
    libstdc++.so.6) deps+=("libstdc++6 (>= 12)") ;;
    libgcc_s.so.1) deps+=("libgcc-s1 (>= 3.0)") ;;
    libasound.so.2) deps+=("libasound2t64 (>= 1.2.8) | libasound2 (>= 1.2.8)") ;; # renamed in trixie
    *) echo "make_deb: no Debian package known for $lib (add it to scripts/make_deb.sh)" >&2; exit 1 ;;
  esac
done
# SDL3 loads these at run time: KMSDRM (DRM, GBM, EGL, GLES and Mesa's drivers) and udev for the console.
# The desktop's Wayland, X11, PipeWire and PulseAudio libraries come with the desktop.
deps+=("libdrm2" "libgbm1" "libegl1" "libgles2" "libgl1-mesa-dri" "libudev1")
DEPENDS="$(printf '%s, ' "${deps[@]}")"
DEPENDS="${DEPENDS%, }"

# ---- control
SIZE="$(du -sk "$P/usr" "$P/etc" | awk '{ s += $1 } END { print s }')"
cat > "$P/DEBIAN/control" <<EOF
Package: polypi
Version: $VERSION
Architecture: $ARCH
Maintainer: ${DEB_MAINTAINER:-PolyPI <modulatix@users.noreply.github.com>}
Installed-Size: $SIZE
Depends: $DEPENDS
Suggests: g++
Section: sound
Priority: optional
Homepage: https://github.com/modulatix/PolyPI
Description: Polyend Tracker CE on a Raspberry Pi, played from the keyboard
 PolyPI runs the Polyend Tracker CE firmware (Tracker+ feature set) as an
 ordinary program: on the console it takes the whole HDMI screen (KMSDRM) and
 plays through ALSA; on a desktop it is a window (Wayland or X11) and plays
 through PipeWire. The whole tracker is played from a USB keyboard; USB MIDI
 devices work too.
 .
 Synths and sample effects are files on its card; polypi-build-plugin makes
 your own from the sources for the hardware (it needs g++).
 .
 Installing the package switches nothing on. "sudo polypi-setup" sets the Pi
 up and chooses how PolyPI starts: on the console at boot (--service), as a
 window of the desktop at login (--desktop), or not at all.
EOF
printf '/etc/default/polypi\n/etc/security/limits.d/95-polypi.conf\n' > "$P/DEBIAN/conffiles"
for f in postinst prerm postrm; do install -m 755 "$ROOT/packaging/deb/$f" "$P/DEBIAN/$f"; done
(cd "$P" && find usr etc -type f | LC_ALL=C sort | while read -r f; do
  if command -v md5sum >/dev/null; then md5sum "$f"; else echo "$(md5 -q "$f")  $f"; fi
done) > "$P/DEBIAN/md5sums"
chmod 644 "$P/DEBIAN/md5sums" "$P/DEBIAN/control" "$P/DEBIAN/conffiles"
find "$P" -type d -exec chmod 755 {} +

mkdir -p "$OUT"
DEB="$OUT/polypi_${VERSION}_${ARCH}.deb"
rm -f "$DEB"
dpkg-deb --root-owner-group -Zxz --build "$P" "$DEB" >/dev/null
echo "make_deb: $DEB ($(du -h "$DEB" | cut -f1)); Depends: $DEPENDS"
