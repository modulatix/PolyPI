#!/usr/bin/env bash
# Fill the directory that plays the tracker's SD card with the stock card content from
# tracker-ce/sd-card/ (System/: fonts, themes, texts, synth patches, envelopes...).
#
#   scripts/fill_sd.sh [dir]
#
# dir defaults to what polypi uses without --sd / [storage] root: ~/PolyPI, or ~/PolyPI-SD when
# ~/PolyPI is this source tree. The directory is created if needed. Existing files of the stock content
# are updated; the user's own files (projects, samples...) are never touched or deleted.
# tracker-ce/ is only read.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC="$ROOT/external/tracker-ce/sd-card"

default_dir() {
  local d="$HOME/PolyPI"
  if [[ -f "$d/CMakeLists.txt" && -d "$d/external/tracker-ce" ]]; then
    d="$HOME/PolyPI-SD"
  fi
  printf '%s\n' "$d"
}

DEST="${1:-$(default_dir)}"
DEST="${DEST/#\~/$HOME}"

if [[ ! -d "$SRC/System" ]]; then
  echo "fill_sd: no stock card content in $SRC" >&2
  exit 1
fi
case "$(cd "$(dirname "$DEST")" 2>/dev/null && pwd)/$(basename "$DEST")" in
  "$ROOT"|"$ROOT"/external*|"$ROOT"/src*)
    echo "fill_sd: refusing to fill $DEST (inside the PolyPI sources)" >&2
    exit 1 ;;
esac

mkdir -p "$DEST"
# No --delete: the card is the user's. Placeholders and host metadata stay out.
rsync -rt --exclude '.gitkeep' --exclude '.DS_Store' "$SRC/" "$DEST/"

echo "fill_sd: $DEST filled from tracker-ce/sd-card (System content version $(cat "$SRC/System/version.txt"))"
