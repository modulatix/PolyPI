# PolyPI on a Raspberry Pi

Supported: Raspberry Pi 2 and newer with Raspberry Pi OS (Bookworm or newer). Without a desktop (Lite) PolyPI takes the
whole screen from the console (KMSDRM); on an image with a desktop it runs either as a window of the desktop (Wayland or
X11, `--desktop`) or, with the desktop switched off, on the console (`--console`) — see "Raspberry Pi OS with a desktop".

| Build | Boards | OS |
|---|---|---|
| `rpi-armhf` | Pi 2, 3, 4, 5, Zero 2 W | 32-bit |
| `rpi-arm64` | Pi 3, 4, 5, Zero 2 W | 64-bit |

Tested on a Pi 2 Model B (Raspbian 13 trixie, 32-bit, `rpi-armhf`, console) and a Pi 400 (Raspberry Pi OS 13 trixie with
desktop, 64-bit, `rpi-arm64`): there both the console (`--console`: KMSDRM 1920x1080, OpenGL ES 2, HDMI sound, either HDMI
port) and the desktop (`--desktop`: a labwc Wayland window, PipeWire) — see "Pi 400" below. Pi 3/5 have not been run on
hardware yet. X11 desktops (openbox) are checked in a Debian 13 arm64 VM (`development.md` → "The desktop VM") only.
The `arm64.deb` is checked on the Pi 400 (after removing an earlier `deploy_pi.sh` install): installing switches
nothing on; `polypi` from the menu opens a labwc window and fills a new card (`~/PolyPI`); `polypi-setup --desktop`
starts it at the next login with real-time priority; `--service --console --start` runs it on tty1, also after a
reboot (KMSDRM 1920x1080, HDMI sound through ALSA); reinstalling over the running service leaves it running and says
how to restart it; `apt remove` brings the desktop and the tty1 login back; after `purge` only the user's card and
settings in the home folder remain. It was also checked in that VM, along with lintian. The `armhf.deb` is checked on
the Pi 2 with a fresh Raspberry Pi OS Lite: `apt` pulls in Mesa and the rest by itself, a new card is filled,
`polypi-setup --service --start` runs it on tty1 at boot (KMSDRM 1920x1080, HDMI sound, buffer 512), and reinstall,
`remove` and `purge` behave as on the Pi 400.

## Preparing the board
1. Raspberry Pi Imager → Raspberry Pi OS **Lite**; in its settings: host name, user, network, SSH with keys only.
2. An HDMI screen (16:9 is fine), a USB keyboard, sound (HDMI, the jack or a USB sound card), optionally USB MIDI.
3. The setup step runs `sudo -n` (no password prompt over SSH). Either allow passwordless `sudo` — a file
   `/etc/sudoers.d/010_pi-nopasswd` with the line `pi ALL=(ALL) NOPASSWD:ALL`, checked with `sudo visudo -c` — or deploy
   with `--no-setup` and run the setup yourself:
   ```sh
   ssh -t pi@<pi-address> sudo ~/polypi/pi/setup_pi.sh --user pi --dir /home/pi/polypi --service --start
   ```

## Installing the package
The ready-made Debian packages (README → "Install from packages"; built by `scripts/make_deb.sh`, `development.md` →
"Packages") need no Mac: `polypi_<version>_armhf.deb` for a 32-bit OS, `_arm64.deb` for a 64-bit one
(`dpkg --print-architecture`). They are built against Debian 12 (bookworm) and run on Raspberry Pi OS 12 and 13.
```sh
sudo apt install ./polypi_<version>_armhf.deb     # apt pulls in ALSA and Mesa if missing
polypi                                            # try it
sudo polypi-setup --service --start               # the tracker on tty1 at every boot (see below)
```
What it installs:

| Path | What |
|---|---|
| `/usr/bin/polypi` → `/usr/lib/polypi/polypi` | the program; its own SDL 3.4 in `/usr/lib/polypi/libSDL3.so.0` (found through `RUNPATH=$ORIGIN`: Debian's SDL3 is older) |
| `/usr/share/polypi/sd-card` | the firmware's card files: at every start PolyPI copies the missing or changed ones onto the card (`src/storage/CardSeed`); projects and samples are never touched |
| `/usr/lib/polypi/plugins` | PolyPI's synths and effects: copied into the card's `System/Synths` and `System/Effects`; your own files there are never touched ([plugins.md](plugins.md)) |
| `/usr/bin/polypi-build-plugin`, `/usr/share/polypi/sdk` | build synths and effects of your own ([sdk/README.md](../sdk/README.md); needs `g++`) |
| `/usr/sbin/polypi-setup` | runs `/usr/lib/polypi/pi/setup_pi.sh` — the same script `deploy_pi.sh` uses, with the service files next to it |
| `/usr/share/applications/polypi.desktop`, the `polypi` icon | the application menu entry (a desktop shows it at once) |
| `/etc/default/polypi`, `/etc/security/limits.d/95-polypi.conf` | the service's options and the real-time limit of the `audio` group (conffiles) |
| `/usr/share/doc/polypi/polypi.ini.example`, `man polypi`, `man polypi-setup` | every setting, the commands |

Dependencies: `libc6`, `libstdc++6`, `libgcc-s1`, `libasound2t64 | libasound2` (renamed in trixie), and for the console
`libdrm2 libgbm1 libegl1 libgles2 libgl1-mesa-dri libudev1`. A desktop brings its own Wayland/X11/PipeWire libraries.

**Installing switches nothing on.** `sudo polypi-setup` (the user who ran `sudo`, or `--user NAME`) does what `setup_pi.sh`
does below, except what the package already owns (the menu entry, the limit, `/etc/default/polypi`):
- no option: the groups `audio video render input` and the per-board defaults in `~/.config/polypi/polypi.ini`;
- `--service [--start]`: `polypi.service` on tty1 at boot; on Raspberry Pi OS with a desktop add `--console`;
- `--desktop [--start]`: a window of the desktop, started at login;
- `--uninstall`: undoes all of it (the service, the autostart, the console boot). The user it set up is kept in
  `/var/lib/polypi/user`.

Removing the package (`sudo apt remove polypi`) runs `polypi-setup --uninstall` first, so no service or autostart is
left pointing at a removed program; `apt purge` also deletes the conffiles and `/var/lib/polypi`. The user's card
(`~/PolyPI`), settings (`~/.config/polypi`) and the firmware's state (`~/.polypi`) stay.

The package and a `deploy_pi.sh` installation can live on one Pi: each `setup_pi.sh` only touches the service, autostart
and menu entry that start its own program, but there is one `polypi.service`. Switch with
`~/polypi/pi/setup_pi.sh --uninstall` and then `polypi-setup --service`, or the other way round.

## Installing from the Mac
```sh
scripts/build_sdl3.sh armhf                       # once: sysroot + SDL3 for the Pi
scripts/deploy_pi.sh --service --start            # build, copy, set up, start at boot
```
`deploy_pi.sh` runs on the Mac (`--host pi@IP`, `--arch armhf|arm64`, `--sd DIR | --no-sd`, `--no-build`, `--no-setup`,
`--console | --desktop`, `--tests`, `--ssh-config FILE`). For a 64-bit OS: `scripts/build_sdl3.sh arm64` once, then `--arch arm64`:
1. cross-builds PolyPI;
2. copies to `~/polypi/` on the Pi: the program, `lib/libSDL3.so.0`, `polypi_uinput`, and `pi/` (the setup files from
   `packaging/`, the menu entry and its icon);
3. copies the card to `~/PolyPI` — `build/stock-sd` if you unpacked the Polyend card there (`development.md`), else just
   the system files from the firmware. It only adds and updates: projects made on the Pi are never deleted. The
   firmware's own `System/` content is then laid over it, so a `build/stock-sd` filled for an older release does not
   bring back an older `System/version.txt` ("SD /System/ content outdated" pop-up);
4. runs `~/polypi/pi/setup_pi.sh` as root on the Pi: missing packages (`libgbm1 libegl1 libgles2 libgl1-mesa-dri
   libasound2t64`…), the groups `audio video render input`, the real-time limit for the audio group, per-board defaults in
   `~/.config/polypi/polypi.ini`, the application menu entry (where there is a desktop), and the service (`--service`) or
   the desktop autostart (`--desktop`). `setup_pi.sh --uninstall` removes the service, the menu entry and the autostart.

## Start at boot
`polypi.service` takes tty1 instead of the login prompt (`PAMName=login`, `TTYPath=/dev/tty1` — a logind session on seat0,
with access to the screen, keyboard and sound). Policy:
- a crash or a "reboot" from the firmware (exit code 3) — systemd restarts the tracker after 2 s;
- a normal exit (the quit key, power-off from the firmware menu, `systemctl stop`) — tty1 gets its login prompt back
  (`packaging/pi/stopped.sh`; not during `systemctl restart`, which would otherwise cancel its own start);
- `sudo reboot` — the tracker is on screen about 30 s later.

### Raspberry Pi OS with a desktop
The desktop image starts lightdm with autologin into labwc (Wayland) on VT7 (older images and the X11 option: openbox +
lxpanel). There are two ways to use PolyPI there; `setup_pi.sh` (and `deploy_pi.sh`) switch between them.

**A window of the desktop (`--desktop`)** — `deploy_pi.sh --desktop --start`:
- One `libSDL3.so` serves both ways: SDL loads the Wayland, X11, PipeWire and PulseAudio libraries at run time, so a
  Lite image without them runs it unchanged (`scripts/build_sdl3.sh`). In a Wayland session PolyPI asks SDL for
  Wayland first (SDL 3.4 alone would take XWayland: `architecture.md`), under X11 it gets X11, on the console KMSDRM.
- The window: `[video] fullscreen = auto` is a 1600×960 window (`[video] window`), `on` the whole screen
  (`--fullscreen`). The keyboard works as on the console, the pads layer and Caps Lock included; keys reach PolyPI while
  its window has the focus.
- Sound: a desktop session uses `[audio] desktop_device` instead of `device` — empty = the desktop's sound server
  (PipeWire on Raspberry Pi OS, through SDL's PipeWire or PulseAudio backend). The server holds the cards, so the
  console's `hdmi` would be busy there; the two settings are kept apart, and the F12 menu edits the one in use. A card
  by name still works (`desktop_device = hdmi`: ALSA directly, while the server leaves the card free).
- Start: `/usr/share/applications/polypi.desktop` (the application menu, "Sound & Video"; icon `polypi`) and
  `~/.config/autostart/polypi.desktop` (XDG autostart at login, which Raspberry Pi OS's desktop runs; checked on the
  Pi 400 with labwc, and with labwc + `dex` and openbox in the VM). Both start
  `systemd-cat -t polypi ~/polypi/polypi`, so the log is in `journalctl -t polypi` as on the console.
- `--desktop` removes `polypi.service` (it would fight the desktop for the screen), gives tty1 its login prompt back and
  undoes `--console` (the boot target saved by it). With `--start` it starts PolyPI in the running session
  (`packaging/pi/desktop_start.sh`, also usable over SSH: `ssh pi@IP polypi/pi/desktop_start.sh [options]`; it finds the
  session's live Wayland socket, else the X11 display) or, with no desktop running, starts the display manager.
- Not the console's tuning: no CPU governor and no `LimitRTPRIO` from the service — the real-time limit comes from
  `/etc/security/limits.d/95-polypi.conf` (the `audio` group, at the next login).

**The console (`--console`)** — `deploy_pi.sh --console --service --start`:
- labwc keeps DRM master on the screen, so PolyPI on tty1 cannot open it while the desktop runs: the log says
  `SDL_Init(VIDEO) failed: No available video device` (SDL's debug log: `kmsdrm not available` — the connected HDMI is
  found, but `drmSetMaster` is refused) and systemd restarts the service in a loop.
- `setup_pi.sh --service` (and `deploy_pi.sh`) warns when the system boots to a desktop and points to `--console` or
  `--desktop`.
- `--console` makes the console the default (`systemctl set-default multi-user.target`, the previous target is kept in
  `/usr/local/lib/polypi/default-target`, with the package in `/var/lib/polypi/default-target`); with `--start` it also stops the running desktop, and it removes the desktop
  autostart. `setup_pi.sh --uninstall` (or `--desktop`) restores the desktop for the next boot. `raspi-config` → System
  Options → Boot → Console does the same by hand.
- Only for a test, without changing the boot: `sudo chvt 1 && sudo systemctl restart polypi` — logind pauses the desktop
  while tty1 is in front, and PolyPI gets the screen; `sudo chvt 7` (after stopping PolyPI) gives the desktop back.
- The desktop image also logs `pi` in on tty1 by itself (`getty@tty1.service.d/autologin.conf`): when PolyPI quits, a
  shell opens without a password. `--console` leaves it; `raspi-config` → Boot → Console (login required) removes it.
- The desktop image already has Mesa (GBM, EGL, GLES), so `setup_pi.sh` installs no packages there. It also runs rtkit
  and PipeWire in the user's session: SDL's ALSA thread is marked `SCHED_RESET_ON_FORK` by rtkit, which PolyPI keeps when
  it makes the thread `SCHED_FIFO` (`audio.md`); a card by name (`hdmi`) always goes through ALSA, not PipeWire.

Log: `journalctl -t polypi -f` (not `-u polypi`: the process lives in its session's scope). Extra options and the CPU
governor: `/etc/default/polypi` (`POLYPI_ARGS`, `POLYPI_GOVERNOR`).

## Sound
- `[audio] device = hdmi | hdmi1 | hdmi2 | jack | usb | card:<id> | alsa:<pcm>` (resolved by `src/audio/AlsaCards`;
  `polypi --list-audio-devices` shows the result). SDL's raw `hw:` devices do not work for the Pi's HDMI (it takes IEC958).
- `hdmi` is the HDMI port with a screen: a Pi 4 has two, and `vc4-hdmi` refuses to play on a port without one ("Unknown
  error 524"). The Nth HDMI sound card is matched with the Nth `HDMI-A` connector in `/sys/class/drm` (`vc4hdmi0` =
  `HDMI-A-1`); `hdmi1`/`hdmi2` name a port whether a screen is there or not.
- No such device (no screen on any HDMI port, USB card unplugged) or one that will not open — the HDMI port with a screen,
  else the default device, with a warning in the log. A card still held by the desktop's PipeWire (it lets an idle card go
  after ~5 s; seen when switching from `--desktop` to `--console`) is waited for up to 6 s.
- The 3.5 mm output (`jack`) always gets a buffer of at least 1152 frames, whatever `[audio] buffer` says: with less the
  card plays gaps, slows the song down and ALSA reports underruns (`audio.md` → "The Pi's 3.5 mm output"). Measured on a Pi 2;
  the other boards with a jack use the same driver. HDMI has less latency.
- The Pi 400 has no 3.5 mm jack (`jack` → the default device).
- Input (Sample Rec): the Pi has no microphone input of its own — use a USB sound card (`input_device = usb`).
- In a desktop session `[audio] desktop_device` / `desktop_input_device` apply instead (empty: PipeWire), see above.
- The render thread and SDL's device thread run in real time (`SCHED_FIFO`, `[audio] rt_priority`, by default 70/71).
  SDL raises its own priority only through rtkit (D-Bus), which a console does not have — PolyPI does it from the device callback.

## Per-board defaults
`setup_pi.sh` writes only keys that are not set yet:

| Key | Pi 2 / Zero 2 | Pi 4 / 400 / CM4 | Pi 3, 5 | Why |
|---|---|---|---|---|
| `[audio] device` | `hdmi` | `hdmi` | `hdmi` | an HDMI screen is the main use case |
| `[audio] buffer` | 512 | 128 | 256 | through HDMI; at 256 the Pi 2 has occasional xruns (512 = 26 ms queued); the Pi 400 plays at 128 without one (11.6 ms queued instead of 14.5); Pi 3/5 not measured |
| `[video] render_threads` | 4 | 4 | 4 | a frame drops from 21 to 11 ms on the Pi 2, from 11.6 to 5.3 ms (the heaviest scene) on the Pi 400 |
| CPU governor | `performance` | `performance` | `performance` | no frequency jumps under audio peaks (console only) |

## Performance (Pi 2, 900 MHz)
- All 21 demo projects of the stock card play without underruns; audio load averages 7–15 %, with peaks up to 50 %.
- A frame of the emulated screen takes 11–12 ms on 4 threads (the goal was < 8 ms), bound by memory bandwidth.
  Room left: redrawing only the changed areas, presenting without a copy through vc4.

- **Synths** (rendering alone, 8 voices, the most the firmware allows, init patches): CHIP 19 % of one core, OXIDE 29 %. As
  plugin files they cost what they did linked into the program, and sound the same bit for bit. Loading one takes 3–9 ms.
  Building one on the board itself with `polypi-build-plugin` (GCC 14): 2 s for a small one in C, about a minute for PolyD.

## Pi 400 (Cortex-A72 1.8 GHz, 4 GB, `rpi-arm64`)
Raspberry Pi OS 13 trixie with desktop, kernel 6.18; checked through the HDMI grabber, `journalctl -t polypi` and the
card copy (`--audio-file`). Pictures: `docs/screenshots/pi400-*.png`.
- **Console** (`deploy_pi.sh --arch arm64 --console --service --start`): KMSDRM 1920x1080, OpenGL ES 2, HDMI sound.
  `pi_check.sh`: every `fit` mode matches `--dump-frame` (PSNR 27–29 dB through the grabber's H.264), the F12 menu, the
  pad grid and F1 through `polypi_uinput`, the demo song through HDMI (44099 Hz by the Pi's clock, no underruns or ALSA
  xruns, the card copy without dropouts). `keys_scenario.sh` run on the board itself (KMSDRM): all 25 checks pass.
  After `sudo reboot` the tracker is on screen in about 45 s (systemd: 25 s to `multi-user.target`).
- **Both HDMI ports**: KMSDRM takes the connected one; sound follows it (`hdmi` above).
- **The built-in keyboard** ("Raspberry Pi Internal Keyboard", USB): `Caps Lock` (PADS layer), pads, `F2`, `F12` (no
  `Fn` needed), arrows and `Q`/`A` reach the tracker; pads sound through HDMI.
- **Typing a path** (F12 → SD card → Type a path) through evdev: capitals with `Shift`, `_ - . / ~`.
- **Audio load** (the render thread's share of real time): the 21 stock demos 30 s each (`polypi_audio_test --projects`)
  average 1.1–2.3 %, peaks up to 8 %, no underruns; the CHIP synth live 1.7 % / 8.6 %; the 11 Sample Editor effects and
  OXIDE (`polypi_plugins_test` on the board) pass. A demo song for 4 minutes at a 128-frame buffer with screens, the F12
  menu and help switching every second: no underrun, no xrun (`device burst 256`: SDL fills both ALSA periods at the start, `audio.md`).
- **Screen** (`ft81x_bench`, ms per frame, 1 → 4 threads): pattern 3.0 → 2.3, blending 9.3 → 5.1, bitmaps 11.6 → 5.3.
  In the tracker: the emulator 2.3 ms on average (max 3–6), presenting 4.6 ms.
- **Desktop** (`--desktop`: labwc, PipeWire): lightdm logs in, labwc starts PolyPI from XDG autostart as a 1600x960
  Wayland window (`--fullscreen`: the whole screen); "Sound & Video" → PolyPI in the panel's menu starts it too; keys and
  `Caps Lock` reach the window through the compositor; the sound goes to PipeWire's HDMI sink (heard on its monitor and in
  the grabber). Heavier than the console (no `performance` governor, the compositor): the emulator 5.5–7.4 ms, audio load
  7 % on average with peaks of 24 %, no underruns. `--console` ↔ `--desktop` switch both ways with `deploy_pi.sh … --start`.
- **USB MIDI** (a Behringer Swing keyboard): hot-plugged, shown in F12 → MIDI as device 3 with its USB path
  (`usb-1-1.2`), connected to the "PolyPI" port, its notes light `<< in`. The Swing refuses MIDI sent to it (ALSA:
  "No such device"; logged at most 5 times).

## Checking without a person
- Keys: `polypi_uinput` (a virtual USB keyboard on the Pi) + `scripts/pi_keys.py` on the Mac play the same
  `tests/keys/*.keys` scripts over SSH.
- Screen and sound: an HDMI grabber on the Mac (`development.md` → "Test board"), `scripts/pi_check.sh [--shots]`.
- **Without a screen connected:** `polypi --driver offscreen --window 1280x768 --keys-script f.keys --script-out DIR` draws
  into memory (OpenGL ES, the real sound card), plays a key script and saves what the screen would show (`shot` in the
  script; `src/frontend/KeyScript.h` has the commands). It needs neither the console nor the service stopped, so a new
  build can be tried from any folder on a copy of the card, with a `[system] state_dir` of its own. Only the HDMI output
  itself (KMSDRM) is not covered.
- `polypi` started over SSH has no console of its own, so SDL cannot mute the console keyboard: keys of the virtual (or a
  real) keyboard also reach tty1 — on a desktop image, whose tty1 logs `pi` in by itself, a shell that runs them.
  `pi_check.sh` stops tty1's getty while it runs (and brings it or the service back); do the same for a manual test:
  `sudo systemctl stop polypi getty@tty1`. `polypi.service` owns tty1 and mutes it.
