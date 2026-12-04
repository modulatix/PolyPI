# MIDI in PolyPI

The tracker drives USB MIDI devices plugged into the Pi (synths, drum machines, controllers) and takes notes and clock
from them. Any number of devices; the routes are set in the PolyPI menu (F12 → MIDI, see `docs/keyboard.md` → "The MIDI
page") and kept in the `[midi]` section of `polypi.ini`. The firmware core is unchanged.

## How it works

```
 firmware (unchanged)                             PolyPI (src/midi)                              system
 ────────────────────                             ─────────────────                              ──────
 UsbMidi  ("USB")  ──┐ sendNoteOn/CC/clock...  ┌─► MidiRouter ── output thread (RT) ──► Backend ──► ALSA sequencer
 UartMidi ("DIN")  ──┘  (audio thread, timer)  │      Out: port → devices             (MidiAlsa)      client "PolyPI"
                                               │      channels → devices                             ├─ USB MIDI 1
 midiUpdate() ◄── read() ◄── USB/DIN queues ◄──┘      In / clock master ◄── input thread ◄───────────┼─ USB MIDI 2
 (on the audio thread)                                                                                └─ programs
```

- **The firmware's two ports.** The core sees `UsbMidi` and `UartMidi` (USB and the MIDI jack on the hardware) and decides
  itself what goes where and what is received from where (Config → MIDI: Notes/Clock/Transport out and in — USB, DIN,
  both, off). On the Pi both ports are adapters (`MidiPorts.h`) over the router; encoding as on the i.MX (channels 1–16,
  pitch bend −8192…8191).
- **Output.** Each device's `Out` says which tracker ports go to it (USB, DIN, both, none). The channel table narrows it
  down: "channel N → devices" (empty — everyone by `Out`). A tracker MIDI track with MIDI instrument N plays on channel N —
  this is how tracks 9…16 spread over different synths. Clock and start/stop (`F8 FA FB FC`) go to devices with
  `Clock out` regardless of the port; the same pulse sent by the firmware to both ports goes out once.
- **Input.** A device's `In` is off or the tracker port (USB/DIN) its notes, CC and program changes arrive on (the firmware
  then filters them itself: Notes in, CC in, channels). Clock, start/stop/continue and song position come only from the
  master device (`Clock master`); the firmware needs Config → MIDI → Clock in = the same port.
- **Timing.** The audio thread renders ahead by the sound queue (ring + device buffer, ~8–12 ms), and the firmware sends
  notes and clock at render time. The router sends each event when its block is heard (`MidiTime.h`: the block's lead is
  published by `AudioRenderer`); a clock pulse goes out exactly at the time the core scheduled through
  `Timer::scheduleMidiClockUs` (`TimerImpl` stamps the event with the planned time even if the pulse fired early, pre-empted
  by the next block). A separate real-time thread sends (Linux `SCHED_FIFO` 72, Mac — Mach time-constraint).
  `[midi] align_to_audio = off` sends at once.
- **Devices.** The backend lists the ports (hot-plugging — ALSA `PORT_START/EXIT` events). The stable id is
  `client:port@usb-<USB path>`; the settings (`deviceN`) stay while a device is unplugged and come back when it is plugged
  into the same socket, or into another socket by name. A device's number N never changes.
- **Panic** — note off for everything the router believes is sounding, plus Sustain 0 / All Sound Off / All Notes Off on
  all 16 channels of every output. Also done when the program quits.

## Backends (`[midi] backend`)

| Value | What |
|---|---|
| `auto` (default) | `alsa` on Linux, MIDI off elsewhere |
| `alsa` | the ALSA sequencer: client "PolyPI" with a port "PolyPI" (`virtual_port = on` — other programs can connect to it with `aconnect`; it is listed as "PolyPI port (programs)") |
| `virtual` | made-up devices `virtual_devices = "Keyboard, Synth"` — to look at the menu on a Mac |
| `none` | off |

Mac: there is no CoreMIDI backend (the Mac port is not a priority) — `virtual` serves the menu and the automated tests.
Command line: `polypi --midi alsa|virtual|none`.

## Setting up on a Pi

1. The sequencer module usually loads by itself (`snd-seq`, `snd-seq-midi` with `snd-usb-audio`); check — `aconnect -l`
   must list "PolyPI" while the tracker runs.
2. In the tracker, Config → MIDI: Notes out = USB (or DIN), Clock out / Transport out = USB, Notes in = USB, and with an
   external clock Clock in = USB.
3. F12 → MIDI: `Out` for the synths, `Clock out` for clock followers, `In` for the keyboard, the clock master; MIDI track
   channels → the synths you want.

## Checks

```bash
scripts/midi_check.sh                 # polypi_midi_test: router + firmware with two virtual devices
ctest --preset host                   # includes polypi_midi_unit (the router without the firmware)
scripts/keys_scenario.sh              # the MIDI page from the keyboard: [midi] saved, the same after a restart
```
