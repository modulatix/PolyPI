#!/usr/bin/env bash
# Make <dest>: a copy of the pristine upstream external/tracker-ce with patches/*.patch applied.
# external/tracker-ce itself is never modified. Re-running is cheap and only touches files whose content
# changed, so incremental builds stay incremental. CMake runs it at configure time:
#
#   scripts/prepare_tracker.sh <dest>        (the build uses build/<preset>/tracker-src)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC="$ROOT/external/tracker-ce"
DEST="${1:?usage: prepare_tracker.sh <dest>}"
STAGE="$DEST.stage"
PATCHES="$ROOT/patches"

# What the PolyPI build needs from upstream (platforms/, sd-card/ etc. are read from external/tracker-ce directly).
PARTS=(core synth util synth-plugin-sdk editor-fx-sdk version.mk LICENSE)

mkdir -p "$STAGE"
for p in "${PARTS[@]}"; do
  rsync -a --delete "$SRC/$p" "$STAGE/"
done

shopt -s nullglob
for patch in "$PATCHES"/*.patch; do
  # git apply keeps CRLF line endings of the upstream files intact. The ceiling stops it from
  # discovering the PolyPI repository around build/ (it would then silently skip ignored paths).
  if ! GIT_CEILING_DIRECTORIES="$(dirname "$STAGE")" git -C "$STAGE" apply --whitespace=nowarn "$patch"; then
    echo "prepare_tracker: failed to apply $(basename "$patch")" >&2
    exit 1
  fi
done

mkdir -p "$DEST"
for p in "${PARTS[@]}"; do
  rsync -a --checksum --delete "$STAGE/$p" "$DEST/"
done
echo "prepare_tracker: $DEST ready ($(ls "$PATCHES"/*.patch 2>/dev/null | wc -l | tr -d ' ') patches)"
