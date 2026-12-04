# ft81x — a software FT812 chip for PolyPI

The library draws what the tracker's UI sends to its FT812 graphics chip into an 800×480 RGBA buffer. It depends on
neither the tracker core nor SDL: from `external/tracker-ce` it takes only the header `core/include/DisplayDriver.h`.

## Why our own
There is no open FT8xx emulator under an MIT-compatible license. BridgeTek's emulator (`ft8xxemu`, AN_281) ships only as
Windows binaries under an "FTDI products only" license. The other projects found (Riedel EmbeddedVideoEngine, Bridgetek
EVE-MCU-Dev, Zephyr ft8xx) are drivers, not emulators.

## What it is: an imitation, not an emulation
The goal is to show the UI, not to reproduce the chip cycle by cycle. The UI builds its display lists itself
(`core/libs/FT812/DisplayList.cpp`) and writes them into RAM_DL, so exactly what it sends is implemented:

- **Display list:** every primitive (`BITMAPS/POINTS/LINES/LINE_STRIP/EDGE_STRIP_*/RECTS`), `VERTEX2F/2II`,
  `VERTEX_FORMAT/TRANSLATE`, colour, alpha, `BLEND_FUNC`, `COLOR_MASK`, `ALPHA_FUNC`, scissor, stencil,
  `SAVE/RESTORE_CONTEXT`, `CALL/JUMP/RETURN/MACRO`, `BITMAP_*` including `_H` and `BITMAP_TRANSFORM` (nearest/bilinear,
  border/repeat), the formats ARGB1555, L1/L2/L4/L8, RGB332, ARGB2, ARGB4, RGB565, PALETTED565/4444/8.
  `TAG` is accepted and ignored: there is no touch.
- **Coprocessor:** `DLSTART/SWAP`, `TEXT`, `NUMBER`, `GRADIENT`, `SETFONT/SETFONT2/ROMFONT`, `SETBITMAP`, `SETBASE`,
  `MEMCPY/MEMSET/MEMZERO/MEMWRITE/MEMCRC/REGREAD`, `APPEND`, `GETPTR/GETPROPS`, `LOADIMAGE` (JPEG/PNG, the data arrives in
  pieces through the FIFO), `INFLATE`, `SNAPSHOT/SNAPSHOT2`, the matrix (`LOADIDENTITY/TRANSLATE/SCALE/ROTATE/SETMATRIX/GETMATRIX`),
  `SETROTATE`. Widgets (buttons, gauges, sliders…), video and touch are parsed and skipped (the `skippedCommands` counter).
  `TEXT/NUMBER/GRADIENT` expand into the same words as the firmware's `DisplayList.cpp` (a test checks this).
- **ROM:** fonts 16–34 are a replacement generated from the public-domain VGA 8×8 font with the sizes of the real ROM fonts,
  the metrics table at `0x2FFFFC`, the ramp for `CMD_GRADIENT` at `0x200065`. The UI itself draws almost everything with its
  own fonts (Roboto Mono in RAM_G); ROM fonts 27/28/29 appear only on service screens.

### Rasterisation rules chosen
There was no way to check them against the hardware, so they follow how the UI uses the chip:
- pixel centres are at integer coordinates;
- `LINE_WIDTH`/`POINT_SIZE` are a radius (as in the FT81x documentation). A line is a capsule, a point a circle. RECTS is the
  rectangle between the vertices, grown by the radius, with rounded corners. Pixel coverage is `clamp(r + 0.5 − d)`;
- a radius below 0.5 px counts as 0.5 px. So `LINE_WIDTH(8)` gives exactly the vertices' pixels, and the `LINE_WIDTH(1)`
  separators of `cArrangement` show as 1 px lines;
- the texture is what `BITMAP_LAYOUT` describes (stride and height); `BITMAP_SIZE` is only the drawn rectangle;
  BORDER/REPEAT are computed against the texture.

## Use
```cpp
ft81x::Emulator chip;
chip.setRenderThreads(4);             // on a Pi: a frame is drawn in bands by 4 threads
DisplayDriverFt81x driver(chip);      // given to the core as its DisplayDriver*
...
if (chip.frameNumber() != lastFrame) {   // the frame changes only on a swap
    lastFrame = chip.frameNumber();
    SDL_UpdateTexture(tex, nullptr, chip.framebuffer(), 800 * 4);  // SDL_PIXELFORMAT_RGBA32
}
// chip.brightness() 0..128 and chip.rotation() — what the firmware set.
```
A swap happens at once when `REG_DLSWAP` is written, the new list is rendered right away, and `isDisplayListSwapPending()`
always returns false. The coprocessor runs synchronously when `REG_CMD_WRITE` is written. The buffer's alpha channel is the
chip's internal one — ignore it when showing the frame. The class is not thread-safe: make every call from one thread.

## Build, tests, benchmark
The library and its tests are part of the main build (`src/ft81x`, tests in `tests/ft81x`):
```bash
cmake --preset host && cmake --build --preset host
build/host/bin/ft81x_tests build/host/ft81x-output   # PNGs + checks, non-zero exit code on failure (also run by ctest)
build/host/bin/ft81x_bench 300 4                     # iterations, threads
```
For the Pi: the `rpi-armhf` / `rpi-arm64` presets build `ft81x_bench` too (`scripts/deploy_pi.sh --tests` copies it).
The tests build their scenes with the firmware's real code (`DisplayList.cpp`, fonts, logo, icons from
`external/tracker-ce/core/libs`) and load them through `DisplayDriverFt81x` the way `cDisplay` does. Reference pictures are
in `tests/ft81x/reference/`.

Measured on a Mac (Apple Silicon), Release, ms per 800×480 frame:

| Scene | Words | 1 thread | 4 threads |
|---|---:|---:|---:|
| pattern screen (8 tracks × 15 rows of text) | 2001 | 0.42 | 0.31 |
| texts (every UI font + ROM) | 425 | 0.13 | 0.08 |
| start screen | 15 | 0.16 | 0.10 |
| blending/stencil/gradients (stress) | 136 | 1.22 | 0.71 |
| every bitmap format, scaling, rotation (stress) | 322 | 1.45 | 0.74 |

On a Pi 2 a typical UI frame takes 11–12 ms on 4 threads — see `docs/raspberry-pi.md`.

## Third-party code (`third_party/`)
- `stb_image.h` 2.30 (public domain / MIT) — a copy from the SDL 3.4.22 tree. SDL's changes (`#if 0 /* SDL change */`,
  `/* not used in SDL */`) are switched back; the remaining SDL calls are replaced by macros in `src/ImageDecode.cpp`.
- `font8x8.h` — the 8×8 font from SDL (`SDL_render_debug_font.h`, zlib; the glyphs themselves are public domain, IBM VGA).
