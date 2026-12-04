#!/usr/bin/env bash
# MIDI routing with two virtual devices (polypi_midi_test): the router alone, then with the
# firmware and the real audio pipeline - notes in play the instrument, MIDI tracks on channels 1/2 go to
# different devices, clock out at the project's tempo, unplug/replug while playing, clock in from the master.
#
#   scripts/midi_check.sh [--build DIR] [--out DIR]
#     --build  build directory with polypi_midi_test (default build/host/bin)
#     --out    card, logs, output.wav, clock-intervals.txt (default build/midi-check)
# On a Mac with the display asleep run it under `caffeinate -dimsu` (timers of a background process are
# throttled, as for scripts/audio_check.sh).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/host/bin"
OUT="$ROOT/build/midi-check"
while [ $# -gt 0 ]; do
  case "$1" in
    --build) BUILD="$2"; shift 2 ;;
    --out) OUT="$2"; shift 2 ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done
TEST="$BUILD/polypi_midi_test"
[ -x "$TEST" ] || { echo "no $TEST (ninja -C $BUILD polypi_midi_test)" >&2; exit 2; }
rm -rf "$OUT"
mkdir -p "$OUT"
"$ROOT/scripts/fill_sd.sh" "$OUT/sd" >/dev/null
if "$TEST" "$OUT/sd" "$OUT/out" > "$OUT/midi-test.out" 2>&1; then
  grep -E "miditest +(note|Keys|Synth|clock|router|audio)" "$OUT/midi-test.out" | sed 's/^\[[^]]*\] I miditest *//'
  echo "PASS (log: $OUT/out/midi-test.log)"
else
  grep -E "FAIL|miditest +(note|Keys|Synth|clock|router)" "$OUT/midi-test.out" | sed 's/^\[[^]]*\] [IE] miditest *//'
  echo "FAILED (log: $OUT/out/midi-test.log)"
  exit 1
fi
