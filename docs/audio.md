# Sound in PolyPI

How the Polyend Tracker CE firmware gets and gives sound in the port, why the threading is built this way, and how to
check it. Code: `src/audio/AudioRenderer.*` (render thread and ring), `src/audio/QueueTarget.h` (how full the ring is kept), `src/audio/CardClock.h` (when a frame is heard, for MIDI), `src/frontend/SdlAudio.*` (the sound card through
SDL3), `src/audio/AudioFiles.*` (the WAV "card" and file input), `src/platform/Sgtl5000Impl.*` (the codec),
`src/core/support/InterruptLock.cpp` and `src/core/compat/polypi_irq.h` (critical sections); checks —
`tests/unit/AudioTest.cpp`, `scripts/audio_check.sh`.

## Overview

```
 main thread (update)            render thread = "the I2S interrupt"                device thread (SDL/ALSA)
 ────────────────────            ───────────────────────────────────                ────────────────────────
 Tracker::update()      ┌──────► lock(globalInterruptLock)                           SDL_AudioStream callback
 DISABLE_*_INTERRUPTS() │        updateInputAudioBuffers(input, 128)                  AudioRenderer::pull(n):
   = the same lock ─────┘        updateAudioBuffers(L, R, 128)                         takes n frames from the ring,
                                 unlock                                                never blocks,
                                 codec: volume/mute/input monitor (ramped)             never calls the firmware
                                 → lock-free ring (SPSC) ────────────────────────────►
                                 waits until the device takes frames (atomic wait)
```

- The firmware is called **only** from the render thread, always under `polypi::globalInterruptLock()` and always for a
  whole block (input + output), like the interrupt on the device.
- The device callback never waits for the lock and never calls the firmware: a critical section on the main thread only
  delays the render thread, and the ring (the device buffer rounded up to 128, plus one block) absorbs it. With the default
  256-frame buffer the ring holds 384; if the device takes frames in bursts (CoreAudio at 48 kHz: two requests of 256 in a
  row every 10.7 ms), the ring's target grows by itself to burst + block (640 on the Mac, ≈ 14.5 ms + the device buffer).
- The target goes back down when no burst that big came again for 2 s (`QueueTarget`). SDL fills both periods of an empty ALSA
  buffer at the start, and that says nothing about the card: up to 0.2.0 the ring stayed at two periods + block for the whole
  run. Measured on a Pi 2 with a demo song through the 3.5 mm output (buffer 1152): the ring was kept at 2432 frames and 1280 of
  them were never needed (`spare`); now it is 1280, 26 ms less latency, full again before every request and without an underrun in
  2 minutes. At a buffer of 512 it is 640 instead of 1152 (11.6 ms less; computed, not measured through HDMI). It does not go
  below 384 after a burst, so a buffer of 128 keeps the queue it was tested with on the Pi 400.
- After an underrun of the card SDL fills both periods again: the second one finds the ring short and gets up to a period of
  silence (counted in `underruns`), the ring grows at once and goes back after 8 s, then 32 s and so on, four times longer
  each time it proved wrong.
- A card that does not run at 44100 (HDMI on a Pi is often 48 kHz) is resampled by SDL; PolyPI always produces 44100 Hz,
  int16, stereo.
- `--audio` modes: `sdl` (default), `wav` (the file `--audio-file` at the card's pace — the same pipeline, for tests without
  a sound device), `null` (`NullAudio`: real-time rendering, the sound is thrown away — for automated tests), `none` (no
  audio thread). No sound card → a warning and `null`.

## 44117.6 or 44100 Hz

The firmware knows both rates, and for our configuration (`PLATFORM_IMX` = Tracker+) **no correction is needed**:

- Tempo: `TrackerImpl::updateAudioBuffers` advances the sequencer by `128 / kAudioSampleRate`, where under `PLATFORM_IMX`
  `kAudioSampleRate = 44100.0` (the i.MX I2S runs at exactly 44100: PLL4 = 24 MHz·(37 + 15168/24000)/2/4/10/256); 44117.647
  is for the MK66 (the original Tracker) only. We run at 44100 → the tempo is exact. The firmware's MIDI clock is computed
  from `Timer::micros()` (our `steady_clock`) and does not depend on the sample rate.
- Pitch: the note table `AudioPlayMemory::initNotesLookup()` is multiplied by `NOTE_CORRECTION_COEFFICIENT = 44100/44117.647`
  (−0.69 cent), export has no correction. The Tracker+ does the same (it runs at 44100 too), so we sound bit-for-bit like a
  Tracker+. The `AUDIO_SAMPLE_RATE_EXACT = 44117.647` constants in effects/filters give the same ±0.04 % on cut-off
  frequencies — also as on the Tracker+.
- If a card really played at 44117.6 (none does), pitch and tempo would drift by 0.04 % (0.69 cent, 1 s in 42 min) — inaudible.
- The sound card's clock and `steady_clock` differ by tens of ppm — the sequencer does not care (it ticks in blocks); the
  drift only moves the MIDI clock relative to the sound.

## Threading

### How it was on the hardware
One Cortex-M7. The I2S (DMA) interrupt pre-empts `update()` anywhere, runs its block to the end, and only then does the
main loop go on. Shared data is protected by disabling interrupts:

| Macro | Where | On the i.MX | Here |
|---|---|---|---|
| `DISABLE/ENABLE_GLOBAL_INTERRUPTS()` | `core/config/config.h`: `AudioStream` (block pool, `AudioConnection`), `fileManager*`, export | `CPSID/CPSIE i` | `polypiDisable/EnableGlobalInterrupts()` |
| `DISABLE/ENABLE_AUDIO_INTERRUPTS()`, `AudioNoInterrupts()` | `interruptsControl.h`, `Audio.h`: `mtAudioNoteOnHandle`, `play_memory*`, `effect_envelope`, `mtSequencer`, `SdStream`, `Synth`, `fSamplePlay`… | DMA IRQ mask | `disable/enableAudioInterrupt()` (`HardwareGlue.cpp`) |
| `AUDIO_CS_BEGIN/END()` | `synth/config/config.h`: `PatchImpl`, `SamplePool`, `Grid*` | the same | the same |

All three families are **one** recursive lock, `polypi::IrqLock` (pthread, `PTHREAD_MUTEX_RECURSIVE`, plus
`PTHREAD_PRIO_INHERIT` on Linux). The render thread holds it for the whole block, so every firmware critical section is
mutually exclusive with a block — as on the hardware. Per-thread depth counters: an extra `ENABLE` without a `DISABLE` is
ignored (on the MCU `CPSIE` is harmless, while a mutex owned by someone else cannot be unlocked).

### How threads differ from an interrupt, and what was done about it
1. **An unbalanced `ENABLE_GLOBAL_INTERRUPTS()`** — `mtAudioExport::callBackExternalSettings()` does one at the end of every
   export without a pair. That used to be an `unlock` of a mutex not held (UB). Now it is ignored and counted
   (`polypi::unbalancedInterruptEnables()`, logged at debug level).
2. **Export renders the graph on the main thread.** `setExternalSettings()` sets `AudioStream::renderMode = 1` and then spins
   `artificial_isr()` (the same `update_all`) from `update()`. On the MCU the interrupt cannot be in the middle of a block at
   that moment, a thread can: two `update_all` at once would corrupt the graph. The fix needs no core patch: right after
   `renderMode = 1` the firmware calls `muteAudioOutByKey()`, and our implementation makes it a **barrier** (`lock(); unlock();`
   on the same lock) — a running block has finished, and the next one already sees `renderMode` (the mutex orders memory).
3. **Stale buffers.** In `renderMode`, `updateAudioBuffers()` returns without touching the buffers; the render thread clears
   L/R before every call, otherwise the last block would repeat (on the hardware the output is muted meanwhile, here too —
   `isAudioOutMuted` applies in the output stage).
4. **Long critical sections.** `cFileManager::stopAudioEngine()` holds `AudioNoInterrupts()` for the whole project load
   (across many `update()` iterations, until `startAudioEngine()`): on the hardware the sound stops meanwhile. Here the
   render thread waits for the lock, the device callback plays silence and counts it as "held by firmware", not as an
   underrun (sign: the render thread waits for the lock or waited longer than a block within the last 50 ms). Test: a 100 ms
   critical section → `held 0.09 s, underruns +0`. Stopping: if the main thread itself holds the lock, `stop()` does not
   wait for the render thread (the program leaves through `_Exit` anyway).
5. **Priority inversion.** The render thread is `SCHED_FIFO` (Linux), the main thread is normal. With
   `PTHREAD_PRIO_INHERIT`, while the RT thread waits for a section of the main thread, the main thread runs at the RT
   thread's priority and is not pre-empted by unrelated tasks.
6. **The main thread is not "frozen" during a block.** On the MCU a block is atomic relative to `update()`; with threads, the
   main thread runs at the same time as a block outside critical sections. For data written by one side only (parameters,
   flags, notes from the UI) nothing changes: on the MCU the interrupt also sees any intermediate state of `update()`. The
   one new danger is **both sides doing a read-modify-write of the same word outside sections** (bit fields/masks where the
   main thread sets one bit and the block clears another): on the MCU the main thread's write cannot land inside the
   interrupt's RMW, with threads it can. No such place was found in the code reviewed (`AudioRecordQueue` queues,
   `SdStream`, `requestedPattern`, synth parameters — all under sections or with a single writer), but not all of the
   firmware was reviewed. The interrupt model can be reproduced exactly with `[audio] pin_core = N` (Linux): the main loop
   and the render thread on one core, the render thread `SCHED_FIFO` → it pre-empts the main loop and runs to the end,
   exactly like an IRQ. The price: both share one core (to be measured on a Pi); off by default.
7. **Weak memory ordering (ARM, multi-core).** Queues without sections (`AudioRecordQueue`: `queue[h] = block; head = h;`) are
   correct on the MCU, while on a multi-core ARM the `head` store could in theory become visible before `queue[h]`. The
   window is nanoseconds against milliseconds between write and read; in practice recording matches the input bit for bit
   (tested). Should it ever show up — a small patch with `std::atomic_thread_fence` under `PLATFORM_RPI` in `record_queue.cpp`.
8. **One lock for everything.** The MIDI clock thread (`TimerImpl`) also calls the firmware under this lock, so during
   `AudioNoInterrupts()` (project load) it waits too; on the hardware the timer kept running.

Allocations: the render thread does not allocate; neither does the firmware within a block (the `AudioStream` block pool).
Nothing that blocks and could click: the device callback is only a memcpy from the ring and an `atomic::notify`.

## The codec (SGTL5000) in software

| Firmware call | Here |
|---|---|
| `setMasterVolume(v)` | the chip's curve: register = `map(v, 0.01..1 → 0x7F..0x00)`, gain `12 − 0.5·reg` dB, `v = 0` → silence. The default volume 81 = reg `0x18` = exactly 0 dB → output bit-for-bit as the engine's. Above that up to +12 dB with saturation (like the analogue amplifier on the device). Changes ramp linearly over a block |
| `setHeadphoneMuted`, `mute/unmuteAudioOutByKey` | silence (ramped) |
| `setHeadphoneSource(kAudioInput)` | the input goes to the output (codec monitor; only the factory test uses it) |
| `setLineInLevel(0..15)` | digital input gain of 1.5 dB per step (like the chip's ADC), line input only |
| `setMicGain`, `setInputType` | remembered; the mic preamp (+20…40 dB, for a bare capsule) is not applied — a computer's input has its own, set the level in the OS mixer (`alsamixer`, Sound in macOS) |
| auto volume, bass enhance, EQ, surround, `enableHardwareProcessor` | stubs |

## Settings (`polypi.ini` `[audio]`, the command line overrides)

| Key | Default | Option | What |
|---|---|---|---|
| `driver` | `sdl` | `--audio` | `sdl`, `wav`, `null`, `none` |
| `device` | (default; `hdmi` on a Pi) | `--audio-device` | an index or part of a name from `polypi --list-audio-devices`; on Linux also `hdmi` (the HDMI port with a screen, by the KMS connector's status), `hdmi1`/`hdmi2` (a Pi 4's ports by number), `jack`, `usb`, `card:<id>`, `alsa:<pcm>` (`AlsaCards`: raw `hw:` does not work for the Pi's HDMI) |
| `input_device` | (default) | `--audio-input-device` | the same for the input |
| `desktop_device`, `desktop_input_device` | (default) | `--audio-device`, `--audio-input-device` | used instead of `device` / `input_device` in a Linux desktop session (Wayland or X11): empty = the desktop's sound server (PipeWire, PulseAudio), which holds the cards, so `hdmi:` and `plughw:` would be busy |
| `input` | `on` | `--audio-input`, `--no-audio-input` | capture from the input (Sample Rec, line-in monitor) |
| `buffer` | `256` | `--audio-buffer` | device buffer in frames (32…4096); the Pi's 3.5 mm output gets at least 1152 (below) |
| `rt_priority` | `auto` (70) | — | the render thread's `SCHED_FIFO` priority (Linux), `off` or 1…99 |
| `pin_core` | `-1` | — | Linux: the main loop and the render thread on one core (the interrupt model) |
| `sdl_driver` | — | — | SDL audio driver (`alsa`, `pipewire`, `pulseaudio`…); empty: SDL's choice (the sound server where one runs, else ALSA), but a card by name (`hdmi`, `jack`…) always goes through ALSA |
| — | — | `--audio-file f.wav` | the output of `--audio wav`; with `sdl` — a copy of what went to the card |
| — | — | `--audio-in-file f.wav` | input from a WAV (16-bit, 44.1 kHz, looped) instead of capturing |

Capture on the Mac: on first use macOS asks the terminal for microphone access; without it the input is silent. Capture
is opened before output (a failed capture start on macOS used to leave the already opened output without callbacks). The
input is read with a margin that grows by itself to the capture device's burst size (~512 frames on the Mac); the excess
(the capture clock runs faster than the output's) is dropped, so input latency stays bounded. The `input short blocks`
counter in the log grows only while warming up.

## The log
Every 10 s (and on exit):
```
audio: 6894 blocks, load avg 0.6% max 6.2% (firmware meter avg 0% peak 5%), underruns 0 (+0),
held by firmware 0.00 s (+0.00), max lock wait 0.22 ms, ring 640/640 spare 128, device burst 512 frames
```
- `load` — block time (input + `updateAudioBuffers`) against the 2.9 ms budget, average over 10 s and maximum;
  `firmware meter` — the firmware's own meter (`AUDIO_PERFORMANCE_INFO_ENABLED`, `Profiler`; the same one shows in
  Config → diagnostics).
- `underruns` — how many times the card got no frames (the line turns into a warning when there were new ones in 10 s);
  `held by firmware` — silence while the firmware itself kept the sound off (project load).
- `max lock wait` — the longest wait for a critical section of the main thread.
- `ring` — frames queued now / kept queued, `spare` — the least left after a request of the card since the last line: much more
  than a block means the queue is longer than it has to be, 0 that it ran dry. `device burst` — the most the card asked for in
  one go lately.
- At start: the device, its real rate and buffer, the latency, the render thread's priority.

## Priority on a Raspberry Pi
The render thread asks for `SCHED_FIFO 70`. Without the right it logs a warning and runs at normal priority (clicks are
likely under load). Grant the right (any one of):
- `/etc/security/limits.d/audio.conf`: `@audio - rtprio 95` and the user in the `audio` group (log in again);
- in the systemd unit: `LimitRTPRIO=95` (PolyPI's service does this);
- `sudo setcap cap_sys_nice+ep polypi`.

SDL's device thread gets real-time priority from PolyPI (`raspberry-pi.md`); where rtkit runs (a desktop image, also when
booted to the console) SDL has already marked the thread `SCHED_RESET_ON_FORK` through it, and PolyPI keeps that flag (an
unprivileged process may not clear it: `SCHED_FIFO` was refused with EPERM). With PipeWire or PulseAudio the callback runs
on the sound client's thread, which the server schedules itself: PolyPI leaves it alone. On the Mac the render thread gets the Mach
real-time policy (`THREAD_TIME_CONSTRAINT_POLICY`: 2.9 ms period, up to 1 ms of work — like CoreAudio's I/O threads). With
the user-interactive QoS alone the system sometimes pre-empted it for 4–16 ms in the middle of a block: "load" up to 559 %
and occasional underruns on the demo projects; with the policy the worst block is ≤ 11 % and there are no underruns.

## The Pi's 3.5 mm output
The jack (`bcm2835 Headphones`, driver `snd_bcm2835`) is played by the VideoCore, which takes the sound in steps of 10 ms
(~441 frames; the driver allows no ALSA period shorter than that) and wants more than ~17 ms queued before every step. SDL
always opens an ALSA device with a buffer of two periods, a period being `[audio] buffer`, and writes when a whole period is
free, so only one period is sure to be queued. Up to 0.2.0 a buffer of 512 frames (11.6 ms) therefore starved the card all the
time. Measured on a Pi 2 (kernel 6.18, 2026-12-22) with a small ALSA program that writes silence the way SDL does, on an idle
board, 6–7 s each:

| Buffer (ALSA buffer: twice that) | ALSA underruns | Frames taken a second |
|---|---|---|
| 512 | 14 a second | 38906 (−11.8 %) |
| 576 | 9 a second | 41574 (−5.7 %) |
| 640 | 0 | 42680 (−3.2 %) |
| 704 | 0 | 43558 (−1.2 %) |
| 752 | 0 | 43840 (−0.6 %) |
| 768, 832, 896, 1024 | 0 | 44082–44092 (exact) |

Under PolyPI's load the card also skips a step now and then and takes two at once 15–20 ms later: up to 978 frames, 90–100
times in 5 minutes with three streams open. Streams with different buffers saw it at the same moments, and SDL's thread was on
time, so it comes from the card's side. 896 frames do not always survive that:

| PolyPI playing a demo song | ALSA underruns |
|---|---|
| 512 | 391 in 30 s, the song 15 % slow (37400 frames a second) |
| 896 | 1, 0 and 2 in three runs of 2 minutes |
| 1152 | 0 in 5 minutes, 0 in another 2 |

- PolyPI therefore opens this card with at least **1152 frames** (26 ms, nine blocks of 128): `alsa::minBufferFrames()`,
  whether it is `jack`, `card:Headphones`, a device from SDL's list or ALSA's default device (card 0, where a console without
  an HDMI screen ends up). The log says so, and F12 → Sound shows the buffer in use. A bigger `[audio] buffer` is kept; other
  cards are not touched. The price is latency.
- **No underrun is not enough**: from 640 to 752 ALSA reports nothing, but the card plays gaps and the song runs slow. The rate
  a card really plays at is the difference in `blocks` between two status lines × 128 / the seconds between them.
- PolyPI's `underruns` counter cannot see any of this: it counts the moments the render thread was late, and it never was.
  ALSA's own underruns are the lines `ALSA lib pcm.c … underrun occurred` in the log.
- It is neither PolyPI nor the power supply: `aplay` alone does the same on an idle board (`aplay -D
  plughw:CARD=Headphones,DEV=0 -f S16_LE -r 44100 -c 2 -d 10 --period-size=512 --buffer-size=1024 /dev/zero`: 78 underruns,
  with `--buffer-size=1536` none). The board's undervoltage flag (`vcgencmd get_throttled` = `0x50000`) only says it happened
  since the boot; the kernel logged none during the runs.
- Three or more shorter periods play cleanly on an idle board too (3 × 444 frames), but SDL offers no way to ask for them.

## Checks
```bash
cmake --build --preset host --target polypi polypi_audio_test
scripts/audio_check.sh            # automated: a project with samples for 60 s into the WAV "card", recording, export
scripts/audio_check.sh --live     # plus a minute on the real sound card (a window, Space from a key script)
build/host/bin/polypi_audio_test --analyze some.wav   # look for dropouts in any recording
```
`polypi_audio_test` (`tests/unit/AudioTest.cpp`) generates 4 samples, imports them with the firmware's file manager, writes
a 4-track pattern, saves `/Projects/PolyPI Audio Demo` (you can open it in `polypi` and listen) and plays it. Criteria: 0
underruns, 344.5 blocks/s, the output is not silent and has no dropouts (a loud signal cut into digital silence for ≥ 32
frames; the firmware's own gaps when voices restart — after the decay — do not count, export has them too); a 100 ms
critical section → "held", not an underrun; 2 s recorded from the input (stereo noise from a WAV) through the firmware's
`Recorder` match the input bit for bit on both channels; exporting a pattern while the render thread runs gives a WAV with
sound, while the card gets silence meanwhile.

### The stock card's demo projects
The demo projects of Polyend's factory SD card (the `Tracker_SD_1.7-20231117.zip` archive, not part of
`external/tracker-ce` and not stored in the repository) are the best test with real material:
```bash
unzip -q Tracker_SD_1.7-20231117.zip 'Tracker_SD_1.7/Projects/*' -d build/stock-zip
scripts/fill_sd.sh build/stock-sd && rsync -a build/stock-zip/Tracker_SD_1.7/Projects/ build/stock-sd/Projects/
scripts/audio_check.sh --projects build/stock-sd     # every song for 30 s into the WAV "card", a table
```
Result on the Mac (2026-12-04): all 21 projects open and play, 0 underruns, 0 dropouts, average render load 1–2 %, worst
block 3.7–11 %; loading a project keeps the sound off for 0.5–2 s (as on the device).

The WAV "card" in the tests models a steady device: if its own thread wakes up late, it does not catch up on the missed
buffers in a row but goes on from the current moment — the test measures the render thread, not the test's timer.
