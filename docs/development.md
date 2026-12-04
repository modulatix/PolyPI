# Developing PolyPI

## Environment (macOS, Apple Silicon)
```sh
brew install llvm lld cmake ninja pkgconf sdl3
git submodule update --init        # external/tracker-ce (Polyend), external/SDL
scripts/build_sdl3.sh              # Debian bookworm sysroots + SDL3 for the Pi → build/deps
```
Cross-compiling uses Homebrew clang + lld with a sysroot (`cmake/rpi-*.cmake`); no separate GCC toolchain. The sysroot is
assembled from Debian .deb packages (`scripts/make_sysroot.py`): libc, libstdc++, ALSA, DRM/GBM/EGL/GLES, udev, dbus.

## Building
| Preset | For |
|---|---|
| `host` | this Mac: a window, fast iteration, tests |
| `rpi-armhf` | Pi, 32-bit OS (ARMv7, Pi 2+) |
| `rpi-arm64` | Pi, 64-bit OS (Pi 3+) |

```sh
cmake --preset host && cmake --build --preset host && ctest --preset host
build/host/bin/polypi                                  # a window; --help lists every option
```
Programs land in `build/<preset>/bin`. Useful options: `--sd DIR` (the card), `--config FILE`,
`--display ft81x --dump-frame f.ppm` (no window), `--audio wav --audio-file f.wav`, `--screenshot f.png`, `--seconds N`.

## Rules
- `external/tracker-ce` is read-only: never edit it, commit into it or push it. Firmware changes go to `patches/`
  (order of preference in `architecture.md`).
- SDL only in `src/frontend` and `src/app`; everything else builds and is tested without a window.
- Only the main thread and the audio render thread call the firmware, and only under `globalInterruptLock()`.
- Code, comments and documentation in English.
- The repository has no remote; nothing is pushed unless explicitly asked.

## Checks
| What | How | Time |
|---|---|---|
| unit tests (platform, input, files, MIDI, FT81x rendering) | `ctest --preset host` | seconds |
| keyboard, overlays, F12 menu (`tests/keys` scripts) | `scripts/keys_scenario.sh [--shots]` | ~2 min |
| sound: rendering, recording, export, every demo | `scripts/audio_check.sh [--live] [--projects build/stock-sd]` | ~1–10 min |
| MIDI: routes, clock, hot-plugging | `scripts/midi_check.sh` | ~1 min |
| synths and effects, projects with unavailable synths | `scripts/plugins_check.sh [--projects build/stock-sd]` | ~1 min |
| on the Pi: video, keys, sound through the grabber | `scripts/pi_check.sh [--shots]` | ~5 min |

- `--shots` refreshes the pictures in `docs/screenshots/` (`keys-*`, `menu-*`, `midi-*`, `pi-*`).
- On the Mac run the timing checks (`audio_check`, `midi_check`, `plugins_check`) under `caffeinate -d` and on an idle
  machine: with the display asleep, or right after a parallel build, macOS slows background threads and the measurements
  (block rate, clock p95 < 1.5 ms, WAV length) can fail. Repeat a single failed measurement; investigate a steady one.
- `.keys` scripts: `tap/down/up/hold/repeat/caps/type/wait/shot/frame/log/quit`; `polypi --keys-script f --script-out dir`.
  The firmware's pop-ups depend on its state ("save changes?") — a script must pass with and without them. SDL's
  `offscreen` driver does not work on the Mac — a window is needed.

## The stock card
Polyend's demo projects are not part of `tracker-ce` and are not stored in git. Unpack the card archive
(`Tracker_SD_*.zip`) into `build/stock-sd`:
```sh
unzip -q Tracker_SD_1.7-*.zip 'Tracker_SD_1.7/Projects/*' -d build/stock-zip
scripts/fill_sd.sh build/stock-sd && rsync -a build/stock-zip/Tracker_SD_1.7/Projects/ build/stock-sd/Projects/
```

## Test board
- The scripts that talk to a Pi (`deploy_pi.sh`, `pi_check.sh`, `pi_keys.py`) take its address from `--host`, else
  `$PI_HOST`, else `PI_HOST` in `local.env` at the repository root — a git-ignored file; copy `local.env.example`.
- Reference board: Raspberry Pi 2 Model B, Raspbian 13 (trixie) 32-bit → `rpi-armhf`, SSH with a key, passwordless `sudo`.
- The board's screen and sound reach the Mac through an HDMI grabber. Claude Code's helper process cannot open the camera
  or microphone, so Terminal.app captures the grabber: the user runs `scripts/grabber_stream.sh`, and the stream is read
  from `udp://127.0.0.1:23000` (`ffmpeg -i udp://127.0.0.1:23000 -frames:v 1 frame.png`; sound is 96 kHz mono). A second
  reader of the UDP port steals packets from a recording. The grabber is cheap: ~5 fps of video, sound in chunks — clicks
  and exact tempo are checked on the board itself (xrun statistics, `--audio-file`); the grabber shows "the same music"
  and still frames of static screens.
- Claude Code's helper needs local network access (Privacy & Security → Local Network).
