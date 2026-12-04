#!/usr/bin/env bash
# Packs the macOS build into PolyPI.app: the polypi program, SDL3 (from Homebrew) in Frameworks/, the icon,
# and the stock card content (System/: fonts, themes...) that the app copies onto a new card at start.
# Run by the "macos_app" CMake target:  cmake --build --preset host --target macos_app
#
#   scripts/make_macos_app.sh <polypi binary> <out dir> [version]     -> <out dir>/PolyPI.app
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$1"
OUT="$2"
VERSION="${3:-0.0}"
APP="$OUT/PolyPI.app"
C="$APP/Contents"

rm -rf "$APP"
mkdir -p "$C/MacOS" "$C/Frameworks" "$C/Resources"
cp "$BIN" "$C/MacOS/polypi"

# SDL3: the dylib the program was linked against, inside the bundle, found through @rpath.
SDL_PATH="$(otool -L "$BIN" | awk '/libSDL3[^ ]*\.dylib/ { print $1; exit }')"
[ -n "$SDL_PATH" ] || { echo "make_macos_app: polypi is not linked against SDL3" >&2; exit 1; }
SDL_FILE="$(basename "$SDL_PATH")"
cp -L "$SDL_PATH" "$C/Frameworks/$SDL_FILE"
chmod u+w "$C/Frameworks/$SDL_FILE"
install_name_tool -id "@rpath/$SDL_FILE" "$C/Frameworks/$SDL_FILE"
install_name_tool -change "$SDL_PATH" "@rpath/$SDL_FILE" "$C/MacOS/polypi"
install_name_tool -add_rpath "@executable_path/../Frameworks" "$C/MacOS/polypi" 2>/dev/null || true

cp "$ROOT/packaging/macos/PolyPI.icns" "$C/Resources/PolyPI.icns"
rsync -a --exclude .gitkeep --exclude .DS_Store "$ROOT/external/tracker-ce/sd-card/" "$C/Resources/sd-card/"

# The oldest macOS the binaries run on (from the SDL dylib and the program, whichever is newer).
minos() { otool -l "$1" | awk '/LC_BUILD_VERSION/ { f = 1 } f && /minos/ { print $2; exit }'; }
MIN="$(printf '%s\n%s\n' "$(minos "$C/MacOS/polypi")" "$(minos "$C/Frameworks/$SDL_FILE")" | sort -V | tail -1)"

sed -e "s/@VERSION@/$VERSION/g" -e "s/@MINOS@/${MIN:-11.0}/g" "$ROOT/packaging/macos/Info.plist.in" > "$C/Info.plist"
printf 'APPL????' > "$C/PkgInfo"

# Ad-hoc signature (Apple Silicon runs only signed code; the dylib's was broken by install_name_tool).
codesign --force --sign - "$C/Frameworks/$SDL_FILE" >/dev/null
codesign --force --sign - --identifier io.github.modulatix.polypi "$APP" >/dev/null
echo "make_macos_app: $APP (macOS ${MIN:-?}+, $(du -sh "$APP" | cut -f1))"
