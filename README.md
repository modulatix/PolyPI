# PolyPI — Polyend Tracker CE on a Raspberry Pi

PolyPI runs the [Polyend Tracker CE](https://github.com/polyend/tracker-ce) firmware (Tracker+ feature set) on a
Raspberry Pi 2 or newer as an ordinary Linux program: the screen goes to HDMI through KMSDRM (no desktop needed),
sound goes through ALSA, and the whole tracker is played from a USB keyboard — no mouse. On Raspberry Pi OS with a
desktop it runs as a window instead (Wayland or X11, sound through PipeWire). It also runs on an ordinary Linux PC
(x86_64 or 32-bit x86) and on a Mac.

The Polyend sources are not modified: they are a git submodule, and the few changes PolyPI needs are patches applied
at build time.

## Install from packages
Ready-made packages are on the [releases page](https://github.com/modulatix/PolyPI/releases) (and, for every commit,
in the artifacts of the `packages` workflow under Actions):

| File | For |
|---|---|
| `polypi_<version>_armhf.deb` | Raspberry Pi OS 32-bit (Pi 2 and later), Debian 12 / 13 based |
| `polypi_<version>_arm64.deb` | Raspberry Pi OS 64-bit (Pi 3 and later) |
| `PolyPI-<version>-x86_64.run` | a Linux PC, 64-bit: Debian 12+, Ubuntu 22.04+, Fedora 35+ and other distributions with glibc 2.34+ |
| `PolyPI-<version>-i686.run` | a Linux PC, 32-bit x86 with SSE2 (the same distributions) |
| `PolyPI-<version>-macos.dmg` / `.zip` | the Mac app, macOS 13 or later, Apple Silicon and Intel |

**On the Pi** (`dpkg --print-architecture` tells which one):
```sh
sudo apt install ./polypi_<version>_armhf.deb
polypi                                         # try it: the whole screen on the console, a window on a desktop
sudo polypi-setup --service --start            # optional: the tracker on the console at every boot
```
Installing switches nothing on. `sudo polypi-setup` chooses how PolyPI starts: `--service` (the console at boot;
on Raspberry Pi OS with a desktop add `--console`), `--desktop` (a window started at login), or nothing;
`--uninstall` (and removing the package) undoes it. A new card in `~/PolyPI` is filled with the firmware's system
files at the first start. Details: [docs/raspberry-pi.md](docs/raspberry-pi.md#installing-the-package).

**On a Linux PC** (no root needed; `--help` lists the options):
```sh
sh PolyPI-<version>-x86_64.run      # installs into ~/.local/share/polypi, the command polypi, "PolyPI" in the menu
polypi                              # a window on the desktop (Wayland or X11); the whole screen on a text console
sh PolyPI-<version>-x86_64.run --run          # or: try it without installing
```
Running a newer `.run` updates the installation; `sh ~/.local/share/polypi/uninstall.sh` removes it. The card
(`~/PolyPI`) and the settings (`~/.config/polypi`) are never touched by either. Details, the 32-bit build, sound and
MIDI: [docs/linux.md](docs/linux.md).

**On the Mac**: open the `.dmg` and drag PolyPI to Applications. The app is not notarized (that needs a paid Apple
developer account), so macOS refuses to open it the first time: right-click it → **Open** → **Open** (on macOS 15
and later: try to open it once, then System Settings → Privacy & Security → **Open Anyway**). Or in Terminal:
```sh
xattr -dr com.apple.quarantine /Applications/PolyPI.app
```

## How installing works (from source)

Everything is built on a Mac and pushed to the Pi over SSH. **Nothing is downloaded or compiled on the Pi**, and
no PolyPI file has to be copied there by hand: `scripts/deploy_pi.sh` runs **on the Mac**, cross-compiles PolyPI,
copies the program, its files and an SD-card folder to the Pi, and then runs the setup script it just copied there.

```text
 Mac (this repository)                                    Raspberry Pi (Raspberry Pi OS Lite)
 ─────────────────────                                    ───────────────────────────────────
 scripts/build_sdl3.sh   once: Pi sysroot + SDL3
 scripts/deploy_pi.sh    cross-build ──── ssh/rsync ───▶  ~/polypi/          program, libSDL3, setup files
                                                          ~/PolyPI/          the "SD card" (projects, samples)
                                         ssh sudo ─────▶  ~/polypi/pi/setup_pi.sh
                                                            packages, groups, settings, polypi.service
                                                          on every boot: the tracker on the HDMI screen
```

## Quick start (build it yourself)

### 1. Prepare the Pi
1. Write **Raspberry Pi OS Lite** with Raspberry Pi Imager — 32-bit for a Pi 2, 32- or 64-bit for a Pi 3/4/5.
   In the Imager's settings set a host name, a user, the network, and **SSH with public-key authentication**
   (paste your Mac's `~/.ssh/id_ed25519.pub`; create it with `ssh-keygen -t ed25519` if you have none).
2. Connect an HDMI screen (16:9 is fine), a USB keyboard and sound (HDMI, the 3.5 mm jack or a USB sound card).
3. Check from the Mac: `ssh pi@<pi-address> hostname` must answer without a password.
4. The setup step needs `sudo` **without a password** (Raspberry Pi OS used to ship like that). If yours asks for one:
   ```sh
   ssh -t pi@<pi-address> 'echo "pi ALL=(ALL) NOPASSWD:ALL" | sudo tee /etc/sudoers.d/010_pi-nopasswd && sudo visudo -c'
   ```
   Or skip it and run the setup yourself — see [docs/raspberry-pi.md](docs/raspberry-pi.md).

### 2. Prepare the Mac (Apple Silicon)
```sh
brew install llvm lld cmake ninja pkgconf sdl3
git clone <this repository> PolyPI && cd PolyPI
git submodule update --init          # external/tracker-ce (Polyend) and external/SDL
scripts/build_sdl3.sh armhf          # once: Debian sysroot + SDL3 for the Pi (arm64 for a 64-bit OS)
```

### 3. Install on the Pi
```sh
cp local.env.example local.env       # once: set PI_HOST=pi@<pi-address> (git ignores local.env)
scripts/deploy_pi.sh --service --start                             # add --arch arm64 for a 64-bit OS
```
(`--host pi@<pi-address>` works too, without `local.env`.)
The tracker appears on the Pi's screen and from now on starts by itself at every boot.
On Raspberry Pi OS **with a desktop**, choose: `--desktop --start` instead of `--service --start` runs PolyPI as a window
started at login (and puts it in the application menu); `--console --service --start` boots the Pi to the console instead
([docs/raspberry-pi.md](docs/raspberry-pi.md)).
Run the same command again after changing the code: it rebuilds and updates only what changed.

### 4. Play
The keys are in [docs/keyboard.md](docs/keyboard.md); **F1** shows them on screen, **F12** opens the PolyPI settings
(SD card folder, screen, sound, pads, MIDI). Projects and samples live in `~/PolyPI` on the Pi.

## The Mac app
```sh
cmake --preset host && cmake --build --preset host --target macos_app    # → build/host/PolyPI.app
```
Drag `build/host/PolyPI.app` to Applications. It runs the tracker in a window (`Cmd+Q` quits), keeps its card in
`~/PolyPI` (choose another folder with F12 → SD card) and fills a new card with the firmware's system files on its first
start. Settings: `~/.config/polypi/polypi.ini`; log: `~/Library/Logs/PolyPI.log`. This app bundles SDL3 from Homebrew and
runs on the macOS version it was built on and later; `scripts/make_macos_package.sh` builds the one to hand out (macOS 13+,
Apple Silicon and Intel, [docs/development.md](docs/development.md#packages)). USB MIDI devices work through CoreMIDI,
and DAWs see a "PolyPI" MIDI port.

## Your own synths
Synths are files on the card (`System/Synths`), as on the hardware, and you can add your own without rebuilding PolyPI:
take the sources you would build a `.psyn` from, build them with the tool that comes with every package
(`polypi-build-plugin` on a Pi) and copy the file to the card. Sample Editor effects work the same way
(`System/Effects`). How: [sdk/README.md](sdk/README.md).

## Developing on the Mac
```sh
cmake --preset host && cmake --build --preset host && ctest --preset host
build/host/bin/polypi            # the tracker in a window; --help lists every option
```
Presets: `host` (this Mac), `rpi-armhf` (Pi, 32-bit OS), `rpi-arm64` (Pi, 64-bit OS), `linux-x86_64` and `linux-i686`
(a Linux PC); programs land in
`build/<preset>/bin`. Checks and conventions: [docs/development.md](docs/development.md).

## Repository layout
| Path | Contents |
|---|---|
| `src/` | PolyPI's code by subsystem: `core/` (building the firmware), `platform/`, `storage/`, `audio/`, `midi/`, `input/`, `config/`, `plugins/` (loading synths and effects), `ft81x/` (screen chip emulation), `frontend/` (SDL3, settings menu), `app/` |
| `tests/` | `unit/` (C++), `keys/` (keyboard scripts), `ft81x/` (render tests), `tools/` |
| `sdk/` | the kit for people who write synths and effects for PolyPI ([guide](sdk/README.md)) |
| `patches/` | changes to the Polyend sources, applied at build time |
| `packaging/` | what is installed on the Pi (setup script, systemd service, example `polypi.ini`), the Debian package's files (`deb/`), the Linux PC installer (`linux/`) and the macOS app files (`Info.plist`, icon) |
| `scripts/` | SDL3 and sysroot build, deploy to the Pi, packages (`make_deb.sh`, `make_linux_run.sh`, `make_macos_package.sh`), automated checks |
| `cmake/` | cross-compilation toolchains (clang + lld + sysroot, on macOS or Linux) |
| `.github/workflows/` | CI: the packages for every commit, a release for a `v*` tag |
| `docs/` | documentation ([index](docs/README.md)) |
| `external/` | submodules: `tracker-ce` (Polyend, read-only), `SDL` |
| `build/` | everything generated (not in git) |

## License
PolyPI's own code — everything in this repository except what is listed below — is under the **MIT License**
(`LICENSE`).

Not covered by that:
| Path | License |
|---|---|
| `external/tracker-ce` (the Polyend firmware, a submodule) and the files that `patches/` change | MIT with Polyend's restriction on commercial hardware clones — `external/tracker-ce/LICENSE` |
| `external/SDL` (submodule) | zlib |
| `src/ft81x/third_party/stb_image.h` | public domain / MIT (choose either) |
| `src/ft81x/third_party/font8x8.h` | zlib (from SDL; the glyphs are public domain) |

A PolyPI program contains the Polyend firmware, so whoever distributes it is bound by Polyend's license as well — in
particular by its ban on commercial hardware clones (`external/tracker-ce/LICENSE`, part 2). PolyPI is a personal,
non-commercial port.
