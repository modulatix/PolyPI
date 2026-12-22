# Synths and Sample Editor effects as files

On the hardware synths and effects are files on the SD card with Cortex-M7 machine code:
- synths — `/System/Synths/<CODE>.psyn` (`synth/source/synths/PsynLoader`: copies the image into SDRAM, relocates it, jumps
  to the Thumb entry point `psyn_plugin_entry`);
- Sample Editor effects — `.ptfx` from `/System/Effects` ("Load Effect...", `core/effector/ptfx_loader`: the code goes into
  a buffer, `plugin_init/plugin_set_param/plugin_process_block` are called at offsets from the header).

PolyPI does the same with **plugin files** in the same two folders: native modules (an ELF shared object, a Mach-O bundle)
built from the same SDK sources for the platform PolyPI runs on. The idea is that of AU and VST: PolyPI is the host, a
plugin is a file of its own with a stable interface, synths are the instruments, Sample Editor effects the effects (real
AU or VST files are something else and do not work). Nobody has to rebuild PolyPI to add a synth: write it
with Polyend's SDK, build the file, copy it to the card. **The author's guide is [`sdk/README.md`](../sdk/README.md)**;
this page is about how it works. PolyPI does not run `.psyn` and `.ptfx` files, whoever made them.

## What is there

| | Comes with PolyPI | Not there |
|---|---|---|
| Synths | **CHIP** (Chiptune, type id 8), **OXIDE** (Oxide, id 100 — dynamic, as on the hardware): `synth-plugin-sdk/engines/*.cpp` | Polyend's own (ACD, DIRT, FAT, PERC, PHZ, VAP, WTFM): published only as `.psyn` |
| Sample Editor effects | all 11 of `editor-fx-sdk/effects/*.c`: Add Silence, Analog Kick Gen, Chiptune Voice Gen, Convolution Reverb, Sample Cross-Mod, Haas Effect, Multi-Mode Filter, Speech Gen, Stereo Delay, Stereo to Mono, Transient Shaper | effects published only as `.ptfx` |
| Built-in Sample Editor effects (17, `core/effector/mtEffect*.cpp`) | all — ordinary core code | — |

## A plugin file (`src/plugins/PluginFile`)
`<CODE_NAME>.<platform>.synth` or `<source name>.<platform>.effect`; the platform is `armhf`, `arm64`, `x86_64`, `i686`
or `macos` (arm64 and x86_64 in one module). A short text header (`head -20 CHIP.armhf.synth` shows it), then the module:
```
PolyPI plugin 1
KIND = synth
PLATFORM = armhf
API = 1                  PSYN_API_VERSION of the SDK; 1 for effects
CODE_NAME = CHIP         the psyn.conf keys; an effect has NAME, AUTHOR, FLAGS, SCRATCH from its PTFX_* comments
...
BUNDLED = 1              only in the files that come with PolyPI
SIZE = 80934             of the module
CKSUM = 1930511436       POSIX cksum of the file without this line
                         an empty line, then the module
```
Why not a bare `.so`: the program must know the name, the platform and the voices without running code, and the system's
loader crashes on a damaged library (a card pulled out while copying). The checksum catches that before it. The header
is text so that a shell script can write it: an author needs a compiler and nothing else.

A module exports one constant, `polypi_synth` or `polypi_effect` (`sdk/include/polypi_plugin.h`); `build_plugin.sh` adds
the source file with it. The interfaces themselves are Polyend's plain C ones (`PsynHostApi`, `PsynPluginApi`, the four
functions of an effect), so the C++ libraries of the program and the module never meet: on Linux libstdc++ is linked into
the module, everything but the constant is hidden.

### The interface
**A plugin built for one PolyPI release works in the later ones as long as the interface number (`API`) stays the same.**
- The number is `PSYN_API_VERSION` of Polyend's SDK for synths, `kApi` in `EffectPlugins.cpp` for effects; both are 1. A
  file with another number is skipped, with a line that says so.
- Within a number functions may only be added at the end of the tables. The constant has the sizes the module was built
  with: an older module's missing functions are null for the firmware (never what lies behind its table), a module that
  knows more functions than the program has is refused.
- `static_assert`s in `SynthPlugins.cpp` and `EffectPlugins.cpp` hold the layout the first plugin files were built with. If
  one fails after a move to another tracker-ce release, the interface changed: it needs a new number, and the release
  notes have to say that plugins must be rebuilt.
- The rest that must stay: the file format's first line, the constants' names and structures, the platform names, the CPU
  baselines of `build_plugin.sh`. A module built on an older system runs on a newer one, not the other way round (glibc).

## Loading (`src/plugins/PluginModule`)
- A module is never opened from the card itself: the card may be FAT or mounted `noexec`, and copying a new build over a
  loaded library would pull its code from under the program. Linux: `memfd_create` + `dlopen("/proc/self/fd/N")`, nothing
  is written (a few milliseconds on a Pi 2). macOS: a copy in `~/Library/Caches/PolyPI/plugins` (the system checks every new library for 0.1–0.4 s, a
  known one is there in 1 ms).
- After an engine is unloaded (its image is evicted or its file replaced) the next load starts with fresh static data, as
  on the hardware.
- What cannot be used is skipped with one line in the log: another platform, another interface version, damage, a library
  the system misses, a `.psyn`. The list of messages is in `sdk/README.md`. A plugin that loads runs with the program's
  rights, and a bug in it can crash the program.

### Synths (`SynthPlugins.cpp`, patch 0007)
- `core/synth/Synth.cpp` gives PsynLoader a folder of our own instead of the card's `/System/Synths`. Each listing reads
  the plugin files again, opens the usable ones and shows a `<CODE>.psyn` for each: a real 128-byte `PsynHeader` made from
  the plugin file's header, and its size and checksum in place of the code.
- `PsynLoader.cpp` calls `polypi::loadSynthPlugin(code_name)` instead of jumping into the image and
  `unloadSynthPlugin` when it drops one. The rest is the firmware's: type ids in the order of the names (`0` in the file →
  100, 101...), metadata, voice sleep, sample slots, randomise, eviction. Its rescan after a card change compares the
  "code", so it finds new files and reloads replaced ones, also while a part plays them. F12 → *SD card* → *Read the card
  again* does a card change without one.
- `synth-plugin-sdk/include/psyn/psyn_cpp_bridge.h`: under `PLATFORM_RPI` the bridge's bare-metal runtime is off (its own
  `operator new/delete`, `malloc` wrappers into the plugin arena, newlib stubs). C++ engines allocate from the ordinary
  heap; the `PsynLoader` arena (1.9 MB) serves `slot_alloc` and the WAV files of `load_wav_file`.
- `util/3rdparty/enum_util.h`: clang spells an enumerator from an anonymous namespace as
  `ns::(anonymous namespace)::E::k`, and the "name without `(`" check took it as invalid → `EnumMax` = −128 → engine
  parameter arrays of negative length. Under `PLATFORM_RPI` only a value that starts with `(` is invalid.

### Effects (`EffectPlugins.cpp`, patch 0008)
- "Load Effect..." lists `*.<platform>.effect`. `PtfxLoader::readHeader` and `loadPlugin` get a 472-byte `PtfxHeader` made
  from the file and the module's `PLUGIN_PARAMS`, with the texts of list and text parameters in the code buffer, byte for
  byte as `ptfx_builder.py` lays them out (the UI reads them there; `scripts/effect_header_check.py`), and the module's
  functions instead of addresses in the buffer.
- One effect is loaded at a time; if the next one cannot be, the one before stays.

## The files PolyPI comes with (`BundledPlugins.cpp`)
They lie next to the program (`/usr/lib/polypi/plugins`, `PolyPI.app/Contents/Resources/plugins`, `~/polypi/plugins` of
`deploy_pi.sh`, `build/<preset>/plugins`) and are copied to the card whenever one is mounted: files that are missing, older
or damaged. A file of the same name without `BUNDLED = 1` is somebody's own build and stays. A deleted one comes back at
the next start. The same step removes the code-less `<effect>.ptfx` files that PolyPI up to 0.2.0 put on the card.

## Projects and synths that are not there
In a project a synth part stores `synthType` — an **index** into the device's alphabetical engine list (on the Tracker+
factory card — ACD, CHIP, DIRT, FAT, OXIDE, PERC, VAP, WTFM) — while the part's patch (`<project>/<n>.patch`, protobuf)
holds the real type id. When loading, the firmware: index outside the list → default part settings; the patch's type not
found → the part stays on the current engine, the patch is loaded or initialised (Init). So a part saved on a synth that is
not on the card (a factory one, or a file that was removed) plays on another engine (CHIP after a start) with the Init
patch — no crash, but not the sound it had; with the file back it is right again if the project was not saved meanwhile.
CHIP and OXIDE parts with a patch file come back exactly (the type comes from the patch); **without** a patch file the
hardware index (CHIP = 1) means OXIDE here — the hardware behaves the same if some `.psyn` files are removed from its card.
Without a single engine the firmware lists its silent stand-in, NONE.

Type id `0` gives an engine a number by its place among the names, on the hardware too: a new synth `ABC` moves OXIDE from
100 to 101 at the next start, and patches saved with 100 then mean ABC. A synth meant to stay should have an id of its own.

The stock card's demo projects (21, `build/stock-sd`) are of the old format: `project.mt` of 1572 bytes (2324 now),
version 2 patterns — saved before synths existed, they have no synth parts. All of them open and play.

## Building
- `scripts/make_plugin_sdk.sh <dir>` puts the SDK together: `sdk/` (the build tool, its headers, the `psyn.conf` of CHIP,
  OXIDE and the example) and from the patched firmware the SDK headers, engines, examples and effects. The build makes
  `build/<preset>/sdk` with it and builds PolyPI's own plugins there with the same `build_plugin.sh` an author uses
  (`src/plugins/CMakeLists.txt`, target `plugins`), so what the packages carry is what was used.
- **`POLYPI_EXTRA_SYNTHS`** — folders with a `psyn.conf`, such as PolyD (a Model D style monosynth): built along with
  PolyPI's own into `build/<preset>/plugins`, also with the cross toolchain of a Pi preset. Release packages are built
  without it.
  ```bash
  cmake --preset rpi-armhf -DPOLYPI_EXTRA_SYNTHS="/path/to/PolyD;/path/to/Other"
  cmake --build --preset rpi-armhf --target plugins
  ```
- Compiler flags: as the SDK's `Makefile` where they matter for the sound (`-ffast-math`, `PRODUCT_WAVE`), `-O2`, the CPU
  baselines of the presets. `-ffast-math` is not given to the linker: it would switch the program's denormals off.

## Checks
```bash
ctest --preset host -R plugin_file      # the format, damage, modules, the copies on the card
ctest --preset host -R synth_files      # with the firmware: files that come, change, break and go; a project without its synth
scripts/plugins_check.sh [--projects build/stock-sd]
```
- `polypi_synth_files_test`: a card with only unusable files (another platform and interface version, half a file, zeroes at
  the end, a `.psyn`, noise, a module that is none) → no engine, one log line each; then SINE (`simple_sine.c`) is copied to
  it, played, replaced while it plays, damaged, removed; a module as an older SDK would have built it plays (`tests/plugins/older_synth.c`); a project saved with it opens after a restart without it.
- `polypi_plugins_test <card> <out>`: the engine list = {CHIP 8, OXIDE 100} and those of `POLYPI_EXTRA_SYNTHS`; notes on each
  and on OXIDE with a WAV in a slot through the sequencer into the WAV "card" — not silent, not a single full-scale sample; a
  project with synth parts rewritten to ACD (type id 1) opens and plays; every effect loads as in "Load Effect..." and is
  run over a test sample with default parameters (if they are neutral — as with Transient Shaper — a second pass at 75 % of
  their range). Each result's WAV goes to `<out>/fx-*.wav`, the synths' to `<out>/CHIP.wav` etc.
- `plugins_check.sh` runs it, builds SINE with the SDK, copies it to the card of a running `polypi` and has it read the card
  again. `--projects <card>`: every project of the card's `Projects` folder opens and plays; a table of the synth parts that
  have notes, with the engine in `project.mt` and the one the part plays on now.
