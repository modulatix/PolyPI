#!/usr/bin/env bash
# Builds PolyPI.app to hand out and packs it: build/packages/PolyPI-<version>-macos.zip and .dmg.
#
#   scripts/make_macos_package.sh [--no-build] [--no-dmg] [--out DIR]
#
# Unlike the host preset's app (Homebrew's SDL3, built for the macOS it runs on), this one is the
# macos-release preset: arm64 + x86_64, macOS 13 and later, with SDL3 built from external/SDL for the same
# (scripts/build_sdl3.sh macos). Needs Xcode's command line tools, cmake and ninja.
#
# Signing (scripts/make_macos_app.sh): ad-hoc unless MACOS_SIGN_IDENTITY names a Developer ID certificate in
# the keychain. Notarization runs when the identity is set and so are MACOS_NOTARY_APPLE_ID,
# MACOS_NOTARY_TEAM_ID and MACOS_NOTARY_PASSWORD (an app-specific password): the app and the .dmg are
# submitted with notarytool and stapled. Without them an ad-hoc signed app is opened the first time with
# right-click > Open (macOS 15+: System Settings > Privacy & Security > Open Anyway), or after
#   xattr -dr com.apple.quarantine /Applications/PolyPI.app
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD=1
DMG=1
OUT="$ROOT/build/packages"
while [ $# -gt 0 ]; do
  case "$1" in
    --no-build) BUILD=0; shift ;;
    --no-dmg) DMG=0; shift ;;
    --out) OUT="$2"; shift 2 ;;
    -h|--help) sed -n '2,17p' "$0"; exit 0 ;;
    *) echo "make_macos_package: unknown option $1" >&2; exit 2 ;;
  esac
done
[ "$(uname)" = Darwin ] || { echo "make_macos_package: needs macOS" >&2; exit 1; }

BUILD_DIR="$ROOT/build/macos-release"
if [ "$BUILD" = 1 ]; then
  [ -f "$ROOT/build/deps/sdl3/macos/lib/cmake/SDL3/SDL3Config.cmake" ] || "$ROOT/scripts/build_sdl3.sh" macos
  [ -f "$BUILD_DIR/build.ninja" ] || cmake --preset macos-release -S "$ROOT" >/dev/null
  cmake --build --preset macos-release
fi
APP="$BUILD_DIR/PolyPI.app"
[ -d "$APP" ] || { echo "make_macos_package: $APP is missing (drop --no-build)" >&2; exit 1; }

# The app must not need a newer macOS than the preset's, nor miss an architecture.
MIN="$(/usr/libexec/PlistBuddy -c 'Print :LSMinimumSystemVersion' "$APP/Contents/Info.plist")"
for f in "$APP/Contents/MacOS/polypi" "$APP"/Contents/Frameworks/*.dylib; do
  archs="$(lipo -archs "$f")"
  case " $archs " in *" arm64 "*) ;; *) echo "make_macos_package: $f has no arm64 ($archs)" >&2; exit 1 ;; esac
  case " $archs " in *" x86_64 "*) ;; *) echo "make_macos_package: $f has no x86_64 ($archs)" >&2; exit 1 ;; esac
done
if otool -L "$APP/Contents/MacOS/polypi" | awk '/^\t/ { print $1 }' | grep -vE '^(/usr/lib/|/System/|@rpath/)'; then
  echo "make_macos_package: polypi uses a library outside the system and the bundle (above)" >&2; exit 1
fi

VERSION="$("$ROOT/scripts/version.sh" | tr '~' '-')"
mkdir -p "$OUT"
ZIP="$OUT/PolyPI-$VERSION-macos.zip"
DMG_FILE="$OUT/PolyPI-$VERSION-macos.dmg"
rm -f "$ZIP" "$DMG_FILE"

notarize() { # notarize <file>: submit to Apple's notary service and wait for the verdict
  xcrun notarytool submit "$1" --apple-id "$MACOS_NOTARY_APPLE_ID" --team-id "$MACOS_NOTARY_TEAM_ID" \
    --password "$MACOS_NOTARY_PASSWORD" --wait
}
NOTARIZE=0
if [ -n "${MACOS_SIGN_IDENTITY:-}" ] && [ "${MACOS_SIGN_IDENTITY}" != - ] && [ -n "${MACOS_NOTARY_APPLE_ID:-}" ] &&
   [ -n "${MACOS_NOTARY_TEAM_ID:-}" ] && [ -n "${MACOS_NOTARY_PASSWORD:-}" ]; then
  NOTARIZE=1
fi
codesign --verify --deep --strict "$APP"
if [ "$NOTARIZE" = 1 ]; then
  ditto -c -k --keepParent "$APP" "$OUT/notarize.zip"
  notarize "$OUT/notarize.zip"
  rm -f "$OUT/notarize.zip"
  xcrun stapler staple "$APP"
fi

ditto -c -k --sequesterRsrc --keepParent "$APP" "$ZIP"
if [ "$DMG" = 1 ]; then
  # A disk image with the app and a link to /Applications to drag it onto.
  STAGE="$BUILD_DIR/dmg"
  rm -rf "$STAGE" && mkdir -p "$STAGE"
  ditto "$APP" "$STAGE/PolyPI.app"
  ln -s /Applications "$STAGE/Applications"
  hdiutil create -quiet -volname "PolyPI" -srcfolder "$STAGE" -fs HFS+ -format UDZO -ov "$DMG_FILE"
  rm -rf "$STAGE"
  if [ -n "${MACOS_SIGN_IDENTITY:-}" ] && [ "$MACOS_SIGN_IDENTITY" != - ]; then
    codesign --force --sign "$MACOS_SIGN_IDENTITY" --timestamp "$DMG_FILE"
  fi
  if [ "$NOTARIZE" = 1 ]; then
    notarize "$DMG_FILE"
    xcrun stapler staple "$DMG_FILE"
  fi
fi
signed="ad-hoc signed, not notarized"
[ -n "${MACOS_SIGN_IDENTITY:-}" ] && [ "$MACOS_SIGN_IDENTITY" != - ] && signed="signed: $MACOS_SIGN_IDENTITY"
[ "$NOTARIZE" = 1 ] && signed="$signed, notarized"
echo "make_macos_package: macOS $MIN+, $(lipo -archs "$APP/Contents/MacOS/polypi"), $signed"
for f in "$ZIP" "$DMG_FILE"; do [ -f "$f" ] && echo "  $f ($(du -h "$f" | cut -f1))"; done
exit 0
