#!/usr/bin/env bash
# Check of the audio pipeline.
#
#   scripts/audio_check.sh [--build DIR] [--out DIR] [--seconds N] [--live] [--projects CARD]
#
# 1. polypi_audio_test on a fresh card: imports generated samples, writes a pattern, plays it N s
#    (default 60) into a WAV "sound card" (no SDL device), checks underruns/dropouts, records 2 s from a
#    WAV fed into the codec input and compares it with the input, exports the pattern meanwhile.
# 2. --live: then plays the same project in polypi on the real sound card (SDL, window, Space from a
#    key script) for a minute, with a copy of what the card got in OUT/live.wav, and checks the log for
#    underruns and the copy for dropouts. You hear it; the script cannot.
# 3. --projects CARD: plays the song of every project in CARD/Projects for 30 s the same way (e.g. a card
#    with the stock demo projects, which are not part of tracker-ce) and prints a table.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/host/bin"
OUT="$ROOT/build/audio-check"
SECONDS_PLAY=60
LIVE=0
PROJECTS=""
while [ $# -gt 0 ]; do
  case "$1" in
    --build) BUILD="$2"; shift 2 ;;
    --out) OUT="$2"; shift 2 ;;
    --seconds) SECONDS_PLAY="$2"; shift 2 ;;
    --live) LIVE=1; shift ;;
    --projects) PROJECTS="$2"; shift 2 ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done
for b in polypi_audio_test polypi; do
  [ -x "$BUILD/$b" ] || { echo "no $BUILD/$b (ninja -C $BUILD $b)" >&2; exit 2; }
done

rm -rf "$OUT"
mkdir -p "$OUT"
"$ROOT/scripts/fill_sd.sh" "$OUT/sd" >/dev/null

echo "== polypi_audio_test ($SECONDS_PLAY s, WAV device)"
if "$BUILD/polypi_audio_test" "$OUT/sd" "$OUT/test" --seconds "$SECONDS_PLAY" >"$OUT/audio-test.log" 2>&1; then
  grep -E "audiotest .*(rendered|recording vs|playback:|export:|critical section|totals|PASS)" "$OUT/audio-test.log" | sed 's/^\[[^]]*\] I audiotest /  /'
else
  grep -E "FAIL|dropout" "$OUT/audio-test.log" >&2 || true
  echo "FAIL: polypi_audio_test ($OUT/audio-test.log)" >&2
  exit 1
fi

if [ "$LIVE" = 1 ]; then
  echo "== live: polypi on the sound card (about 65 s)"
  printf '[system]\nstate_dir = %s\n' "$OUT/state" > "$OUT/polypi.ini"
  "$BUILD/polypi" --config "$OUT/polypi.ini" --sd "$OUT/sd" --no-audio-input --audio-file "$OUT/live.wav" \
    --keys-script "$ROOT/tests/keys/audio-play.keys" --script-out "$OUT" >"$OUT/live.log" 2>&1 \
    || { tail -20 "$OUT/live.log" >&2; echo "FAIL: polypi ($OUT/live.log)" >&2; exit 1; }
  grep -E " audio +(output|audio:)" "$OUT/live.log" | tail -3 | sed 's/^\[[^]]*\] [IW] audio *//'
  last=$(grep -E " audio +audio:" "$OUT/live.log" | tail -1)
  case "$last" in
    *"underruns 0 "*) echo "ok   no underruns" ;;
    *) echo "FAIL underruns in $OUT/live.log"; exit 1 ;;
  esac
  "$BUILD/polypi_audio_test" --analyze "$OUT/live.wav" || { echo "FAIL dropouts in $OUT/live.wav"; exit 1; }
fi
if [ -n "$PROJECTS" ]; then
  echo "== projects in $PROJECTS (30 s each)"
  if ! "$BUILD/polypi_audio_test" --projects "$PROJECTS" "$OUT/projects" --seconds 30 >"$OUT/projects.log" 2>&1; then
    grep -E "^\|" "$OUT/projects.log" || true
    echo "FAIL: projects ($OUT/projects.log)" >&2
    exit 1
  fi
  grep -E "^\|" "$OUT/projects.log"
fi
echo "PASS"
