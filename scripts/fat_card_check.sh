#!/usr/bin/env bash
# Runs polypi_sample_order_test on a card that is a real FAT file system: a small FAT32 disk image,
# mounted by macOS. There a directory lists in creation order, as on the Tracker, and macOS keeps the
# extended attributes of every file PolyPI writes in a "._name" file that goes away with "name".
#
#   scripts/fat_card_check.sh [--build DIR] [--stock DIR]
#     --build  directory with polypi_sample_order_test (default build/host/bin)
#     --stock  a stock card (build/stock-sd): every demo project is opened too (a bigger image, ~1.5 min)
#
# macOS only (hdiutil, no sudo). Exit code 77 when the image cannot be made or mounted (ctest: skipped).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/host/bin"
STOCK=""
while [ $# -gt 0 ]; do
  case "$1" in
    --build) BUILD="$2"; shift 2 ;;
    --stock) STOCK="$2"; shift 2 ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done
TEST="$BUILD/polypi_sample_order_test"
[ -x "$TEST" ] || { echo "no $TEST (cmake --build --preset host)" >&2; exit 2; }
if [ "$(uname)" != Darwin ] || ! command -v hdiutil >/dev/null; then
  echo "fat_card_check: needs macOS (hdiutil); skipped"
  exit 77
fi

WORK="$(cd "$(mktemp -d "${TMPDIR:-/tmp}/polypi-fat.XXXXXX")" && pwd -P)"
MNT="$WORK/mnt"
cleanup() {
  if [ -d "$MNT" ]; then
    hdiutil detach -quiet "$MNT" 2>/dev/null || hdiutil detach -force -quiet "$MNT" 2>/dev/null || true
  fi
  # Only once it is unmounted: never remove files through a mounted image.
  mount | grep -q " on $MNT " || rm -rf "$WORK"
}
trap cleanup EXIT

SIZE=64m
[ -n "$STOCK" ] && SIZE=256m
if ! hdiutil create -quiet -size "$SIZE" -fs "MS-DOS FAT32" -volname POLYFAT -layout MBRSPUD "$WORK/fat.dmg" ||
   ! hdiutil attach -quiet -nobrowse -mountpoint "$MNT" "$WORK/fat.dmg"; then
  echo "fat_card_check: cannot make or mount a FAT image; skipped"
  exit 77
fi

"$ROOT/scripts/fill_sd.sh" "$MNT/card" >/dev/null
LOG="$WORK/run.log"
rc=0
"$TEST" "$MNT/card" ${STOCK:+"$STOCK"} >"$LOG" 2>&1 || rc=$?
grep -E " ordertest " "$LOG" | sed 's/^\[ *[0-9.]*\] //' | cut -c1-200
if [ "$rc" = 0 ]; then
  echo "PASS (FAT card)"
else
  echo "FAILED (FAT card, exit $rc)"
fi
exit "$rc"
