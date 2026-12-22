# How PolyPI works

PolyPI runs the Polyend Tracker CE firmware (Tracker+) as an ordinary program. The firmware is barely changed: it gets
a platform in place of the hardware, and what chips did on the device is done in software.

```text
      Polyend firmware (tracker_core)                          PolyPI
 ┌────────────────────────────────────────┐   ┌──────────────────────────────────────┐
 │ UI, sequencer, audio engine, synths    │──▶│ platform/  Platform.h, no SDL        │
 │ Platform.h  DisplayDriver.h  Tracker.h │   │ storage/ audio/ midi/ input/ ...     │──▶ files, ALSA seq
 └────────────────────────────────────────┘   │ ft81x/     FT812 screen chip         │
                     ▲                        │ frontend/  SDL3: screen, sound, keys │──▶ KMSDRM, Wayland/X11, Cocoa; ALSA, PipeWire, CoreAudio
   patches/, compat/ │                        │ app/       main()                    │
                     │                        └──────────────────────────────────────┘
            external/tracker-ce (git submodule, read-only)
```

## The firmware: what matters
- **Version:** the submodule is pinned to the upstream release `v1.1.1` (`767e39f`); `src/core/CMakeLists.txt` reads
  the firmware's version from its `version.mk` (`PLUS_VER_*`). Moving to a newer release: `docs/development.md`.
- **The hardware boundary** is `core/include/Platform.h` (Platform, SwitchGroup, Encoder, Timer, FileSystem, Midi…) and
  `core/include/DisplayDriver.h`. The upstream reference implementation is `platforms/imx/source/*Impl.cpp`, the entry
  point `platforms/imx/source/PlatformTrackerIMX.cpp`.
- **Audio:** on the device `Tracker::updateAudioBuffers(left, right, 128)` is called from the I2S interrupt, in blocks of
  128 int16 samples. The graph is a fork of Teensy Audio (`core/libs/Audio`). The Tracker+ (`PLATFORM_IMX`) runs at exactly
  44100 Hz (44117.6 Hz is the first model, MK66, only), so tempo and pitch match the hardware with no correction.
- **Screen:** an FT812 chip, 800×480. The UI (`core/libs/NewDisplay`, `core/libs/FT812`) writes display lists and
  coprocessor commands — `src/ft81x` executes them.
- **Plugins:** on the device synths (`.psyn`) and Sample Editor effects (`.ptfx`) are files with Cortex-M7 machine code on
  the card. PolyPI loads files too, but native ones built from the same SDK sources (`src/plugins`, `sdk/`) — see `plugins.md`.
- **License:** MIT plus a ban on commercial hardware clones (`external/tracker-ce/LICENSE`, part 2). A personal, free port is fine.

## Building the firmware (`src/core`)
- At configure time CMake copies `external/tracker-ce` to `build/<preset>/tracker-src` and applies `patches/*.patch`
  (`scripts/prepare_tracker.sh`; only changed files are touched, so incremental builds stay incremental). `tracker_core`
  is built from that copy.
- Defines: `PLATFORM_RPI` + `PLATFORM_IMX` (in the core this means "the Tracker+ product") + `FEATURE_SYNTH`. No Teensy
  defines. C++20 (gnu++20), `-fno-exceptions -fno-rtti`, as in `core/makefile`.
- The core and `synth/` compile with different include paths (each has its own `config/config.h`). `src/core/compat` comes
  first for the core only; `compat/config.h` wraps the original with `#include_next`. A header can be shadowed through the
  include path only if nobody includes it with quotes from its own directory; otherwise take its include guard in
  `compat/polypi_prefix.h` (which is `-include`d into every translation unit), as done for `dspinst.h`.
- Besides `Platform.h` the platform must provide the free functions `enableAudioInterrupt/disableAudioInterrupt`,
  `isAudioOutMuted/muteAudioOutByKey/unmuteAudioOutByKey` and `sin_q15()` (`src/core/support`).
- **64 bits:** the file structures (`strInstrumentFile` 392 bytes, `strProjectFile` 2324, `strPattern` 16432,
  `strMtConfig` 252…) match the hardware, so projects move freely between the Pi, the Mac and a Tracker. Their only pointer
  (`strInstrument::sample.address`) is stored as `SamplePtr32` on 64 bits. Check:
  `python3 -I scripts/layout_audit.py --check strInstrumentFile,strProjectFile,…` (reference: armv7 + `-fshort-enums`,
  the arm-none-eabi ABI; it compares host, armhf, arm64, x86_64 and i686, whichever are configured).
- **32-bit x86 (i686)** aligns `long long` and `double` inside structures to 4 bytes (ARM: 8). None of the file
  structures has such a field at an offset where it matters: they are identical to the reference there; only runtime
  state differs (`InternalTickClock`, `ExportQueues`).

### Changing the Polyend sources
In order of preference:
1. Without a change: a shim header in `src/core/compat/`, a define in the compiler flags, a wrapper in `src/`.
2. If there is no other way — a patch in `patches/`: small, under `#ifdef PLATFORM_RPI`, **keeping the file's line endings**
   (some upstream files use CRLF; reformatting makes a patch of thousands of lines). Edit `build/<preset>/tracker-src/`,
   then `diff -u` against `external/tracker-ce/` → a new `patches/NNNN-*.patch`.

| Patch | What it changes |
|---|---|
| 0001 hosted-memory-sections | sample/delay/reverb buffers in ordinary memory instead of the microcontroller's SDRAM sections |
| 0002 64bit-sample-address | `strInstrument::sample.address` → `SamplePtr32` (4 bytes): instrument files as on the hardware |
| 0003 64bit-pointer-arithmetic | `(uint32_t)ptr − base` → `uintptr_t` (config, audio engine, old-project recovery) |
| 0004 64bit-static-asserts | table sizes for 64-bit pointers (sample browser, synth arena) |
| 0005 hosted-os-runtime | no `mallinfo` / "allocate all memory" in the profiler, `memcpy` from `<string.h>`, `Clip16` without `ssat` |
| 0006 clang-libcxx-compat | small clang/libc++ fixes (constants in `case`, `strchr`, `__fp16`, `enum_util.h`) |
| 0007 synth-plugin-files | PsynLoader takes its engines from the plugin files on the card (`src/plugins/SynthPlugins`) instead of `.psyn`; the SDK's C++ bridge without its bare-metal runtime |
| 0008 effect-plugin-files | "Load Effect..." and PtfxLoader take the effects from plugin files (`src/plugins/EffectPlugins`) instead of `.ptfx` |
| 0009 sample-editor-without-effect | the Sample Editor's `update()` skips its effect while there is none yet: opened for the first time behind the "stop the pattern?" / "sample too long" pop-up it read through a null pointer (SIGSEGV; the hardware has memory at address 0) |
| 0010 text-box-without-text | a text box built with no text yet takes its length as 0 instead of `strlen(nullptr)`: Config's hint box is created empty and refreshed hidden when an item has no hint, so Config crashed as soon as it opened (SIGSEGV; the same address-0 read as 0009) |

## The platform (`src/platform` and neighbours, no SDL)
- **Start-up** in the order of `PlatformTrackerIMX.cpp`: `getStartDisplayFunc()(platform)` → `platform.init()` →
  `Tracker::init()` → audio thread → the `update()` loop. `PlatformImpl` is static: the core keeps pointers to it to the end.
- **Threads.** Everything that was an interrupt on the hardware (audio, the MIDI clock timer) calls the core under
  `polypi::globalInterruptLock()` — a recursive mutex (`compat/polypi_irq.h`, with priority inheritance on Linux).
  `DISABLE/ENABLE_GLOBAL_INTERRUPTS`, `AudioNoInterrupts` and `AUDIO_CS_*` all become this lock; an unpaired `ENABLE` is
  ignored. **Only the main thread and the audio render thread call the firmware.**
- `setPowerMode(false)` / `resetMCU()` / `runBootloader()` never return: `_Exit` with code 0 / 3 / 4.
- **PolyPI settings** — `polypi.ini` (`config/PortConfig`): `--config` → `/boot/firmware/` → `~/.config/polypi/` → `/etc/`.
  The command line overrides the file. New settings go there and into `packaging/polypi.ini.example`. Changes at run
  time — `PortConfig::set()`: saved at once, comments and unknown keys are kept.
- **Firmware settings** (`strMtConfig`) — `~/.polypi/config.bin` (`[system] state_dir`), byte for byte as on the device.
  File CRCs are standard CRC-32 (as on the MK66; the i.MX writes 0, the core accepts both).

## The "SD card" (`src/storage`)
- The card is a directory: `--sd` → `[storage] root` → `~/PolyPI` (created; if that is the PolyPI checkout —
  `~/PolyPI-SD`). Fill it with the system files: `scripts/fill_sd.sh [dir]`.
- FatFS semantics: paths from the card's root, case-insensitive names (on ext4 too), hidden = a leading dot or the
  `mkdir(1,…)` attribute, FF_FS_LOCK locking, a pool of 24 handles. PolyPI code reaches card files only through
  `FileSystem`, never POSIX directly.
- **Directory order.** FAT lists a directory in its own order (creation order, freed entries reused); here a listing
  is sorted by name, case-insensitive. The firmware never lets that order pick a slot or a sample: the Sample Loader
  (`FileBrowser`, also the project and `.mod` browsers) sorts what it shows with `strcasecmp` and imports the selection
  in that order ("s10" before "s2", as on the device), the synth and firmware lists sort with `compareStrings` (natural
  order), a project's
  instruments are bound by the number in their name (`N name.pti` or `NN name.pti`; the old layout:
  `instrument_NN.mti` + `samples/instrNN.wav`), workspace files by index, `.mod`/`.it` samples by their index in the
  file. Only corner cases can differ from a Tracker: two `.pti` files with the same slot number in one project (the
  device loads the one first in FAT order, here the first by name) and a folder longer than a browser's list (256
  entries: the device keeps the first ones in FAT order, here by name). `polypi_sample_order_test` checks it end to end,
  `scripts/fat_card_check.sh` on a real FAT file system (a disk image macOS mounts; also in `ctest` on the Mac).
- **A FAT/exFAT card on the Mac.** macOS gives every file a program creates the `com.apple.provenance` attribute and
  keeps it in a `._name` file next to it, which goes away with `name`. Listings show these files as hidden (a leading
  dot), and removing a folder (`removeDirWithFiles`, `removeOnlyDirFiles`) skips entries that vanished meanwhile.
  It used to stop there: the Workspace stayed half cleared when a project was opened, and a project of the old layout
  (`instrument_NN.mti`) got the `instrument_NN.pti` of the projects opened before in its slots.
- `enableFastSeek`/`readSectorsAsync` (sample streaming): a virtual volume, one fragment per file; the core computes the LBAs.
- Switching cards at run time — `fileSystemImpl().setRoot(path)` (main thread; a bad path → `false`, the old one stays).
  `update()` checks every 500 ms whether the directory vanished or came back and calls the core's mount callback, as on
  the hardware.

## Screen (`src/ft81x`, `src/frontend/SdlVideo`)
- `ft81x::Emulator` + `DisplayDriverFt81x` (details: `src/ft81x/README.md`). Swap and coprocessor are synchronous: a
  frame is rendered at `swapDisplayList()`, `frameNumber()` grows with each frame. The buffer is RGBA32; alpha is ignored
  when shown. Bitmap handle state lives across frames (the UI binds its fonts in a frame of their own, `cDisplay::bindFonts`).
- On the Pi 2 the emulator is bound by memory bandwidth (one pass over a frame ≈ 1.5 ms): do not add full passes.
- The video driver: KMSDRM on the console, a window on a desktop. SDL 3.4 itself would take X11 (XWayland) over Wayland
  unless the compositor has `wp_fifo_v1`, so in a Wayland session PolyPI asks for `wayland,x11` (`[video] driver` empty);
  app id `polypi` (Wayland `app_id`, X11 `WM_CLASS`) matches `polypi.desktop`. A desktop session (`desktopSession()`
  in `Options`) also switches the sound to `[audio] desktop_device` — the sound server, not a card.
- `SdlVideo`: an 800×480 texture → `SDL_SetRenderLogicalPresentation` (`[video] fit = letterbox|integer|stretch`,
  `filter = pixelart|nearest|linear`). The free areas around the frame — `video.layout()` (`FrameLayout`) — hold the
  overlays. Output size only from `SDL_GetRenderOutputSize`; `RenderReadPixels` only with presentation off.
- Main thread: events → `update()` → `present()` (only on a new frame — the firmware swaps only when something changed).
- `--display sdl` (default) / `ft81x` (no window, for `--dump-frame`) / `null`.

## Input (`src/input`, `src/frontend/SdlInput`)
- The core's input callbacks (`onButtonPush/Release/Hold`, `onPadPush/Release/Hold`, `onPotChange`) are registered by
  `PlatformImpl::init()`; Hold and the encoder window tick in `PlatformImpl::update()`, like `hardware.cpp` on the i.MX.
- `SwitchGroupImpl` mirrors the `Keys` driver: Hold repeats with acceleration; in the Press callback the button is not
  down yet, in Release it is still down. Encoder: clicks within 100 ms → the i.MX acceleration table.
- Keys are scancodes (`SDL_Scancode`), named in `Keymap.cpp`. Shift is a tracker button, never a chord modifier. A key
  releases what it pressed even after a layer change. New action: `buildActions()` + `kDefaults` + `keyboard.md`.
- Ctrl/Alt/Cmd for chords: the modifier key's own event or the modifiers the system reports with the key
  (`KeyboardInput::keyEvent(..., systemMods)`: SDL's `mod`, on macOS also the Cocoa event's own flags via
  `KeyEventFlags`), so a chord survives a lost modifier event. Key scripts skip the OS: `flagtap` stands in for that.
- The firmware's on-screen keyboard matches the QWERTY pad grid: names are typed in the PADS layer.

## The PolyPI menu (`src/frontend/menu`)
- F12 → `menu::Menu` (owned by `SdlInput`). While it is open every key except quit goes to it; opening it calls
  `KeyboardInput::releaseAll`. Palette: `menu::Painter::k*`, also used by F1 and the pad grid — no colours of your own.
- **A page:** `class XPage : public menu::Page`; in `build(Menu&)` — `heading/info/toggle/choice/multiChoice/number/text/action`
  (+ `.withHelp/.withNote/.withEnabled`); setters apply and save at once (`PortConfig::set`). Live content —
  `update(Menu&, nowMs)` → `invalidate()` → `build()` again (the cursor stays). Own keys — `handleKey()`. Dialogs:
  `confirm/message/editText/pickOne/pickMany`, `setStatus(text, error)`. Services come through `PortMenuContext`
  (`PortMenuPages.h`); registration — `addPage()` in `addStandardPages`.
- Text input — `SDL_EVENT_TEXT_INPUT` (in `.keys` scripts the `type` command). SDL's debug font is ASCII only.

## The program (`src/app`)
`main.cpp` — start-up and the main loop; `Options` — command line + `polypi.ini` → `Settings`; `Startup` — MIDI and the
screen dump; `AudioOutput` — where the sound goes (SDL, WAV, null); `LoopStats` — the loop report every 10 s.
In `src/frontend`, input (`SdlInput.cpp`) and what it draws (`SdlInputOverlay.cpp`) are separate; the menu is
`PortMenu.cpp` (pages, cursor, drawing), `PortMenuWidgets.cpp` (page rows), `PortMenuDialogs.cpp` (dialogs).

## Subsystems
- Sound — `audio.md`. MIDI — `midi.md`. Synths and effects — `plugins.md`. Keyboard (for players) — `keyboard.md`.
- Raspberry Pi: install, service, performance — `raspberry-pi.md`. Development and checks — `development.md`.
