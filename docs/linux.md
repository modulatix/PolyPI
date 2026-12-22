# PolyPI on a Linux PC

PolyPI also runs on an ordinary Linux computer, 64-bit (x86_64) or 32-bit (i686) x86: as a window of the desktop
(Wayland or X11), or on a text console without a desktop (KMSDRM). It comes as a self-extracting installer — one file,
a short shell script with the program attached — that installs for the current user without root.

## What is supported
| File | CPU | Systems |
|---|---|---|
| `PolyPI-<version>-x86_64.run` | any 64-bit x86 | glibc 2.34 or later: Debian 12+, Ubuntu 22.04+ (Mint 21+, Pop!_OS 22.04+, elementary 7+), Fedora 35+, RHEL / Alma / Rocky 9+, openSUSE Tumbleweed and Leap 16, Arch, Manjaro… |
| `PolyPI-<version>-i686.run` | 32-bit x86 with SSE2 (Pentium 4, Athlon 64 and later) | the same glibc: Debian 12 i386, or the 32-bit libraries of a 64-bit system |

- Not supported: distributions with glibc older than 2.34 (Debian 11, Ubuntu 20.04, openSUSE Leap 15, CentOS 7/8),
  musl-based ones (Alpine), NixOS without `nix-ld`. The installer checks the CPU, the glibc version and the libraries
  and says what is missing.
- What PolyPI needs from the system: glibc, `libasound.so.2` (ALSA's library: on every desktop) and `libgcc_s.so.1`.
  Everything else — the windowing (Wayland, X11, libdecor), OpenGL / OpenGL ES, PipeWire, PulseAudio, udev, D-Bus — is
  loaded at run time when the system has it, so the same file runs on a desktop and on a minimal console system. SDL 3.4
  is built in (its own `libSDL3.so.0`); the C++ library is linked into the program.
- Checked: x86_64 on Debian 13 amd64 in an emulated QEMU PC (labwc on Wayland and openbox on X11, PipeWire, an Intel
  HDA sound card: `development.md` → "The amd64 VM"); i686 on the 32-bit libraries of that Debian 13 (multiarch). CI
  starts both on Ubuntu 24.04 (the `linux` job). Not checked on real hardware, GNOME, KDE, NVIDIA's driver, Fedora /
  Arch, or a 32-bit kernel yet.

## Installing
```sh
sh PolyPI-<version>-x86_64.run          # or: chmod +x PolyPI-*.run && ./PolyPI-<version>-x86_64.run
polypi                                  # or "PolyPI" in the applications menu (Sound & Video / Multimedia)
```
| Option | What |
|---|---|
| (none) | install for this user, or update an earlier installation |
| `--install-dir DIR` | install into (or, with `--uninstall`, remove from) `DIR` |
| `--no-menu` | only the files: no menu entry and no `polypi` command |
| `--uninstall` | remove the installation |
| `--run [ARGS]` | run PolyPI without installing it (unpacked into `~/.cache/polypi-run.*`, removed when it quits); `ARGS` go to `polypi` |
| `--extract DIR` | only unpack the files |
| `--check` | check the file's checksum, the computer and the libraries; install nothing |
| `--version`, `--help` | |

What goes where (as root, without `--install-dir`: `/opt/polypi`, `/usr/local/bin`, `/usr/local/share/applications`,
for every user):
| Path | What |
|---|---|
| `~/.local/share/polypi/` | `polypi`, `libSDL3.so.0`, `plugins/` (PolyPI's synths and effects), `sdk/` (`build_plugin.sh`: synths of your own), `sd-card/` (the firmware's card files), `polypi.svg`, `polypi.ini.example`, `README`, `licenses/`, `uninstall.sh`, `.polypi-install` (what was installed where) |
| `~/.local/bin/polypi` | a link to the program (most distributions have `~/.local/bin` in `PATH` once it exists: log in again) |
| `~/.local/share/applications/polypi.desktop` | the menu entry (icon from the installation, `StartupWMClass=polypi`) |
| `~/PolyPI` | the card (projects, samples): filled with the system files at the first start, never touched by the installer |
| `~/.config/polypi/polypi.ini`, `~/.polypi/` | PolyPI's and the firmware's settings, never touched by the installer |

- **Updating:** run the newer `.run`. The program's folder is replaced as a whole (a running PolyPI keeps going until it
  quits); the card and the settings stay.
- **Uninstalling:** `sh ~/.local/share/polypi/uninstall.sh` or `sh PolyPI-<version>-x86_64.run --uninstall`. The card
  and the settings stay; delete `~/PolyPI`, `~/.config/polypi` and `~/.polypi` by hand for a clean slate.
- The installer refuses to install into a folder that has other files and no `.polypi-install`, and removes only the
  command and the menu entry that point to its own installation.
- A damaged or incomplete download is caught by the SHA-256 (or, without `sha256sum`, the `cksum`) of the attached
  program.

## Using it
- **A desktop:** a 1600×960 window (`--fullscreen` or `[video] fullscreen = on`: the whole screen). In a Wayland session
  PolyPI asks SDL for Wayland first, under X11 it uses X11 (`architecture.md` → "Screen"). Keys reach it while its window
  has the focus; the whole tracker is played from the keyboard ([keyboard.md](keyboard.md); F1 shows the keys, F12 the
  PolyPI menu).
- **A text console** (no desktop running, or a free virtual terminal: Ctrl+Alt+F3): `polypi` takes the whole screen
  through KMSDRM, as on a Pi. The user needs the keyboard's device files: `sudo usermod -aG input $USER` (log in again).
  A running desktop keeps the screen for itself (as on a Pi: `raspberry-pi.md` → "Raspberry Pi OS with a desktop").
  Not checked on a PC yet.
- The log goes to the terminal PolyPI was started from (`--log FILE` or `[log] file` to keep it); started from the menu,
  wherever the desktop sends its programs' output (the systemd journal on most desktops: `journalctl --user -t polypi`
  or `journalctl -b | grep polypi`).

## Sound
- On a desktop the sound goes to its sound server (PipeWire or PulseAudio, through SDL), `[audio] desktop_device` empty;
  on a console straight to ALSA's default device (`[audio] device`). F12 → Sound lists the devices; a card by name
  (`desktop_device = usb`, `hw:1`) goes to ALSA directly while the server leaves it free. Details: [audio.md](audio.md).
- Sample recording takes the default input of the sound server or of ALSA.
- Real-time priority: on a desktop the audio threads ask rtkit (PipeWire's desktops run it); on a console they need the
  `audio` group with a real-time limit (`/etc/security/limits.d/`, as the Pi package sets up: `raspberry-pi.md`). The
  installer changes no system settings, so without either PolyPI runs at normal priority and a larger buffer
  (`--audio-buffer 512`) may be needed on a busy machine.

## MIDI
Through the ALSA sequencer, as on the Pi ([midi.md](midi.md)): USB MIDI devices appear in F12 → MIDI as they are
plugged in, and other programs see a "PolyPI" port (`aconnect -l`). The kernel's `snd-seq` module is loaded on demand
on desktop distributions (`sudo modprobe snd-seq` otherwise).

## The 32-bit build
- The CPU must have SSE2: the build uses SSE arithmetic instead of the x87 (the same results as the other builds, and
  much faster). Every CPU fast enough for PolyPI has it.
- On a 64-bit distribution it needs the 32-bit libraries, which the installer names when they are missing. Debian /
  Ubuntu: `sudo dpkg --add-architecture i386 && sudo apt update && sudo apt install libc6:i386 libgcc-s1:i386
  libasound2t64:i386` (Debian 12, Ubuntu 22.04: `libasound2:i386`); a window and sound also need the 32-bit X11 or
  Wayland, Mesa (`libgl1-mesa-dri:i386 libegl1:i386 libgl1:i386`) and `libpipewire-0.3-0t64:i386` / `libpulse0:i386`.
  Fedora: `sudo dnf install glibc.i686 libgcc.i686 alsa-lib.i686` (+ `mesa-libGL.i686 libX11.i686 pipewire-libs.i686`…).
  The x86_64 build is the better choice there.
- Projects and every file format are the same as on the Tracker, the Pi and the Mac: the structures PolyPI writes keep
  the hardware's layout on i686 too (`scripts/layout_audit.py`, which compares every build with the Tracker's ABI).
- 64-bit file sizes and inode numbers (`_FILE_OFFSET_BITS=64`) work, but `time_t` is 32-bit: file dates after 2038
  cannot be read (as on the 32-bit Pi build).

## Known limitations
- No AppImage, Flatpak or distribution packages: the `.run` is the one format.
- The installer does not set up real-time limits, the `input` group or a start at boot (the Pi's `polypi-setup` does
  that on a Pi only).
- The window is not HiDPI-aware beyond SDL's own scaling: `--window WxH` or `[video] window` sets its size.

## Building it
`cmake --preset linux-x86_64` / `linux-i686` and `scripts/make_linux_run.sh x86_64|i686`, on a Mac or on Linux, with the
same clang + lld + Debian bookworm sysroot as the Pi builds: [development.md](development.md#packages).
