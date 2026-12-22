# MIDI in PolyPI

The tracker drives USB MIDI devices plugged into the Pi or the Mac (synths, drum machines, controllers) and takes notes and clock
from them. Any number of devices; the routes are set in the PolyPI menu (F12 → MIDI, see `docs/keyboard.md` → "The MIDI
page") and kept in the `[midi]` section of `polypi.ini`. The firmware core is unchanged.

## How it works

```
 firmware (unchanged)                             PolyPI (src/midi)                              system
 ────────────────────                             ─────────────────                              ──────
 UsbMidi  ("USB")  ──┐ sendNoteOn/CC/clock...  ┌─► MidiRouter ── output thread (RT) ──► Backend ──► ALSA sequencer / CoreMIDI
 UartMidi ("DIN")  ──┘  (audio thread, timer)  │      Out: port → devices      (MidiAlsa, MidiCoreMidi)  client "PolyPI"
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
- **What the card holds.** The lead is the ring as it is plus what the card still holds. SDL does not tell the latter; on ALSA
  it follows from when SDL asks for more (`src/audio/CardClock.h`): at the earliest the card holds exactly one period then, and
  it plays evenly, so the earliest request of the last 5–10 s gives its place without the jitter of the single ones. Up to
  0.2.0 the lead took the card for empty at every request. Measured on a Pi 2 with a demo song through the 3.5 mm output
  (buffer 1152), the sound by ALSA's own delay, the clock as another program receives it:

  | | before | now |
  |---|---|---|
  | MIDI against the sound, average | 15–18 ms early | 0.2–0.7 ms late |
  | the same, single moments | 6–28 ms early | up to 1 ms late, rarely 2–4 ms early |
  | clock intervals off by (p95 / most) | 7.6 / 13 ms | 0.2 / 3 ms |

  After a start or an underrun of the card it takes a second to settle. Other sound systems (CoreAudio, PipeWire, PulseAudio)
  still count one device buffer, whatever they hold besides.
- **Devices.** The backend lists the ports and reports hot-plugging. The stable id is the name plus where the device is:
  `client:port@usb-<USB path>` (ALSA) or `name@cm-<unique id>` (CoreMIDI, which keeps a device's unique id across
  reconnects). The settings (`deviceN`) stay while a device is unplugged and come back when it returns; in another
  socket it is found by name. A device's number N never changes.
- **Panic** — note off for everything the router believes is sounding, plus Sustain 0 / All Sound Off / All Notes Off on
  all 16 channels of every output. Also done when the program quits.

## Backends (`[midi] backend`)

| Value | What |
|---|---|
| `auto` (default) | `alsa` on Linux, `coremidi` on macOS |
| `alsa` | the ALSA sequencer: client "PolyPI" with a port "PolyPI" (`virtual_port = on` — other programs can connect to it with `aconnect`; it is listed as "PolyPI port (programs)") |
| `coremidi` | CoreMIDI: client "PolyPI"; with `virtual_port = on` a virtual source and destination "PolyPI" that a DAW (Logic, Ableton…) lists as a MIDI device — listed in the menu as "PolyPI port (programs)" |
| `virtual` | made-up devices `virtual_devices = "Keyboard, Synth"` — to look at the menu without hardware |
| `none` | off |

Command line: `polypi --midi alsa|coremidi|virtual|none`.

CoreMIDI details (`src/midi/MidiCoreMidi.cpp`): CoreMIDI's separate sources and destinations are grouped back into
devices by their entity (the in and out of one USB device); other programs' virtual endpoints are paired by name.
Offline endpoints (a device CoreMIDI still remembers but that is unplugged) are not listed. Messages travel as Universal
MIDI Packets (MIDI 1.0 protocol). Hot-plug notifications go to the run loop current when the process created its first
CoreMIDI client, so the backend creates its client on its own thread with a run loop and must be the process's first
client.

## Setting up on a Pi

1. The sequencer module usually loads by itself (`snd-seq`, `snd-seq-midi` with `snd-usb-audio`); check — `aconnect -l`
   must list "PolyPI" while the tracker runs.
2. In the tracker, Config → MIDI: Notes out = USB (or DIN), Clock out / Transport out = USB, Notes in = USB, and with an
   external clock Clock in = USB.
3. F12 → MIDI: `Out` for the synths, `Clock out` for clock followers, `In` for the keyboard, the clock master; MIDI track
   channels → the synths you want.

## Setting up on a Mac

Plug the device in; it shows up in F12 → MIDI (no driver for class-compliant USB MIDI devices). To play the tracker from
a DAW or to record its MIDI, use the "PolyPI" port in the DAW's MIDI settings. The tracker side is the same as on the
Pi: Config → MIDI.

## Checks

```bash
scripts/midi_check.sh                 # polypi_midi_test: router + firmware with two virtual devices
ctest --preset host                   # includes polypi_midi_unit (the router without the firmware) and, on a Mac,
                                      # polypi_coremidi_test (the CoreMIDI backend with made-up CoreMIDI devices)
scripts/keys_scenario.sh              # the MIDI page from the keyboard: [midi] saved, the same after a restart
```
