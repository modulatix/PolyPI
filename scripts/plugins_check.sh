#!/usr/bin/env bash
# Check of the native synth engines and Sample Editor effects.
#
#   scripts/plugins_check.sh [--build DIR] [--out DIR] [--projects CARD]
#
# 1. polypi_plugins_test on a fresh card: the synth list is exactly CHIP, OXIDE and the external engines of
#    POLYPI_EXTRA_SYNTHS; notes of each engine (and OXIDE with a sample) through the sequencer into a WAV "sound card": not silent, not clipped;
#    every effect stub in /System/Effects loaded like "Load Effect..." and applied to a test sample.
# 2. scripts/ptfx_stub_check.py: the stub headers match what editor-fx-sdk/ptfx_builder.py would write.
# 3. --projects CARD: opens every project in CARD/Projects (on a copy) and plays its song a few seconds,
#    with a table of the synth parts the patterns use and whether their saved engine is available
#    (plus the test's own project with a synth part saved on ACD).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/host/bin"
OUT="$ROOT/build/plugins-check"
PROJECTS=""
while [ $# -gt 0 ]; do
  case "$1" in
    --build) BUILD="$2"; shift 2 ;;
    --out) OUT="$2"; shift 2 ;;
    --projects) PROJECTS="$2"; shift 2 ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done
[ -x "$BUILD/polypi_plugins_test" ] || { echo "no $BUILD/polypi_plugins_test (ninja -C $BUILD polypi_plugins_test)" >&2; exit 2; }

rm -rf "$OUT"
mkdir -p "$OUT"
"$ROOT/scripts/fill_sd.sh" "$OUT/sd" >/dev/null

echo "== polypi_plugins_test (synths into a WAV device, Sample Editor effects)"
if "$BUILD/polypi_plugins_test" "$OUT/sd" "$OUT/test" >"$OUT/plugins-test.log" 2>&1; then
  grep -E "pluginstest .*(synth engines|part 1:|clipped samples|OXIDE slot|  [A-Z].*frames|PASS)" "$OUT/test/plugins-test.log" | sed 's/^\[[^]]*\] I pluginstest /  /'
else
  grep -E "FAIL" "$OUT/test/plugins-test.log" >&2 || tail -20 "$OUT/plugins-test.log" >&2
  echo "FAIL: polypi_plugins_test ($OUT/test/plugins-test.log)" >&2
  exit 1
fi

echo "== .ptfx stub headers vs ptfx_builder.py"
python3 -I "$ROOT/scripts/ptfx_stub_check.py" "$ROOT/external/tracker-ce/editor-fx-sdk" "$OUT/sd/System/Effects" | sed 's/^/  /'

if [ -n "$PROJECTS" ]; then
  echo "== projects in $PROJECTS (a copy; 5 s each)"
  rsync -a --delete "$PROJECTS/" "$OUT/projects-card/"
  # plus the test's project whose synth part was saved on ACD (a factory engine that is not here)
  rsync -a "$OUT/sd/Projects/PolyPI T8 Factory Synth" "$OUT/projects-card/Projects/"
  if ! "$BUILD/polypi_plugins_test" --projects "$OUT/projects-card" "$OUT/projects" --seconds 5 >"$OUT/projects.log" 2>&1; then
    grep -E "^\||projects," "$OUT/projects.log" || tail -20 "$OUT/projects.log"
    echo "FAIL: projects ($OUT/projects.log)" >&2
    exit 1
  fi
  grep -E "^\||projects," "$OUT/projects.log"
fi
echo "PASS"
