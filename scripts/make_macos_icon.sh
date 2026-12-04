#!/usr/bin/env bash
# Renders the app icon: packaging/macos/PolyPI.svg (made by make_icon_svg.py) -> PolyPI.icns.
# Needs rsvg-convert (brew install librsvg); the .icns is kept in git, so building the app does not.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
D="$ROOT/packaging/macos"
python3 -I "$D/make_icon_svg.py" "$D/PolyPI.svg"
SET="$(mktemp -d)/PolyPI.iconset"
mkdir -p "$SET"
for s in 16 32 128 256 512; do
  rsvg-convert -w $s -h $s "$D/PolyPI.svg" -o "$SET/icon_${s}x${s}.png"
  rsvg-convert -w $((s * 2)) -h $((s * 2)) "$D/PolyPI.svg" -o "$SET/icon_${s}x${s}@2x.png"
done
iconutil -c icns "$SET" -o "$D/PolyPI.icns"
rm -rf "$(dirname "$SET")"
echo "make_macos_icon: $D/PolyPI.icns"
