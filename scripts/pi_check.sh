#!/usr/bin/env bash
# Checks PolyPI on the real Pi through the HDMI grabber (scripts/grabber_stream.sh must be running in
# Terminal.app on this Mac; the Pi is set up by scripts/deploy_pi.sh). Stops polypi.service for the time
# of the checks and starts it again if it was running.
#
#   scripts/pi_check.sh [--host pi@IP] [--out DIR] [--only video|keys|audio] [--shots]
#     video  every [video] fit mode: the grabber's picture vs polypi --dump-frame of the same screen,
#            scaled the way the mode scales it (PSNR; the grabber's H.264 costs a few dB)
#     keys   port menu (F12), pad grid, help through the virtual keyboard (tests/keys/overlay-shots.keys,
#            menu pages): grabber pictures
#     audio  tests/keys/pi-demo-play.keys on the Pi (HDMI sound, grabber recording) and on the Mac
#            (polypi --audio wav, the reference): tempo, dropouts, clicks (scripts/pi_audio_compare.py)
#     --shots  copy the pictures into docs/screenshots/pi-*.png
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# The Pi's address: --host, else $PI_HOST, else PI_HOST in local.env at the repository root (git-ignored).
[ -z "${PI_HOST:-}" ] && [ -f "$ROOT/local.env" ] && . "$ROOT/local.env"
HOST="${PI_HOST:-}"
OUT="$ROOT/build/pi-check"
ONLY=""
SHOTS=0
GRAB="${GRAB_URL:-udp://127.0.0.1:23000}"
while [ $# -gt 0 ]; do
  case "$1" in
    --host) HOST="$2"; shift 2 ;;
    --out) OUT="$2"; shift 2 ;;
    --only) ONLY="$2"; shift 2 ;;
    --shots) SHOTS=1; shift ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done
[ -n "$HOST" ] || { echo "no Pi address: --host pi@IP, PI_HOST=pi@IP, or PI_HOST in local.env" >&2; exit 2; }
SSH=(ssh -o BatchMode=yes -o ConnectTimeout=10 "$HOST")
mkdir -p "$OUT"
fail=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=1; fi; }
grab() { ffmpeg -hide_banner -loglevel quiet -y -i "$GRAB" -frames:v 1 -update 1 "$1" </dev/null; }
want() { [ -z "$ONLY" ] || [ "$ONLY" = "$1" ]; }

grab "$OUT/probe.png" || { echo "no picture from the grabber ($GRAB): start scripts/grabber_stream.sh" >&2; exit 2; }

service_was_active=0
if "${SSH[@]}" systemctl is-active --quiet polypi.service; then
  service_was_active=1
  "${SSH[@]}" sudo -n systemctl stop polypi.service
fi
# polypi started over ssh has no console of its own, so SDL cannot mute the console keyboard: the
# virtual keyboard's keys would also reach tty1's login prompt or, on a desktop image (autologin on
# tty1), a shell that runs them. No getty on tty1 while the checks run.
"${SSH[@]}" sudo -n systemctl stop getty@tty1.service
restore() {
  if [ "$service_was_active" = 1 ]; then "${SSH[@]}" sudo -n systemctl start polypi.service || true
  else "${SSH[@]}" sudo -n systemctl start getty@tty1.service || true; fi
}
trap restore EXIT
# polypi on the Pi in the background (ssh returns at once); waits until it has quit.
pi_start() { "${SSH[@]}" "cd ~/polypi && (nohup ./polypi $* > /tmp/pi-check.log 2>&1 &)"; }
pi_wait() { "${SSH[@]}" 'while pgrep -x polypi >/dev/null; do sleep 0.5; done'; }

if want video; then
  echo "== video: fit modes"
  # 1920x1080 output (the grabber's mode): where the 800x480 screen lands in each mode
  for mode in letterbox integer stretch; do
    case $mode in
      letterbox) geo="1800:1080:60:0" ;;
      integer) geo="1600:960:160:60" ;;
      stretch) geo="1920:1080:0:0" ;;
    esac
    IFS=: read -r w h x y <<<"$geo"
    # The grabber's stream starts at a key frame, which comes every ~7 s at its real ~5 fps: the
    # tracker stays on screen long enough for that.
    pi_start --seconds 30 --fit "$mode" --filter nearest --dump-frame /tmp/pi-frame.ppm --audio none --pads-overlay off
    sleep 10
    grab "$OUT/fit-$mode.png"
    pi_wait
    scp -q "$HOST:/tmp/pi-frame.ppm" "$OUT/fit-$mode.ppm"
    psnr=$(ffmpeg -hide_banner -i "$OUT/fit-$mode.png" -i "$OUT/fit-$mode.ppm" -lavfi \
      "[0:v]crop=$w:$h:$x:$y,format=rgb24[a];[1:v]scale=$w:$h:flags=neighbor,format=rgb24[b];[a][b]psnr" \
      -f null - 2>&1 | sed -n 's/.*average:\([0-9.inf]*\).*/\1/p' | tail -1)
    echo "   $mode: PSNR ${psnr:-?} dB (grabber vs --dump-frame in $w x $h at $x,$y)"
    echo "$mode $psnr" >> "$OUT/video-psnr.txt"
    check "fit $mode: the picture is the emulated screen (PSNR > 25 dB)" "awk 'BEGIN{exit !(\"${psnr:-0}\"+0 > 25 || \"${psnr}\" == \"inf\")}'"
  done
fi

if want keys; then
  echo "== keys: menu, pad grid, help through the virtual keyboard"
  pi_start --seconds 300
  sleep 6
  "$ROOT/scripts/pi_keys.py" --host "$HOST" --out "$OUT" "$ROOT/tests/keys/overlay-shots.keys"
  "$ROOT/scripts/pi_keys.py" --host "$HOST" --out "$OUT" -c "tap F12" -c "wait 600" -c "shot \${OUT}/menu-sd.png" \
    -c "tap TAB" -c "wait 400" -c "shot \${OUT}/menu-screen.png" -c "tap TAB" -c "wait 400" \
    -c "shot \${OUT}/menu-sound.png" -c "tap ESC" -c "wait 300"
  "${SSH[@]}" 'pkill -INT -x polypi || true'
  pi_wait
  for f in main pads help menu-sd menu-sound; do
    check "picture $f.png" "[ -s '$OUT/$f.png' ]"
  done
  # The pad grid and the menu change the picture
  diffpx() { ffmpeg -hide_banner -i "$1" -i "$2" -lavfi "[0:v][1:v]psnr" -f null - 2>&1 | sed -n 's/.*average:\([0-9.inf]*\).*/\1/p' | tail -1; }
  p1=$(diffpx "$OUT/main.png" "$OUT/pads.png"); p2=$(diffpx "$OUT/main.png" "$OUT/menu-sd.png")
  check "pad grid shown (main vs pads PSNR $p1 < 35)" "awk 'BEGIN{exit !(\"$p1\"+0 < 35)}'"
  check "menu shown (main vs menu PSNR $p2 < 35)" "awk 'BEGIN{exit !(\"$p2\"+0 < 35)}'"
  "${SSH[@]}" "grep -E 'quit|error|E ' /tmp/pi-check.log | head -5" || true
fi

if want audio; then
  echo "== audio: demo song through HDMI vs the Mac reference"
  REF="$OUT/ref"
  rm -rf "$REF"; mkdir -p "$REF"
  [ -d "$ROOT/build/stock-sd/Projects" ] || { echo "no build/stock-sd (docs/audio.md)" >&2; exit 2; }
  rsync -a "$ROOT/build/stock-sd/" "$REF/sd/"
  printf '[system]\nstate_dir = %s/state\n[midi]\nbackend = none\n' "$REF" > "$REF/polypi.ini"
  "$ROOT/build/host/bin/polypi" --config "$REF/polypi.ini" --sd "$REF/sd" --audio wav --audio-file "$REF/ref.wav" \
    --keys-script "$ROOT/tests/keys/pi-demo-play.keys" --script-out "$REF" --window 1600x960 >"$REF/run.log" 2>&1
  # The Pi: same card contents (deploy_pi.sh), its own state; play while the grabber records.
  # The user's settings (audio device...) with a throw-away firmware state.
  "${SSH[@]}" "rm -rf /tmp/pi-demo-state; cp ~/.config/polypi/polypi.ini /tmp/pi-demo.ini 2>/dev/null || : > /tmp/pi-demo.ini
    ~/polypi/polypi --config /tmp/pi-demo.ini --set system.state_dir=/tmp/pi-demo-state >/dev/null"
  # --audio-file: a copy of exactly what went to the sound card (the Pi's own dropout check; the
  # grabber is a cheap one and may click or drift on its own).
  pi_start --config /tmp/pi-demo.ini --seconds 100 --audio-file /tmp/pi-tee.wav
  sleep 4
  ffmpeg -hide_banner -loglevel quiet -y -i "$GRAB" -t 92 -vn -c:a copy -f mpegts "$OUT/grab.ts" </dev/null &
  rec=$!
  # No pictures here: a second reader of the grabber's UDP port takes packets from the recording.
  "$ROOT/scripts/pi_keys.py" --host "$HOST" --out "$OUT" --no-shots "$ROOT/tests/keys/pi-demo-play.keys"
  wait $rec || true
  pi_wait
  scp -q "$HOST:/tmp/pi-check.log" "$OUT/pi-audio.log"
  grep -E " audio |screen:" "$OUT/pi-audio.log" | tail -8
  "$ROOT/scripts/pi_audio_compare.py" "$REF/ref.wav" "$OUT/grab.ts" --seconds 55 --json "$OUT/audio-compare.json"
  j() { python3 -c "import json;print(json.load(open('$OUT/audio-compare.json'))['$1'])"; }
  # The grabber's sound arrives in pieces (about a third of the time) and its clock is its own: it can
  # tell the right music at roughly the right speed (a wrong rate, 48000 vs 44100, is 88000 ppm), not
  # more. The exact rate comes from the Pi's own clock below.
  echo "   grabber delivered $(j grabber_coverage) of the time"
  check "tempo through the grabber: $(j speed_error_ppm) ppm (|e| < 3000)" "awk 'BEGIN{e=$(j speed_error_ppm); exit !(e < 3000 && e > -3000)}'"
  check "same music (envelope correlation $(j envelope_corr) > 0.6)" "awk 'BEGIN{exit !($(j envelope_corr) > 0.6)}'"
  # Rate the card consumed, by the Pi's clock: audio blocks (128 frames) between the 2nd and last report.
  rate=$(grep -E "I audio +audio: [0-9]+ blocks" "$OUT/pi-audio.log" | sed -E 's/^\[ *([0-9.]+)\].* ([0-9]+) blocks.*/\1 \2/' |
    awk 'NR==2{t0=$1;b0=$2} {t=$1;b=$2} END{if (t>t0) printf "%.0f", (b-b0)*128/(t-t0)}')
  check "the card plays ${rate:-?} Hz by the Pi's clock (44100 +- 0.1%)" "[ -n '$rate' ] && [ '$rate' -gt 44056 ] && [ '$rate' -lt 44144 ]"
  # Dropouts and clicks: decided on the Pi's side. The grabber's own view is only reported.
  echo "   grabber view (informative): $(j dropout_frames_10ms) near-silent 10 ms frames, $(j clicks) clicks"
  under=$(grep -o "underruns [0-9]*" "$OUT/pi-audio.log" | tail -1 | awk '{print $2}')
  check "no underruns on the Pi (${under:-?})" "[ '${under:-1}' = 0 ]"
  # ALSA xruns while the song plays (one when the stream starts, before any sound, is harmless)
  xruns=$(awk '/sequencer play/{on=1} on && /snd_pcm_recover/{n++} END{print n+0}' "$OUT/pi-audio.log")
  check "no ALSA xruns on the Pi while playing (${xruns})" "[ '$xruns' = 0 ]"
  tee_line=$("${SSH[@]}" "~/polypi/polypi_audio_test --analyze /tmp/pi-tee.wav" 2>/dev/null | tail -1)
  echo "   card copy: $tee_line"
  echo "$tee_line" > "$OUT/pi-tee-analyze.txt"
  check "what the card got has no dropouts" "echo '$tee_line' | grep -q 'dropouts 0,'"
fi

if [ "$SHOTS" = 1 ]; then
  mkdir -p "$ROOT/docs/screenshots"
  for f in fit-letterbox fit-integer fit-stretch main pads help menu-sd menu-sound demo-song; do
    [ -f "$OUT/$f.png" ] && cp "$OUT/$f.png" "$ROOT/docs/screenshots/pi-$f.png"
  done
fi
[ $fail = 0 ] && echo "PASS" || echo "FAILED"
exit $fail
