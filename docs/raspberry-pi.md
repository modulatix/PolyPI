# PolyPI on a Raspberry Pi

Supported: Raspberry Pi 2 and newer with Raspberry Pi OS (Bookworm or newer), without a desktop (Lite). An image with a
desktop works once it boots to the console (`--console`, see "Raspberry Pi OS with a desktop").

| Build | Boards | OS |
|---|---|---|
| `rpi-armhf` | Pi 2, 3, 4, 5, Zero 2 W | 32-bit |
| `rpi-arm64` | Pi 3, 4, 5, Zero 2 W | 64-bit |

Tested on a Pi 2 Model B (Raspbian 13 trixie, 32-bit, `rpi-armhf`) and a Pi 400 (Raspberry Pi OS 13 trixie with desktop,
64-bit, `rpi-arm64`; the log shows KMSDRM on `HDMI-A-1` at 1920x1080 with OpenGL ES 2 and HDMI sound, but the picture was
not seen: its HDMI link to the grabber carried sound and no video, a cable or port fault). Pi 3/5 have not been run on
hardware yet.

## Preparing the board
1. Raspberry Pi Imager → Raspberry Pi OS **Lite**; in its settings: host name, user, network, SSH with keys only.
2. An HDMI screen (16:9 is fine), a USB keyboard, sound (HDMI, the jack or a USB sound card), optionally USB MIDI.
3. The setup step runs `sudo -n` (no password prompt over SSH). Either allow passwordless `sudo` — a file
   `/etc/sudoers.d/010_pi-nopasswd` with the line `pi ALL=(ALL) NOPASSWD:ALL`, checked with `sudo visudo -c` — or deploy
   with `--no-setup` and run the setup yourself:
   ```sh
   ssh -t pi@<pi-address> sudo ~/polypi/pi/setup_pi.sh --user pi --dir /home/pi/polypi --service --start
   ```

## Installing from the Mac
```sh
scripts/build_sdl3.sh armhf                       # once: sysroot + SDL3 for the Pi
scripts/deploy_pi.sh --service --start            # build, copy, set up, start at boot
```
`deploy_pi.sh` runs on the Mac (`--host pi@IP`, `--arch armhf|arm64`, `--sd DIR | --no-sd`, `--no-build`, `--no-setup`,
`--console`, `--tests`). For a 64-bit OS: `scripts/build_sdl3.sh arm64` once, then `--arch arm64`:
1. cross-builds PolyPI;
2. copies to `~/polypi/` on the Pi: the program, `lib/libSDL3.so.0`, `polypi_uinput`, and `pi/` (the setup files from
   `packaging/`);
3. copies the card to `~/PolyPI` — `build/stock-sd` if you unpacked the Polyend card there (`development.md`), else just
   the system files from the firmware. It only adds and updates: projects made on the Pi are never deleted;
4. runs `~/polypi/pi/setup_pi.sh` as root on the Pi: missing packages (`libgbm1 libegl1 libgles2 libgl1-mesa-dri
   libasound2t64`…), the groups `audio video render input`, the real-time limit for the audio group, per-board defaults in
   `~/.config/polypi/polypi.ini`, and the service. `setup_pi.sh --uninstall` removes the service.

## Start at boot
`polypi.service` takes tty1 instead of the login prompt (`PAMName=login`, `TTYPath=/dev/tty1` — a logind session on seat0,
with access to the screen, keyboard and sound). Policy:
- a crash or a "reboot" from the firmware (exit code 3) — systemd restarts the tracker after 2 s;
- a normal exit (the quit key, power-off from the firmware menu, `systemctl stop`) — tty1 gets its login prompt back
  (`packaging/pi/stopped.sh`; not during `systemctl restart`, which would otherwise cancel its own start);
- `sudo reboot` — the tracker is on screen about 30 s later.

### Raspberry Pi OS with a desktop
The desktop image starts lightdm with autologin into labwc (Wayland) on VT7. labwc keeps DRM master on the screen, so
PolyPI on tty1 cannot open it: the log says `SDL_Init(VIDEO) failed: No available video device` (SDL's debug log:
`kmsdrm not available` — the connected HDMI is found, but `drmSetMaster` is refused) and systemd restarts the service in a
loop, while the screen keeps showing the desktop. PolyPI is not built with SDL's Wayland/X11 drivers, so it cannot run as a
window there either.
- `setup_pi.sh --service` (and `deploy_pi.sh`) warns when the system boots to a desktop.
- `--console` (`deploy_pi.sh --console --service --start`) makes the console the default (`systemctl set-default
  multi-user.target`, the previous target is kept in `/usr/local/lib/polypi/default-target`); with `--start` it also stops
  the running desktop. `setup_pi.sh --uninstall` restores the desktop for the next boot. `raspi-config` → System Options →
  Boot → Console does the same by hand.
- Only for a test, without changing the boot: `sudo chvt 1 && sudo systemctl restart polypi` — logind pauses the desktop
  while tty1 is in front, and PolyPI gets the screen; `sudo chvt 7` (after stopping PolyPI) gives the desktop back.
- The desktop image also logs `pi` in on tty1 by itself (`getty@tty1.service.d/autologin.conf`): when PolyPI quits, a
  shell opens without a password. `--console` leaves it; `raspi-config` → Boot → Console (login required) removes it.
- The desktop image already has Mesa (GBM, EGL, GLES), so `setup_pi.sh` installs no packages there.

Log: `journalctl -t polypi -f` (not `-u polypi`: the process lives in its session's scope). Extra options and the CPU
governor: `/etc/default/polypi` (`POLYPI_ARGS`, `POLYPI_GOVERNOR`).

## Sound
- `[audio] device = hdmi | hdmi2 | jack | usb | card:<id> | alsa:<pcm>` (resolved by `src/audio/AlsaCards`;
  `polypi --list-audio-devices` shows the result). SDL's raw `hw:` devices do not work for the Pi's HDMI (it takes IEC958).
- No such device (HDMI without a screen, USB card unplugged) — the default device, with a warning in the log.
- Input (Sample Rec): the Pi has no microphone input of its own — use a USB sound card (`input_device = usb`).
- The render thread and SDL's device thread run in real time (`SCHED_FIFO`, `[audio] rt_priority`, by default 70/71).
  SDL raises its own priority only through rtkit (D-Bus), which a console does not have — PolyPI does it from the device callback.

## Per-board defaults
`setup_pi.sh` writes only keys that are not set yet:

| Key | Pi 2 / Zero 2 | Pi 3+ | Why |
|---|---|---|---|
| `[audio] device` | `hdmi` | `hdmi` | an HDMI screen is the main use case |
| `[audio] buffer` | 512 | 256 | at 256 the Pi 2 has occasional xruns; 512 = 26 ms latency |
| `[video] render_threads` | 4 | 4 | a frame drops from 21 to 11 ms on the Pi 2 |
| CPU governor | `performance` | `performance` | no frequency jumps under audio peaks |

## Performance (Pi 2, 900 MHz)
- All 21 demo projects of the stock card play without underruns; audio load averages 7–15 %, with peaks up to 50 %.
- A frame of the emulated screen takes 11–12 ms on 4 threads (the goal was < 8 ms), bound by memory bandwidth.
  Room left: redrawing only the changed areas, presenting without a copy through vc4.

## Checking without a person
- Keys: `polypi_uinput` (a virtual USB keyboard on the Pi) + `scripts/pi_keys.py` on the Mac play the same
  `tests/keys/*.keys` scripts over SSH.
- Screen and sound: an HDMI grabber on the Mac (`development.md` → "Test board"), `scripts/pi_check.sh [--shots]`.
