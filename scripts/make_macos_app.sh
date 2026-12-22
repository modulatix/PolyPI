#!/usr/bin/env bash
# Packs the macOS build into PolyPI.app: the polypi program, the SDL3 it was linked against (Homebrew's in
# the host preset, build/deps/sdl3/macos in macos-release) in Frameworks/, the icon, and the stock card content
# (System/: fonts, themes...) and the synths and effects that the app copies onto the card, and the kit to build
# more of them (sdk/README.md).
# Run by the "macos_app" CMake target:  cmake --build --preset host --target macos_app
#
#   scripts/make_macos_app.sh <polypi binary> <out dir> [version]     -> <out dir>/PolyPI.app
#
# Signed ad-hoc (codesign -s -) unless MACOS_SIGN_IDENTITY names a certificate in the keychain ("Developer ID
# Application: ..."): then with the hardened runtime, a secure timestamp and packaging/macos/PolyPI.entitlements,
# ready for notarization (scripts/make_macos_package.sh).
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

# SDL3: the dylib the program was linked against, inside the bundle, found through @rpath. Homebrew's is
# referenced by its path; one built by CMake (build/deps/sdl3/macos) as @rpath/..., found in the build's rpaths.
SDL_REF="$(otool -L "$BIN" | awk '/libSDL3[^ ]*\.dylib/ { print $1; exit }')"
[ -n "$SDL_REF" ] || { echo "make_macos_app: polypi is not linked against SDL3" >&2; exit 1; }
rpaths() { otool -l "$1" | awk '/cmd LC_RPATH/ { f = 1 } f && $1 == "path" { print $2; f = 0 }' | sort -u; } # once per path in a universal binary
SDL_PATH="$SDL_REF"
if [ "${SDL_REF#@rpath/}" != "$SDL_REF" ]; then
  SDL_PATH=""
  for rp in $(rpaths "$BIN"); do
    [ -f "$rp/${SDL_REF#@rpath/}" ] && { SDL_PATH="$rp/${SDL_REF#@rpath/}"; break; }
  done
  [ -n "$SDL_PATH" ] || { echo "make_macos_app: $SDL_REF not found in the rpaths of $BIN" >&2; exit 1; }
fi
SDL_FILE="$(basename "$SDL_REF")"
cp -L "$SDL_PATH" "$C/Frameworks/$SDL_FILE"
chmod u+w "$C/Frameworks/$SDL_FILE"
install_name_tool -id "@rpath/$SDL_FILE" "$C/Frameworks/$SDL_FILE"
[ "$SDL_REF" = "@rpath/$SDL_FILE" ] || install_name_tool -change "$SDL_REF" "@rpath/$SDL_FILE" "$C/MacOS/polypi"
# Only the bundle's own Frameworks/: no rpath into the build machine's directories.
for rp in $(rpaths "$C/MacOS/polypi"); do
  install_name_tool -delete_rpath "$rp" "$C/MacOS/polypi"
done
install_name_tool -add_rpath "@executable_path/../Frameworks" "$C/MacOS/polypi"

cp "$ROOT/packaging/macos/PolyPI.icns" "$C/Resources/PolyPI.icns"
rsync -a --exclude .gitkeep --exclude .DS_Store "$ROOT/external/tracker-ce/sd-card/" "$C/Resources/sd-card/"
# Plugin files (src/plugins) are data for the app: sealed as resources, their modules ad-hoc signed inside.
mkdir -p "$C/Resources/plugins"
cp "$(dirname "$BIN")"/../plugins/* "$C/Resources/plugins/"
"$ROOT/scripts/make_plugin_sdk.sh" "$C/Resources/sdk" "$(dirname "$BIN")/../tracker-src" >/dev/null

# The oldest macOS the binaries run on (from the SDL dylib and the program, whichever is newer).
minos() { otool -l "$1" | awk '/LC_BUILD_VERSION/ { f = 1 } f && /minos/ { print $2; exit }'; }
MIN="$(printf '%s\n%s\n' "$(minos "$C/MacOS/polypi")" "$(minos "$C/Frameworks/$SDL_FILE")" | sort -V | tail -1)"

sed -e "s/@VERSION@/$VERSION/g" -e "s/@MINOS@/${MIN:-11.0}/g" "$ROOT/packaging/macos/Info.plist.in" > "$C/Info.plist"
printf 'APPL????' > "$C/PkgInfo"

# Signature: Apple Silicon runs only signed code, and install_name_tool broke the dylib's. Ad-hoc by default.
IDENTITY="${MACOS_SIGN_IDENTITY:--}"
SIGN=(codesign --force --sign "$IDENTITY")
[ "$IDENTITY" = - ] || SIGN+=(--options runtime --timestamp)
"${SIGN[@]}" "$C/Frameworks/$SDL_FILE" >/dev/null
if [ "$IDENTITY" = - ]; then
  "${SIGN[@]}" --identifier io.github.modulatix.polypi "$APP" >/dev/null
else
  "${SIGN[@]}" --identifier io.github.modulatix.polypi --entitlements "$ROOT/packaging/macos/PolyPI.entitlements" \
    "$APP" >/dev/null
fi
ARCHS="$(lipo -archs "$C/MacOS/polypi" 2>/dev/null || echo "?")"
echo "make_macos_app: $APP (macOS ${MIN:-?}+, $ARCHS, $(du -sh "$APP" | cut -f1), signed: $IDENTITY)"
