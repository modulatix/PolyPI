# Synths and Sample Editor effects on a Pi

On the hardware the firmware loads Cortex-M7 machine code from the SD card:
- synths — `/System/Synths/<CODE>.psyn` (`synth/source/synths/PsynLoader`: copies the image into SDRAM, relocates it, jumps
  to the Thumb entry point `psyn_plugin_entry`);
- Sample Editor effects — `.ptfx` from `/System/Effects` ("Load Effect...", `core/effector/ptfx_loader`: the code goes into
  a buffer, `plugin_init/plugin_set_param/plugin_process_block` are called at offsets from the header).

A Pi cannot run that code, so everything that has sources is compiled into the program and the firmware's loaders are
redirected to it. The rest of the firmware's behaviour (metadata, voice sleep, sample slots, randomisation, the effects'
parameter UI, the file browser) is untouched.

## What is available

| | Available | Unavailable (Cortex-M binary only) |
|---|---|---|
| Synths | **CHIP** (Chiptune, type id 8), **OXIDE** (Oxide, id 100 — dynamic, as on the hardware) — `synth-plugin-sdk/engines/*.cpp`; external engines on request (`POLYPI_EXTRA_SYNTHS`, below) | ACD, DIRT, FAT, PERC, PHZ, VAP, WTFM (`synth/prebuilt/*.psyn`) |
| Sample Editor effects | all 11 of `editor-fx-sdk/effects/*.c`: Add Silence, Analog Kick Gen, Chiptune Voice Gen, Convolution Reverb, Sample Cross-Mod, Haas Effect, Multi-Mode Filter, Speech Gen, Stereo Delay, Stereo to Mono, Transient Shaper | third-party `.ptfx` (ARM code without sources) — the browser lists them as usual, loading says "Cannot load effect" |
| Built-in Sample Editor effects (17, `core/effector/mtEffect*.cpp`) | all — ordinary core code | — |

The engine list in the UI (choosing a synth in the Instrument Editor) is exactly CHIP and OXIDE: the factory ones are not there.

## Synths: how it works

- `src/native/NativeSynths.cpp` — the registry: `{code, name, type id, voices, channels, flags, entry}` for CHIP and OXIDE
  (the values are the `psyn_builder.py` arguments from `synth-plugin-sdk/Makefile`, so type ids and projects match the
  hardware).
- Patch 0007, `core/synth/Synth.cpp`: instead of the card folder `/System/Synths` the loader gets a virtual file system
  (`makeNativeSynthsFileSystem`) with "stubs" `CHIP.psyn` / `OXIDE.psyn` (a real 128-byte `PsynHeader` + 8 bytes of empty
  "code", no relocations). `.psyn` files on the user's card are ignored entirely.
- Patch 0007, `PsynLoader.cpp`: instead of jumping into the loaded image — `polypi::nativePsynEntry(code_name)`; the
  Cortex-M7 cache maintenance (writes to SCB registers) is skipped under `PLATFORM_RPI`.
- The engines compile into `tracker_core` with the include paths and flags of `synth/` (`-ffast-math`) plus, as in the SDK
  Makefile, `PRODUCT_WAVE` (selects the `CustomSynthVoice` variant with the 2-argument render; it affects only that template
  and `FEATURE_SEQUENCER` in `PatchImpl`, which the engines do not include). Each engine's `psyn_plugin_entry` is renamed by
  a define to `polypi_psyn_entry_<name>`.
- Patch 0007, `synth-plugin-sdk/include/psyn/psyn_cpp_bridge.h`: under `PLATFORM_RPI` the bridge's bare-metal runtime is off
  (its own `operator new/delete`, `malloc` wrappers into the plugin arena, newlib stubs, a copy of `Musicology`) — natively it
  would replace the allocator of the whole program. The engines allocate from the ordinary heap; the `PsynLoader` arena
  (1.9 MB) stays for the slots' WAV samples (`load_wav_file`).
- Patch 0007, `util/3rdparty/enum_util.h`: clang spells an enumerator from an anonymous namespace as
  `ns::(anonymous namespace)::E::k`, and the "name without `(`" check took it as invalid → `EnumMax` = −128 → engine
  parameter arrays of negative length. Under `PLATFORM_RPI` only a value that starts with `(` is invalid.
- A new engine: its source in `POLYPI_PSYN_ENGINES` (`src/native/CMakeLists.txt`) + a line in `kEngines` (`NativeSynths.cpp`).

### External engines (`POLYPI_EXTRA_SYNTHS`)
Engines that live in projects of their own (and also build a `.psyn` for the hardware), such as
PolyD (a Model D style monosynth), are linked in without changing PolyPI's sources:
```bash
cmake --preset host -DPOLYPI_EXTRA_SYNTHS="/path/to/PolyD;/path/to/Other"
```
- Each folder has a `psyn.conf`: `KEY = value` lines with the `psyn_builder.py` arguments in capitals
  (`CODE_NAME`, `DISPLAY_NAME`, `PATCH_FOLDER`, `TYPE_ID_WAVE`, `TYPE_ID_PLAY_TRACKER`, `DEFAULT_VOICES`,
  `MAX_VOICES`, `OUTPUT_CHANNELS`, `HAS_SAMPLE_SLOTS`, `SUPPORTS_IDLE_SLEEP`, `HAS_VOICE_TICK_IDLE`,
  `HAS_RANDOMIZE_PATCH`), `SOURCES` and `INCLUDES` (paths relative to the folder, space-separated). The
  same file can drive the project's own Makefile, so the stub header here and the real `.psyn` header agree.
- CMake compiles the sources like the SDK engines (same includes plus the engine's `INCLUDES`, `PRODUCT_WAVE`, `-ffast-math`,
  `psyn_plugin_entry` renamed to `polypi_psyn_entry_<code in lower case>`) and generates
  `native_synths/native_synths_extra.inc`, which `NativeSynths.cpp` expands into `kEngines`. A code name
  that is already linked is a configure error.
- The stub folder lists all engines sorted by file name, as PsynLoader's scan of a card does; dynamic
  type ids (`0`) are then given in that order (POLYD after OXIDE: 101).
- `polypi_plugins_test` expects exactly the linked engines (`polypi::nativeSynthCodeNames()`) and plays
  the test line on each external one too.
- Release packages are built without external engines.

### Projects with unavailable synths
In a project a synth part stores `synthType` — an **index** into the device's alphabetical engine list (on the Tracker+
factory card — ACD, CHIP, DIRT, FAT, OXIDE, PERC, VAP, WTFM) — while the part's patch (`<project>/<n>.patch`, protobuf)
holds the real type id. When loading, the firmware: index outside the list → default part settings; the patch's type not
found → the part stays on the current engine, the patch is loaded or initialised (Init). Result on the Pi: a part saved on
ACD/FAT/… plays on CHIP (first engine alphabetically) with the Init patch — no crash, but it does not sound as intended.
CHIP and OXIDE parts with a patch file come back exactly (the type comes from the patch); **without** a patch file the
hardware index (CHIP = 1) means OXIDE here — the hardware behaves the same if some `.psyn` files are removed from its card.

The stock card's demo projects (21, `build/stock-sd`) are of the old format: `project.mt` of 1572 bytes (2324 now),
version 2 patterns — saved before synths existed, they have no synth parts. All of them open and play. The case "a part on
a factory engine" is checked with the test's own project: saved with CHIP, then the type id in its patch files is replaced
by 1 (ACD) — it opens, the part becomes CHIP/Init, it plays.

## Effects: how it works

- Each `editor-fx-sdk/effects/<id>.c` is wrapped (`src/native/effect_wrapper.c.in`, generated by CMake): its four exported
  symbols get the prefix `polypi_fx_<id>_`; name/author/flags/scratch come from its `// PTFX_*` comments. A new effect is
  just a new `.c` in that folder (glob).
- `src/native/NativeEffects.cpp`: for each effect a code-less `.ptfx` is built — a 472-byte `PtfxHeader` and the parameter
  string table (lists, default text), byte for byte in the layout of `ptfx_builder.py` (checked by
  `scripts/ptfx_stub_check.py` with the same source parser Polyend uses).
- `src/native/NativePlugins.cpp`: whenever the card is mounted (start, a folder change from the menu, re-insertion) these
  files are written to `<card>/System/Effects/<id>.ptfx` (only if missing or different; the hook
  `FileSystemImpl::setMountedHook` from `PlatformImpl::init`). "Load Effect..." sees them as ordinary plugins.
- Patch 0008, `ptfx_loader.cpp`: `loadPlugin` reads the header and the "code" (= the string table; the UI takes list labels
  from it) as usual, then, instead of addresses in the buffer, returns the effect's functions with the same `display_name`
  (`polypi::resolveNativePtfx`). An unknown `.ptfx` → `false`. The cache/MPU register writes (`syncInstructionCache`,
  `cleanInvalidateDCache` — a segfault on a Pi) are off under `PLATFORM_RPI`.
- Why not `.so` + `dlopen`: a static build is simpler (no install paths, versions or `-fPIC`), and the effects have only four
  symbols each; the name clash is solved with defines.

## Checks
```bash
cmake --build --preset host --target polypi_plugins_test
scripts/plugins_check.sh [--projects build/stock-sd]
```
- `polypi_plugins_test <card> <out>`: the engine list = {CHIP 8, OXIDE 100}; notes on CHIP, OXIDE (built-in pad) and OXIDE
  with a WAV in a slot through the sequencer into the WAV "card" (`AudioRenderer` + `WavDevice`) — not silent, not a single
  full-scale sample; a project with synth parts rewritten to ACD (type id 1 in the patch files) opens and plays; every
  `.ptfx` in `/System/Effects` loads as in "Load Effect...", with default parameters (file ones — a generated WAV, text ones —
  the default text), processed by the Sample Editor engine (`mtEffect::processSelection`) — there is a result, it is not
  silent and differs from the input (if the defaults are neutral — as with Transient Shaper — a second pass with parameters
  at 75 % of their range). Each result's WAV goes to `<out>/fx-*.wav`, the synths' to `<out>/CHIP.wav` etc.
- `--projects <card>`: every project of the card's `Projects` folder opens and plays; a table of the synth parts that have
  notes, with the engine in `project.mt` and the one the part plays on now.
