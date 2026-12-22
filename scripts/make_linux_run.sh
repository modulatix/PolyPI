#!/usr/bin/env bash
# Builds PolyPI for a Linux PC as a self-extracting installer (.run), on macOS or Linux.
#
#   scripts/make_linux_run.sh <x86_64|i686> [--no-build] [--out DIR]
#     x86_64      64-bit x86 PC (preset linux-x86_64);  i686: 32-bit x86 with SSE2 (preset linux-i686)
#     --no-build  package what build/linux-<arch> already has
#     --out DIR   where the .run goes (default build/packages)
#   -> build/packages/PolyPI-<version>-<arch>.run   (version: scripts/version.sh)
#
# Needs: the cross toolchain (clang, lld, LLVM tools: cmake/rpi-common.cmake), python3. The sysroot and SDL3 are
# made by scripts/build_sdl3.sh when missing.
#
# The .run is packaging/linux/installer.sh (POSIX sh: install, update, uninstall, run without installing; its
# --help) followed by a tar.gz of:
#   polypi, libSDL3.so.0        the program and its own SDL 3.4 (RUNPATH $ORIGIN)
#   plugins/                    PolyPI's synths and effects: the program copies them to the card (src/plugins)
#   sdk/                        build_plugin.sh and what it needs, for people who write synths (sdk/README.md)
#   sd-card/                    the firmware's card files: a new card is filled from them (src/storage/CardSeed)
#   polypi.svg                  the icon of the menu entry
#   polypi.ini.example, README, licenses/
set -euo pipefail
umask 022
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH=""
BUILD=1
OUT="$ROOT/build/packages"
while [ $# -gt 0 ]; do
  case "$1" in
    x86_64|i686) ARCH="$1"; shift ;;
    --no-build) BUILD=0; shift ;;
    --out) OUT="$2"; shift 2 ;;
    -h|--help) sed -n '2,21p' "$0"; exit 0 ;;
    *) echo "make_linux_run: unknown option $1" >&2; exit 2 ;;
  esac
done
[ -n "$ARCH" ] || { echo "usage: scripts/make_linux_run.sh <x86_64|i686> [--no-build] [--out DIR]" >&2; exit 2; }
case "$ARCH" in x86_64) DEB_ARCH=amd64 ;; i686) DEB_ARCH=i386 ;; esac

PRESET="linux-$ARCH"
BUILD_DIR="$ROOT/build/$PRESET"
SDL_LIB="$ROOT/build/deps/sdl3/$DEB_ARCH/lib"
if [ "$BUILD" = 1 ]; then
  [ -f "$SDL_LIB/libSDL3.so.0" ] || "$ROOT/scripts/build_sdl3.sh" "$DEB_ARCH"
  [ -f "$BUILD_DIR/build.ninja" ] || cmake --preset "$PRESET" -S "$ROOT" >/dev/null
  cmake --build "$BUILD_DIR" --target polypi
fi
BIN="$BUILD_DIR/bin/polypi"
[ -x "$BIN" ] || { echo "make_linux_run: $BIN is missing (build it, or drop --no-build)" >&2; exit 1; }

cache() { sed -n "s|^$1:[A-Z]*=||p" "$BUILD_DIR/CMakeCache.txt"; }
STRIP="$(cache CMAKE_STRIP)"
READELF="$(dirname "$STRIP")/llvm-readelf"
[ -x "$READELF" ] || READELF="$(command -v llvm-readelf || command -v readelf)"
VERSION="$("$ROOT/scripts/version.sh")"
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || date +%s)}"

STAGE="$ROOT/build/run/$ARCH"
P="$STAGE/polypi"
rm -rf "$STAGE"
mkdir -p "$P/licenses" "$P/plugins"

# ---- the program and its SDL3, stripped
install -m 755 "$BIN" "$P/polypi"
install -m 644 "$(cd "$SDL_LIB" && pwd -P)/$(readlink "$SDL_LIB/libSDL3.so.0" || echo libSDL3.so.0)" "$P/libSDL3.so.0"
"$STRIP" --strip-all --remove-section=.comment "$P/polypi"
"$STRIP" --strip-unneeded --remove-section=.comment "$P/libSDL3.so.0"
install -m 644 "$BUILD_DIR"/plugins/* "$P/plugins/"
"$ROOT/scripts/make_plugin_sdk.sh" "$P/sdk" "$BUILD_DIR/tracker-src" >/dev/null

# ---- what it links against: only libraries every glibc desktop has (an unknown one fails the build), and glibc's
# version, which the installer checks
"$ROOT/scripts/plugin_modules.sh" "$STAGE/modules" "$P"/plugins/*
binaries=("$P/polypi" "$P/libSDL3.so.0" "$STAGE"/modules/*)
needed="$("$READELF" -d "${binaries[@]}" | sed -n 's/.*(NEEDED).*\[\(.*\)\].*/\1/p' | sort -u)"
for lib in $needed; do
  case "$lib" in
    libc.so.6|libm.so.6|libpthread.so.0|libdl.so.2|librt.so.1|ld-linux*) ;;
    libSDL3.so.0|libasound.so.2|libgcc_s.so.1) ;;
    *) echo "make_linux_run: $lib is linked in; only glibc, libasound and libgcc_s are expected" >&2; exit 1 ;;
  esac
done
GLIBC_MIN="$("$READELF" -V "${binaries[@]}" |
  grep -oE 'GLIBC_[0-9]+\.[0-9]+' | sed 's/GLIBC_//' | sort -t. -k1,1n -k2,2n | tail -1)"
if grep -q GLIBCXX_ <<< "$("$READELF" -V "$P/polypi" "$STAGE"/modules/*)"; then
  echo "make_linux_run: polypi or a plugin needs the system's libstdc++ (GLIBCXX_*): it should be linked in" >&2; exit 1
fi

# ---- the card files, the icon, the docs
rsync -a --exclude .gitkeep --exclude .DS_Store --exclude '._*' "$ROOT/external/tracker-ce/sd-card/" "$P/sd-card/"
find "$P/sd-card" -depth -type d -empty -delete
install -m 644 "$ROOT/packaging/macos/PolyPI.svg" "$P/polypi.svg"
install -m 644 "$ROOT/packaging/polypi.ini.example" "$P/polypi.ini.example"
install -m 644 "$ROOT/LICENSE" "$P/licenses/PolyPI.txt"
tr -d '\r' < "$ROOT/external/tracker-ce/LICENSE" > "$P/licenses/tracker-ce.txt"
install -m 644 "$ROOT/build/deps/sdl3/$DEB_ARCH/share/licenses/SDL3/LICENSE.txt" "$P/licenses/SDL3.txt"
cat > "$P/README" <<EOF
PolyPI $VERSION for a Linux PC ($ARCH)
The Polyend Tracker CE firmware (Tracker+) as a program, played from the keyboard.

  ./polypi              start it (--help lists the options; F1 shows the keys, F12 the PolyPI menu)
  sh uninstall.sh       remove this installation (the card ~/PolyPI and the settings stay)
  sdk/build_plugin.sh   build a synth of your own for the card (sdk/README.md; needs g++)

The card: ~/PolyPI (filled with the system files at the first start). The settings: ~/.config/polypi/polypi.ini,
every one of them is in polypi.ini.example. Built from $(git -C "$ROOT" describe --tags --match 'v[0-9]*' --always --dirty 2>/dev/null || echo "a source tree").
https://github.com/modulatix/PolyPI (docs/linux.md, docs/keyboard.md)
EOF
find "$P" -type f -exec chmod u+rw,go+r,go-w {} +
find "$P" -type d -exec chmod 755 {} +

# ---- the payload: a reproducible tar.gz (sorted, owner root, the commit's time, no macOS extended attributes)
PAYLOAD="$STAGE/payload.tar.gz"
python3 -I - "$P" "$PAYLOAD" "$SOURCE_DATE_EPOCH" <<'EOF'
import gzip, os, sys, tarfile
src, out, mtime = sys.argv[1], sys.argv[2], int(sys.argv[3])
paths = []
for d, dirs, files in os.walk(src):
    dirs.sort()
    for n in dirs + sorted(files):
        paths.append(os.path.join(d, n))
paths.sort(key=lambda p: os.path.relpath(p, src).split(os.sep))
with open(out, "wb") as raw, gzip.GzipFile(fileobj=raw, mode="wb", compresslevel=9, mtime=0, filename="") as gz, \
        tarfile.open(fileobj=gz, mode="w", format=tarfile.USTAR_FORMAT) as tar:
    for p in paths:
        ti = tar.gettarinfo(p, arcname=os.path.relpath(p, src))
        ti.uid = ti.gid = 0
        ti.uname = ti.gname = "root"
        ti.mtime = mtime
        ti.mode = 0o755 if ti.isdir() or (ti.mode & 0o100) else 0o644
        if ti.isfile():
            with open(p, "rb") as f:
                tar.addfile(ti, f)
        else:
            tar.addfile(ti)
EOF
python3 -I -c 'import sys; sys.exit(b"\n" not in open(sys.argv[1], "rb").read())' "$PAYLOAD" ||
  { echo "make_linux_run: the payload has no newline byte (the installer finds it by lines)" >&2; exit 1; }

# ---- the installer: the header with its placeholders filled (the same number of lines), then the payload
HEADER="$ROOT/packaging/linux/installer.sh"
LINES="$(wc -l < "$HEADER" | tr -d ' ')"
if command -v sha256sum >/dev/null; then SHA="$(sha256sum "$PAYLOAD" | cut -d' ' -f1)"; else SHA="$(shasum -a 256 "$PAYLOAD" | cut -d' ' -f1)"; fi
CKSUM="$(cksum < "$PAYLOAD" | tr -s ' \t' ' ')"
mkdir -p "$OUT"
RUN="$OUT/PolyPI-$VERSION-$ARCH.run"
sed -e "s|@VERSION@|$VERSION|g" -e "s|@ARCH@|$ARCH|g" -e "s|@PAYLOAD_LINE@|$((LINES + 1))|g" \
  -e "s|@PAYLOAD_SHA256@|$SHA|g" -e "s|@PAYLOAD_CKSUM@|$CKSUM|g" -e "s|@GLIBC_MIN@|$GLIBC_MIN|g" "$HEADER" > "$RUN"
[ "$(wc -l < "$RUN" | tr -d ' ')" = "$LINES" ] || { echo "make_linux_run: the header changed its length" >&2; exit 1; }
if grep -q '@[A-Z_0-9]*@' "$RUN"; then echo "make_linux_run: a placeholder is left in the header" >&2; exit 1; fi
cat "$PAYLOAD" >> "$RUN"
chmod 755 "$RUN"
echo "make_linux_run: $RUN ($(du -h "$RUN" | cut -f1)); needs glibc $GLIBC_MIN+, links $(tr '\n' ' ' <<< "$needed")"
