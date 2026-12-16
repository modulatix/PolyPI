#!/usr/bin/env bash
# Drives polypi from the keyboard only (key events pushed as SDL events) and verifies
# the main scenario: new project -> notes from the pads -> encoder edits -> Save As -> new project ->
# Open; and the pad grid's autohide. The port settings menu (F12) - SD card folder changed on the
# fly and kept after a restart, screen and pad settings applied at once and saved to polypi.ini. The
# MIDI page with two virtual devices - routes saved to [midi] and shown the same after a restart. The
# Encoder big steps (Ctrl+Q/A) with Ctrl arriving only as the event's modifier state, or held from the F12
# menu. Sample Editor opened for the first time while the pattern plays (it used to crash behind the
# "stop the pattern?" pop-up). Every firmware screen (Config with all its sections, Master, Performance, File,
# Song...) opened and walked, stopped and while playing (Config used to crash at once). Needs a window (cocoa on the Mac; on Linux any SDL video driver that can open one).
#
#   scripts/keys_scenario.sh [--build DIR] [--out DIR] [--shots]
#     --build  build directory with polypi (default build/host/bin)
#     --out    where frames and logs go (default build/keys-scenario)
#     --shots  also take the overlay screenshots (pad grid top/bottom/side; letterbox, integer, 5:3)
#              and the port menu pages (incl. MIDI) into docs/screenshots
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/host/bin"
OUT="$ROOT/build/keys-scenario"
SHOTS=0
while [ $# -gt 0 ]; do
  case "$1" in
    --build) BUILD="$2"; shift 2 ;;
    --out) OUT="$2"; shift 2 ;;
    --shots) SHOTS=1; shift ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done
POLYPI="$BUILD/polypi"
[ -x "$POLYPI" ] || { echo "no $POLYPI (ninja -C $BUILD polypi)" >&2; exit 2; }

rm -rf "$OUT"
mkdir -p "$OUT/frames"
# A fresh card and firmware state: the scenario must not touch the user's own.
"$ROOT/scripts/fill_sd.sh" "$OUT/sd" >/dev/null
printf '[system]\nstate_dir = %s\n' "$OUT/state" > "$OUT/polypi.ini"

run() { # run <script> <out dir> <log> [polypi options...]
  local script="$1" dir="$2" log="$3"; shift 3
  "$POLYPI" --config "$OUT/polypi.ini" --sd "$OUT/sd" --keys-script "$script" --script-out "$dir" "$@" \
    >"$log" 2>&1 || { tail -20 "$log" >&2; echo "FAIL: polypi exited with an error ($log)" >&2; exit 1; }
}

# Frames are 800x480 PPM (15-byte header). same_body: equal below the header bar (lines 30+), whose
# clock/position text may be mid-animation when the frame is taken.
BODY=$((15 + 30 * 800 * 3))
same_body() { cmp -s "$1" "$2" "$BODY" "$BODY"; }

fail=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=1; fi; }

echo "== edit-save-open (window 1920x1080, letterbox)"
run "$ROOT/tests/keys/edit-save-open.keys" "$OUT/frames" "$OUT/edit-save-open.log" --window 1920x1080
F="$OUT/frames"
check "project saved as Projects/keys" '[ -f "$OUT/sd/Projects/keys/project.mt" ]'
check "pattern file written" '[ -n "$(ls "$OUT/sd/Projects/keys/patterns" 2>/dev/null)" ]'
check "pads entered notes (edited != new project)" '! same_body "$F/02-before-save.ppm" "$F/05-new.ppm"'
check "encoder changed the note" '! same_body "$F/00-before-encoder.ppm" "$F/00-after-encoder.ppm"'
check "reopened project shows the saved pattern" 'same_body "$F/02-before-save.ppm" "$F/08-reopened.ppm"'

echo "== encoder big step: Ctrl+Q / Ctrl+A however Ctrl arrives"
E="$OUT/big-step"
mkdir -p "$E"
run "$ROOT/tests/keys/encoder-big-step.keys" "$E" "$E/run.log" --window 1280x800
check "Ctrl+A on the length: -10, Ctrl+Q: back" '! same_body "$E/start.ppm" "$E/len22.ppm" && same_body "$E/start.ppm" "$E/len32.ppm"'
check "right Ctrl the same as left" 'same_body "$E/len22.ppm" "$E/len22-rctrl.ppm" && same_body "$E/start.ppm" "$E/len32-rctrl.ppm"'
check "Ctrl known only from the event's modifiers (its own event lost)" \
  'same_body "$E/len22.ppm" "$E/len22-flag.ppm" && same_body "$E/start.ppm" "$E/len32-flag.ppm" &&
  same_body "$E/step11.ppm" "$E/step11-flag.ppm" && same_body "$E/start.ppm" "$E/step1-flag.ppm"'
check "cursor: Ctrl+Q 1 -> 11, Ctrl+A back to 1" '! same_body "$E/start.ppm" "$E/step11.ppm" && same_body "$E/start.ppm" "$E/step1.ppm"'
check "pads layer: Ctrl+Q/A still the encoder" 'same_body "$E/step11.ppm" "$E/step11-pads.ppm" && same_body "$E/start.ppm" "$E/step1-pads.ppm"'
check "Ctrl pressed in the F12 menu and held after it: Ctrl+Q/A" \
  'same_body "$E/step11.ppm" "$E/step11-menu.ppm" && same_body "$E/start.ppm" "$E/step1-menu.ppm"'
check "big step scenario ran to the end" 'grep -q "encoder big step ok" "$E/run.log"'

echo "== pad grid autohide ([pads] autohide = 1)"
mkdir -p "$OUT/autohide" "$OUT/autohide-off"
printf '[system]\nstate_dir = %s\n[pads]\nautohide = 1\n' "$OUT/state" > "$OUT/autohide.ini"
cp "$OUT/polypi.ini" "$OUT/polypi.ini.bak"; cp "$OUT/autohide.ini" "$OUT/polypi.ini"
run "$ROOT/tests/keys/pads-autohide.keys" "$OUT/autohide" "$OUT/autohide.log" --window 1920x1080
cp "$OUT/polypi.ini.bak" "$OUT/polypi.ini"
run "$ROOT/tests/keys/pads-autohide.keys" "$OUT/autohide-off" "$OUT/autohide-off.log" --window 1920x1080 \
  --pads-overlay off
check "grid shown when the pads layer turns on" '! cmp -s "$OUT/autohide/shown.png" "$OUT/autohide/hidden.png"'
check "grid hidden after 1 s (same as overlay = off)" 'cmp -s "$OUT/autohide/hidden.png" "$OUT/autohide-off/hidden.png"'
check "a pad key shows it again" '! cmp -s "$OUT/autohide/again.png" "$OUT/autohide-off/again.png"'

echo "== port menu: SD card folder on the fly, kept after a restart"
M="$OUT/menu-sd"
mkdir -p "$M"
"$ROOT/scripts/fill_sd.sh" "$M/card-a" >/dev/null
"$ROOT/scripts/fill_sd.sh" "$M/card-b" >/dev/null
mkdir -p "$M/card-b/Projects"
cp -R "$OUT/sd/Projects/keys" "$M/card-b/Projects/Card B project"   # saved by edit-save-open above
# No --sd here: the card comes from polypi.ini, as on the device.
printf '; PolyPI test config (this comment must survive the menu)\n[system]\nstate_dir = %s\n[storage]\n; the card\nroot = %s\n' \
  "$OUT/state-menu" "$M/card-a" > "$M/polypi.ini"
cp "$M/polypi.ini" "$M/polypi.ini.orig"
run_ini() { # run_ini <ini> <script> <out dir> <log> [polypi options...]
  local ini="$1" script="$2" dir="$3" log="$4"; shift 4
  "$POLYPI" --config "$ini" --keys-script "$script" --script-out "$dir" "$@" \
    >"$log" 2>&1 || { tail -20 "$log" >&2; echo "FAIL: polypi exited with an error ($log)" >&2; exit 1; }
}
run_ini "$M/polypi.ini" "$ROOT/tests/keys/menu-sd.keys" "$M" "$M/menu-sd.log" --window 1920x1080
check "menu created the folder card-new" '[ -d "$M/card-new" ]'
check "firmware set up the new (empty) card on the fly" '[ -d "$M/card-new/System/Synths" ]'
check "card switched twice (log)" '[ "$(grep -c "SD card directory changes" "$M/menu-sd.log")" = 2 ]'
check "tracker reads card B after the switch (Open shows its project)" '! same_body "$M/a-open.ppm" "$M/b-live.ppm"'
check "[storage] root saved" 'grep -q "^root = .*/menu-sd/card-b$" "$M/polypi.ini"'
check "polypi.ini comments kept" 'grep -q "^; PolyPI test config" "$M/polypi.ini" && grep -q "^; the card" "$M/polypi.ini"'
run_ini "$M/polypi.ini" "$ROOT/tests/keys/menu-sd-restart.keys" "$M" "$M/menu-sd-restart.log" --window 1920x1080
check "restart comes up on card B" 'grep -q "SD card: .*/menu-sd/card-b$" "$M/menu-sd-restart.log"'
check "after the restart the tracker shows the same card B" 'same_body "$M/b-live.ppm" "$M/b-open.ppm"'

echo "== port menu: screen and pads settings, applied at once and saved"
P="$OUT/menu-settings"
mkdir -p "$P/live" "$P/restart"
printf '; settings test\n[system]\nstate_dir = %s\n' "$OUT/state" > "$P/polypi.ini"
run_ini "$P/polypi.ini" "$ROOT/tests/keys/menu-settings.keys" "$P/live" "$P/live.log" --sd "$OUT/sd" --window 1920x1080
check "settings saved to polypi.ini" 'grep -q "^fit = integer" "$P/polypi.ini" && grep -q "^filter = linear" "$P/polypi.ini" &&
  grep -q "^overlay = bottom" "$P/polypi.ini" && grep -q "^opacity = 50%" "$P/polypi.ini" &&
  grep -q "^autohide = 30" "$P/polypi.ini" && grep -q "^buffer = 512" "$P/polypi.ini"'
check "applied on the fly (picture changed)" '! cmp -s "$P/live/before.png" "$P/live/after.png"'
run_ini "$P/polypi.ini" "$ROOT/tests/keys/menu-settings-restart.keys" "$P/restart" "$P/restart.log" --sd "$OUT/sd" \
  --window 1920x1080
check "restart: fit/filter/pads from polypi.ini" 'grep -q "fit integer, filter linear" "$P/restart.log" &&
  grep -q "pad grid: bottom, opacity 50%, autohide 30" "$P/restart.log"'
check "on-the-fly picture = picture after a restart" 'cmp -s "$P/live/after.png" "$P/restart/after.png"'
check "sound buffer applied after the restart" '! grep -q "audio: 44100 Hz" "$P/restart.log" ||
  grep -q "audio: 44100 Hz, buffer 512 frames" "$P/restart.log"'

echo "== port menu: MIDI page (T9, two virtual devices), saved and restored after a restart"
D="$OUT/menu-midi"
mkdir -p "$D/live" "$D/restart"
printf '; midi test\n[system]\nstate_dir = %s\n[midi]\nbackend = virtual\nvirtual_devices = Keyboard, Synth\n' \
  "$OUT/state" > "$D/polypi.ini"
run_ini "$D/polypi.ini" "$ROOT/tests/keys/menu-midi.keys" "$D/live" "$D/live.log" --sd "$OUT/sd" --window 1920x1080
check "MIDI routes saved to [midi]" 'grep -q "^device1 = virtual:Keyboard" "$D/polypi.ini" && grep -q "^device1.out = none" "$D/polypi.ini" &&
  grep -q "^device2.in = off" "$D/polypi.ini" && grep -q "^device2.clock = on" "$D/polypi.ini" &&
  grep -q "^clock_master = 1" "$D/polypi.ini" && grep -q "^ch2 = 2" "$D/polypi.ini" && grep -q "^; midi test" "$D/polypi.ini"'
check "Panic sent" 'grep -q "panic: all notes off" "$D/live.log"'
run_ini "$D/polypi.ini" "$ROOT/tests/keys/menu-midi-restart.keys" "$D/restart" "$D/restart.log" --sd "$OUT/sd" --window 1920x1080
check "restart: 2 known devices from polypi.ini" 'grep -q "2 known MIDI device" "$D/restart.log"'
check "MIDI page after the restart = page after the changes" 'cmp -s "$D/live/midi-after.png" "$D/restart/midi-after.png"'

echo "== Sample Editor opened for the first time while the pattern plays"
S="$OUT/sample-edit"
mkdir -p "$S"
run "$ROOT/tests/keys/sample-edit-while-playing.keys" "$S" "$S/run.log" --window 1920x1080
check "no crash behind the \"stop the pattern?\" pop-up" 'grep -q "sample editor ok" "$S/run.log"'
check "Cancel and Yes leave the pop-up" '! cmp -s "$S/se-popup.png" "$S/se-cancel.png" && ! cmp -s "$S/se-popup.png" "$S/se-open.png"'
check "Yes stops the sequencer" 'grep -q "sequencer stop" "$S/run.log"'

echo "== every firmware screen, stopped and while playing"
W="$OUT/screens"
mkdir -p "$W"
run "$ROOT/tests/keys/screens-sweep.keys" "$W" "$W/run.log" --window 1920x1080
check "Config opens and every section is walked (it crashed on the hint box)" \
  'grep -q "config stopped ok" "$W/run.log" && grep -q "config playing ok" "$W/run.log"'
check "Config: the sections list and Info's text differ" '! same_body "$W/stopped-config.ppm" "$W/stopped-config-info.ppm"'
check "every screen, stopped and playing, without a crash" \
  '[ "$(grep -c " stopped ok" "$W/run.log")" = 11 ] && [ "$(grep -c " playing ok" "$W/run.log")" = 10 ] &&
  grep -q "screens sweep ok" "$W/run.log"'

if [ "$SHOTS" = 1 ]; then
  echo "== MIDI page screenshots"
  rm -f "$ROOT"/docs/screenshots/midi-*.png
  for f in midi-page midi-devices midi-channel-pick midi-channels midi-panic; do
    cp "$D/live/$f.png" "$ROOT/docs/screenshots/$f.png"
  done
  echo "saved docs/screenshots/midi-*.png"
fi

if [ "$SHOTS" = 1 ]; then
  echo "== port menu screenshots"
  rm -f "$ROOT"/docs/screenshots/menu-*.png
  mkdir -p "$OUT/shots-menu"
  run "$ROOT/tests/keys/menu-shots.keys" "$OUT/shots-menu" "$OUT/shots-menu.log" --window 1920x1080
  for page in sd screen sound pads midi sd-path; do
    cp "$OUT/shots-menu/menu-$page.png" "$ROOT/docs/screenshots/menu-$page.png"
  done
  cp "$M/menu-confirm.png" "$ROOT/docs/screenshots/menu-sd-confirm.png"
  cp "$P/live/menu-pads-changed.png" "$ROOT/docs/screenshots/menu-pads-changed.png"
  echo "saved docs/screenshots/menu-*.png"

  echo "== overlay screenshots"
  rm -f "$ROOT"/docs/screenshots/keys-*.png
  # fit size pad-overlay: pads layer for every run; main layer and F1 help for the default (top).
  for mode in "letterbox 1920x1080 bottom" "letterbox 1920x1080 top" "letterbox 1920x1080 side" \
              "integer 1920x1080 bottom" "integer 1920x1080 top" "letterbox 1600x960 top"; do
    set -- $mode
    name="$1-$2-$3"
    mkdir -p "$OUT/shots-$name"
    run "$ROOT/tests/keys/overlay-shots.keys" "$OUT/shots-$name" "$OUT/shots-$name.log" --fit "$1" --window "$2" \
      --pads-overlay "$3"
    cp "$OUT/shots-$name/pads.png" "$ROOT/docs/screenshots/keys-$name-pads.png"
    if [ "$3" = top ]; then
      cp "$OUT/shots-$name/main.png" "$ROOT/docs/screenshots/keys-$1-$2-main.png"
      cp "$OUT/shots-$name/help.png" "$ROOT/docs/screenshots/keys-$1-$2-help.png"
      cp "$OUT/shots-$name/help-pads.png" "$ROOT/docs/screenshots/keys-$1-$2-help-pads.png"
    fi
  done
  echo "saved docs/screenshots/keys-*.png"
fi

[ "$fail" = 0 ] && echo "PASS" || { echo "FAILED (frames: $F)"; exit 1; }
