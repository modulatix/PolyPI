# Making synths and effects for PolyPI

A synth is one file in the card's `System/Synths` folder. You build it from the same sources as a `.psyn` for the
hardware (Polyend's synth plugin SDK), copy it to the card, and PolyPI lists it and plays it, much like a DAW does with
its AU and VST instruments. PolyPI itself is not rebuilt, you need no source code of it, and a file you built goes on
working in later releases while their plugin interface has the same number (`API` in the file, now 1). The difference from the hardware: a `.psyn` is Cortex-M7 machine code, PolyPI needs a build for the computer
it runs on, `<CODE_NAME>.<platform>.synth`:

| Platform | For |
|---|---|
| `armhf` | Raspberry Pi OS 32-bit (Pi 2 and later) |
| `arm64` | Raspberry Pi OS 64-bit (Pi 3 and later) |
| `x86_64`, `i686` | a Linux PC, 64- and 32-bit |
| `macos` | a Mac, Apple Silicon and Intel in one file |

Files for several platforms, and the `.psyn` for a Tracker, can lie on one card side by side: each takes its own.

## From source to sound
1. **A compiler.** Raspberry Pi OS, Debian, Ubuntu: `sudo apt install g++` (tried with GCC 14 of Raspberry Pi OS 13); macOS:
   `xcode-select --install`.
2. **This SDK.** The PolyPI packages carry it, so it fits the installed version:

   | Installed from | The build tool |
   |---|---|
   | the Raspberry Pi package (`.deb`) | `polypi-build-plugin` |
   | the Linux PC installer (`.run`) | `~/.local/share/polypi/sdk/build_plugin.sh` |
   | the Mac app | `/Applications/PolyPI.app/Contents/Resources/sdk/build_plugin.sh` |
   | a PolyPI source tree | `scripts/make_plugin_sdk.sh ~/polypi-sdk`, then `~/polypi-sdk/build_plugin.sh` |

3. **Try it** with the smallest example, plain C (`SDK` is the folder of the tool; `/usr/share/polypi/sdk` for the
   package), straight onto the card, which is `~/PolyPI` unless you changed it:
   ```sh
   polypi-build-plugin --card ~/PolyPI /usr/share/polypi/sdk/synths/simple_sine
   ```
   It writes `~/PolyPI/System/Synths/SINE.armhf.synth` (on a 32-bit Pi).
4. **Hear it.** PolyPI finds new files when it starts. When it is running: F12, *SD card*, *Read the card again*. Then
   pick *SINE* as the engine of a synth instrument.

A new version: build it again over the old file and read the card again. The parts that use the synth are reloaded and
keep their patches.

## Your own synth
A folder with your sources and a `psyn.conf`:
```ini
# my-synth/psyn.conf: "KEY = value" lines, the arguments of the SDK's psyn_builder.py in capitals
CODE_NAME = MYSYN
DISPLAY_NAME = My Synth
SOURCES = src/plugin.cpp src/voice.cpp
INCLUDES = src
OUTPUT_CHANNELS = 1
SUPPORTS_IDLE_SLEEP = 1
```
```sh
polypi-build-plugin --card ~/PolyPI my-synth      # or: -o DIR for another folder
```

| Key | Meaning | Default |
|---|---|---|
| `CODE_NAME` | the short name in lists and of the file, up to 7 letters and digits | required |
| `SOURCES` | `.c` and `.cpp` files, relative to the folder, separated by spaces | required |
| `INCLUDES` | your include folders, relative to the folder | |
| `DISPLAY_NAME` | up to 23 characters | `CODE_NAME` |
| `PATCH_FOLDER` | patches live in `System/Synths/Patches/<this>`, up to 15 characters | `CODE_NAME` |
| `TYPE_ID_PLAY_TRACKER`, `TYPE_ID_WAVE` | the number patches and projects remember the synth by; `0`: given at start, from 100 on in the order of the names | `0` |
| `DEFAULT_VOICES`, `MAX_VOICES` | 1 to 8 | `4`, `8` |
| `OUTPUT_CHANNELS` | `1` mono, `2` stereo | `2` |
| `HAS_SAMPLE_SLOTS`, `SUPPORTS_IDLE_SLEEP`, `HAS_VOICE_TICK_IDLE`, `HAS_RANDOMIZE_PATCH`, `RENDERS_AUX` | `1` if the engine does that | `0` |

The code is what the hardware takes: `PSYN_REGISTER_CPP_VOICE(MyVoice)` in one C++ file, or `psyn_plugin_entry()` in
plain C. Polyend's tutorial is `docs/custom_synth_sdk.md` in the tracker-ce repository; here in `tracker-ce/` are its
headers and two full engines, CHIP and OXIDE (with a sample slot); `synths/` has their `psyn.conf`. The folder to copy and start
from is `synths/simple_sine`, plain C. For a Tracker, build the same sources with the SDK's own `Makefile` (`arm-none-eabi-g++`).

What to keep in mind here:
- C++20 without exceptions and RTTI, and `-ffast-math`, as on the hardware. The C and C++ libraries are there in full.
- `sizeof(void*)` is 8 on most platforms. Pointers do not fit into an `int`.
- A voice *writes* its block in `voice_render_audio()`, silence too. The buffers are not cleared for it and hold an earlier
  block: adding to them builds up into a roar. Polyend's own `simple_sine.c` does that, the copy in `synths/` does not.
- `new` and `malloc` use the computer's memory, `slot_alloc` the 1.9 MB pool of the hardware.
- Never allocate or read files while rendering audio.
- A type id of its own is safer than `0`: with `0` the number depends on which other synths are on the card.

## Sample Editor effects
An effect is a `.c` file as in Polyend's `editor-fx-sdk` (`tracker-ce/editor-fx-sdk/effects` has eleven): `// PTFX_NAME: ...`
comments, `PLUGIN_PARAMS`, `plugin_init`, `plugin_set_param`, `plugin_process_block`. The same tool builds it:
```sh
polypi-build-plugin --card ~/PolyPI my_effect.c    # -> ~/PolyPI/System/Effects/my_effect.armhf.effect
```
It is in the Sample Editor's list under *Load Effect...*, at once, without reading the card again.

## When it does not show up
PolyPI skips a file it cannot use and says why in its log (`journalctl -t polypi` on a Pi, `~/Library/Logs/PolyPI.log`
for the Mac app, the terminal otherwise):

| The log says | What to do |
|---|---|
| `built for arm64, this PolyPI needs armhf` | normal on a shared card; build it for this platform too |
| `built for plugin interface 2, this PolyPI has 1` | build it with the SDK of the installed version |
| `damaged (...)` | copy the file again |
| `... file(s) for Polyend hardware` | a `.psyn` is for a Tracker, build the `.synth` |
| `version 'GLIBC_2.38' not found` | built on a newer system than this one; build it here |

A synth is a program: it runs with PolyPI's rights, and a bug in it can crash PolyPI. Use only files you trust. If
PolyPI does not start any more, take the file off the card.

## Building for another platform
`build_plugin.sh` builds for the machine it runs on. With a cross compiler, name it in `CC` and `CXX`:
```sh
CC=aarch64-linux-gnu-gcc CXX=aarch64-linux-gnu-g++ build_plugin.sh my-synth     # -> MYSYN.arm64.synth
```
In a PolyPI source tree the cross toolchains of the presets do it, from a Mac or a Linux PC:
```sh
cmake --preset rpi-armhf -DPOLYPI_EXTRA_SYNTHS=/path/to/my-synth
cmake --build --preset rpi-armhf --target plugins                               # -> build/rpi-armhf/plugins/MYSYN.armhf.synth
```

Licences: this SDK's headers, examples and engines are Polyend's and their contributors' (`tracker-ce/LICENSE`), the
libraries in `tracker-ce/util/3rdparty` have their own; `build_plugin.sh`, `include/` and `synths/` are PolyPI's (MIT).
