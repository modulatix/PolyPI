# Playing from the keyboard

The whole tracker is played from the keyboard; no mouse is needed. Keys are bound to **physical positions** (USB HID
scancodes = `SDL_Scancode`), so the pad grid stays a QWERTY grid whatever the system's keyboard layout, Cyrillic
included. Key names below follow the US QWERTY layout.

The layout can be changed in the `[keys]` section of `polypi.ini` (syntax in `packaging/polypi.ini.example`);
`polypi --print-keymap` prints the active layout as a table. **F1** shows an overlay with every key.

## Two layers

| Layer | How to turn it on | What letters and digits do |
|---|---|---|
| **Main** (default) | — | tracker buttons and the encoder (`Q`/`A`) |
| **PADS** | **Caps Lock** (toggle), or hold **right Alt** | the 4 QWERTY rows = the 4×12 pad grid |

In the PADS layer, keys that have no pad (arrows, Space, Enter, Backspace, F-keys, Home/End/PgUp/PgDn, Shift) work as in
the main layer. With **left Alt** held, any key does what it does in the main layer:

> **The encoder in the PADS layer: `Alt+Q` / `Alt+A`** (left Alt; big step — `Alt+Ctrl+Q/A`).
> Change it in `[keys]` (`pads_escape`), or add encoder keys outside the grid, e.g. `encoder_up = Q KP_PLUS INSERT`.

`Num+`/`Num−` on the numeric keypad turn the encoder in both layers, without modifiers.

## Main layer: default layout

| Key | Tracker button | `[keys]` action |
|---|---|---|
| `↑` `↓` `←` `→` | arrows (cursor; held — auto-repeat, as on the hardware) | `up` `down` `left` `right` |
| `Shift` (both) | Shift | `shift` |
| `Space` | Play | `play` |
| `R` | Rec (edit mode) | `rec` |
| `C` | Copy (`Shift+C` — Paste) | `copy` |
| `Enter`, `Insert` | Insert | `insert` |
| `Backspace`, `Delete` | Delete | `delete` |
| `Q` / `A` | encoder +1 / −1 (auto-repeat with acceleration) | `encoder_up` / `encoder_down` |
| `Ctrl+Q` / `Ctrl+A` | encoder ±10 (big step) | `encoder_big_up` / `encoder_big_down` |
| `Num+` / `Num−` | encoder ±1 (`Ctrl+` — ±10) | the same |
| `1` … `8` | the 8 buttons under the screen, left to right | `screen1` … `screen8` |
| `F2`, `P` | Pattern | `pattern` |
| `F3`, `S` | Song | `song` |
| `F4` | Instrument Params | `params` |
| `F5` | Performance | `performance` |
| `F6` | Sample Loading | `sample_load` |
| `F7` | Sample Playback | `sample_play` |
| `F8` | Sample Edit | `sample_edit` |
| `F9` | Sample Rec | `sample_rec` |
| `F10` | File | `file` |
| `F11` | Config | `config` |
| `M` | Master | `master` |
| `Home`, `N` | Note | `note` |
| `End`, `I` | Instr | `instr` |
| `PgUp`, `F` | Fx1 | `fx1` |
| `PgDn`, `V` | Fx2 | `fx2` |
| `F1` | help overlay (on/off) | `help` |
| `F12` | PolyPI settings menu (on/off), see below | `menu` |
| `Ctrl+Alt+Backspace`, `Cmd+Q` | quit PolyPI | `quit` |
| `Caps Lock` | PADS layer on/off | `pads_lock` |
| right `Alt` | PADS layer while held | `pads_hold` |
| left `Alt` | in the PADS layer: main-layer keys | `pads_escape` |

`Esc` does not quit the program and does nothing in the tracker by default (in the menu it means "back/close").
Note/Instr/Fx1/Fx2 are also on `Home/End/PgUp/PgDn` because they are held together with pads (e.g. "hold Instr + a pad"
selects an instrument) while the letters are taken by the PADS layer. On a Mac keyboard without those keys use
`Fn+←/→/↑/↓`. The Raspberry Pi 400's built-in keyboard works as it is (checked: `Caps Lock` and the pads, `F2`, `F12` without
`Fn`, arrows, `Q`/`A`).

## PADS layer: the 4×12 grid

| Row | Keys | Pads |
|---|---|---|
| 1 | `1 2 3 4 5 6 7 8 9 0 - =` | 0–11 |
| 2 | `Q W E R T Y U I O P [ ]` | 12–23 |
| 3 | `A S D F G H J K L ; ' \` | 24–35 |
| 4 | `Z X C V B N M , . /` | 36–45 |

Pads 46 and 47 (bottom right) have no keys by default — the bottom keyboard row has only 10 keys; assign them, e.g.
`pad46 = RSHIFT` (right Shift then stops being the tracker's Shift). On an ISO keyboard the `#`/`\` key next to Enter is
pad 35 too.

The firmware's on-screen keyboard (project, folder and sample names) is laid out on the same pads, so names are typed
right from the keyboard: turn Caps Lock on and type. On it `-`/`=` are Backspace, `[`/`]` are "-" and "+", `;` is "@",
`'`/`\` are the on-screen keyboard's Caps Lock, `.`/`/` are space. Confirm with the on-screen button (in the PADS layer
`Alt+8`, or turn Caps Lock off and press `8`).

## How it mirrors the hardware

- Buttons and pads are a `SwitchGroup` with `kPress/kRelease/kHold` callbacks, exactly like the `Keys` driver on the i.MX:
  the first Hold after `setHoldTime` (333 ms by default), then repeats at ever shorter intervals (−100, −190, −235, −255,
  −270 ms). Inside the Press callback the button does not count as down yet, inside Release it is still down. The firmware
  turns Hold of the arrows/Insert/Delete into repeated presses — that is the auto-repeat.
- The OS's key repeat is ignored: only the hardware emulation repeats.
- Encoder: clicks gather in a 100 ms window and go through the firmware's acceleration table (`setAcceleration`, 3 by
  default as on the i.MX); the first click after a pause goes through at once. Holding `Q`/`A` starts auto-repeat after
  400 ms at 12 clicks/s, speeding up to 30/s within 2 s; at high speed the firmware's acceleration kicks in.
  `Shift`+encoder is the firmware's own "boost".
- A key releases what it pressed even if the layer changed while it was held. Losing the window focus releases everything.
- Ctrl, Alt and Cmd count as held if their own key event came or if the system says so with the key's event (SDL's
  modifier state; on macOS also the flags of the key's own Cocoa event, which SDL ignores). So `Ctrl+A` stays `Ctrl+A`
  when the Ctrl key's own event is lost on the way: taken by another program or a remapping/remote-control tool, a key
  the desktop's keymap turns into Ctrl (`ctrl:nocaps`), or Ctrl pressed while the F12 menu had the keyboard. Before,
  such a `Ctrl+A` was a bare `A` (−1), which on the pattern's first step does nothing.
- `polypi --log-level debug` logs every key as it arrives (name, scancode, SDL's modifiers, the modifier keys counted as
  held): the first thing to look at when a key "does nothing".

## On screen

- **The pad grid over the screen** (default, in every output mode `letterbox`/`integer`/`stretch`): translucent, like on
  touch-screen console emulators — the full width of the frame, a quarter of its height, at the top (`top`) or bottom
  (`bottom`). Visible **only in the PADS layer** (and hidden while left Alt is held — the keys then act as in the main
  layer); in the main layer the frame is clean. Laid out like the keyboard: 4 rows of 12, each pad labelled with its key,
  lit by the firmware's `Leds` (orange) and white while pressed. Colours come from one palette (`padColors()` in
  `src/frontend/SdlInputOverlay.cpp`) shared by the overlay, the `side` grid and the F1 grid: fill, border, labels, light
  and press look the same everywhere. The overlay only adds transparency: unlit pads use `opacity`; lit and pressed pads,
  borders and labels are stronger so they read on any background.
- **The areas around the frame** (`letterbox` on 16:9 — side bars, `integer` — a border): the "PADS" indicator (orange
  while the layer is on; below it `CAPS`/`HOLD`/`MAIN`/`OFF`) and short hints for the current layer — in the largest area
  (the left one on a tie). In `side` mode the pad grid goes there too (vertical in narrow bars) and nothing covers the
  frame; in `bottom`/`top` the grid is not repeated there.
- **No free areas** (a 5:3 window, `stretch`): in the PADS layer a small "PADS" tag sits in an empty part of the screen's
  header.
- **F1** — an overlay over the frame on demand: every key and the pad grid (the grid over the screen hides meanwhile).

Settings — the `[pads]` section of `polypi.ini`:

| Key | Values | Default |
|---|---|---|
| `overlay` | `top`, `bottom`, `side` (in the areas around the frame), `off` (only in F1). Command line: `--pads-overlay` | `top` |
| `opacity` | opacity of the unlit pads: `35%`, `0.35` or `35` | `35%` |
| `autohide` | hide the grid after N seconds without keys in the PADS layer (any key or turning the layer on shows it again); `0` — never | `0` |

Screenshots (`docs/screenshots/`): PADS layer — `keys-{letterbox,integer}-1920x1080-{bottom,top}-pads.png`,
`keys-letterbox-1920x1080-side-pads.png`, `keys-letterbox-1600x960-top-pads.png` (a 5:3 window without free areas);
main layer and F1 — `keys-{letterbox,integer}-1920x1080-{main,help}.png`, `keys-letterbox-1600x960-{main,help}.png`;
F1 in the same state as `*-top-pads.png` (to compare colours) — `*-help-pads.png`.

## The PolyPI settings menu (F12)

An overlay over the tracker screen (our SDL layer, palette and font as in F1). While the menu is open **no key reaches the
tracker** (everything held is released when it opens); the firmware keeps running — sound plays, the screen updates.
Quitting (`Ctrl+Alt+Backspace`, `Cmd+Q`) works in the menu too. The areas around the frame show the menu's keys meanwhile.

| Key | In the menu |
|---|---|
| `F12` | close the menu (from anywhere; open dialogs are cancelled) |
| `Esc` | cancel a dialog; without one — close the menu |
| `Tab` / `Shift+Tab`, `Ctrl+←/→`, `1`…`5` | next / previous / N-th tab |
| `↑` `↓`, `PgUp` `PgDn`, `Home` `End` | select a row |
| `←` `→` (`Shift` — ×10 steps for numbers) | change the value (`< value >`); applied and saved at once |
| `Enter` | list of values / enter a number or text / run an action / open a folder |
| `Backspace` | on the "SD card" page — the folder above |

Dialogs: in a list `↑↓` + `Enter` (in a checklist `Space` or `←→` tick, `Enter` is done); in a text field you type in the
system's layout (SDL text input), `←→ Home End Backspace Delete`, `Ctrl+Backspace` deletes up to the cursor, `Enter` is OK,
`Esc` cancels; in a confirmation `←→`/`Tab` choose the button, `Enter` presses it.

Pages (every change is written to `polypi.ini` at once, comments are kept):

| Tab | What | When it applies |
|---|---|---|
| **SD card** | the current card and the value in `polypi.ini`; a folder browser (`Enter` — enter, `Backspace` — up), "Use this folder as the SD card" (with a confirmation), "New folder...", "Type a path..." (a missing path is offered to be created); "Read the card again": as if it was taken out and put back, for synths copied to it meanwhile (`plugins.md`) | at once: "card out, another card in" (`FileSystem::setRoot`), the firmware re-reads the card; the project in memory stays. `[storage] root` (`~/...` for paths in the home directory). `--sd` still wins at the next start |
| **Screen** | `fit`, `filter`; `fullscreen` | `fit`/`filter` — at once; `fullscreen` — after a restart |
| **Sound** | what runs now; output and input device (SDL's list), recording from the input, buffer | after a restart (marked "after restart" while the saved value differs from the running one) |
| **Pads** | `overlay`, `opacity` (5–100 %), `autohide` (0–60 s) | at once |
| **MIDI** | devices (In / Out / Clock out), clock master, the "channel → devices" table, Panic — below | at once, `[midi]` |

Screenshots: `docs/screenshots/menu-{sd,screen,sound,pads,midi}.png`, typing a path — `menu-sd-path.png`, confirming a
card change — `menu-sd-confirm.png`, the pads page after changes — `menu-pads-changed.png`.

### The MIDI page

Routing and setting it up on a Pi in detail: `docs/midi.md`. The page's rows:

| Row | Keys | What |
|---|---|---|
| header `N Name` | — | device number N (`deviceN` in `polypi.ini`); "not connected" — unplugged, its settings wait for it; "clock master"; "other programs" — PolyPI's own ALSA port |
| `In` | `←→` / `Enter` → list | `off`, `USB port`, `DIN port`: the device's notes, CC and program changes reach the tracker as if from its USB or DIN port. `<< in` blinks on the right for incoming messages |
| `Out` | `←→` / `Enter` | `off`, `USB port`, `DIN port`, `USB + DIN`: what the tracker sends to those ports (Config → MIDI) goes to the device. `out >>` blinks |
| `Clock out` | `←→` / `Enter` | clock and start/stop to this device (in the tracker, Config → MIDI → Clock out must not be Off) |
| `Forget this device` | `Enter` → confirmation | unplugged devices only: forget the device and its settings |
| `Clock master` | `←→` / `Enter` → list | where clock, start/stop/continue and song position come from (one device or none) |
| `Ch 1` … `Ch 16` | `Enter` → checklist (`Space`/`←→`, `Enter` — done) | which devices get MIDI channel N. Nothing ticked = `all (by Out)`: every device whose Out takes the port. A tracker MIDI track with instrument N plays on channel N — so each track can go to its own synth |
| `Panic: all notes off` | `Enter` | note off for everything sounding + All Sound Off / All Notes Off / Sustain 0 on all 16 channels of every output |
| `MIDI` / `Tracker side` | — | the backend (ALSA client) and a hint about Config → MIDI |

The activity indicator sits in the area around the frame below the hints (when there is one): `MIDI N` (N connected
devices) and two marks `IN` / `OUT` that light for 120 ms on every message. Without a MIDI backend there is no indicator.

Screenshots: `docs/screenshots/midi-page.png` (two virtual devices, defaults), `midi-devices.png` (In/Out/Clock and the
master changed), `midi-channel-pick.png` (choosing the devices of channel 2), `midi-channels.png`, `midi-panic.png`.

## Automated check

```bash
scripts/keys_scenario.sh            # new project → notes from the pads → encoder → Save As → New → Open; grid autohide;
                                    # Ctrl+Q/Ctrl+A (±10), left/right Ctrl, Ctrl only in the event's modifiers, held from F12;
                                    # F12 menu: SD folder on the fly + restart, screen/pads on the fly + restart;
                                    # the MIDI page with two virtual devices: routes in [midi] and after a restart;
                                    # F8 (Sample Edit) for the first time while playing: the pop-up, Cancel, Yes;
                                    # every firmware screen (Config and all its sections too), stopped and playing
scripts/keys_scenario.sh --shots    # + screenshots of the overlay and the menu pages into docs/screenshots
```

The scripts are `tests/keys/*.keys`, played by `polypi --keys-script <file> --script-out <dir>`: keys go in as SDL events
(`SDL_PushEvent`), the same way a real keyboard's do; frames are taken along the way. Commands: `tap`, `down`, `up`,
`hold`, `flagtap` (a key with Ctrl/Alt/Cmd only in the event's modifier state, as when the modifier's own event was
lost), `repeat`, `caps on|off`, `type` (text into a menu text field), `wait`, `shot`, `frame`, `log`, `quit`
(described in `src/frontend/KeyScript.h`). Script keys skip the operating system: what the OS or other programs do
with a key (system shortcuts, remapping tools) is checked by hand with real key presses.
