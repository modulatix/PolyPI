// Keyboard layout of the port: which key is which tracker button, pad or encoder move. Defaults are
// built in (docs/keyboard.md); the [keys] section of polypi.ini overrides any action.
//
// Keys are physical positions (USB HID usages, the same numbers as SDL_Scancode), so the pad grid
// stays a QWERTY grid whatever layout the OS uses. No SDL here: the platform library and its tests
// stay SDL-free.
//
// Value syntax in [keys]:  action = KEY [KEY...]   (spaces or commas between alternatives)
//   KEY   = [CTRL+][ALT+][GUI+]NAME, e.g. Q, CTRL+Q, F2, LEFT, KP_PLUS, BACKSLASH
//   none  = the action has no key
// Shift is never part of a chord: it is the tracker's own Shift button and is held with other keys.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace polypi
{
class PortConfig;

// Chord modifiers.
enum KeyMod : uint8_t
{
    kModNone = 0,
    kModCtrl = 1,
    kModAlt = 2,
    kModGui = 4,
};

struct KeyChord
{
    uint16_t scancode = 0; // USB HID usage (= SDL_Scancode); 0 = none
    uint8_t mods = kModNone;
    bool operator==(const KeyChord& o) const { return scancode == o.scancode && mods == o.mods; }
};

enum class ActionKind : uint8_t
{
    kNone,
    kButton,  // value: interfaceButton index
    kPad,     // value: pad 0..47 (4 rows x 12, row-major)
    kEncoder, // value: EncoderMove
    kPort,    // value: PortAction
    kLayer,   // value: LayerKey (pads layer control keys)
};

enum EncoderMove : int
{
    kEncoderUp,      // +1 click (accelerated while held)
    kEncoderDown,    // -1 click
    kEncoderBigUp,   // +big step
    kEncoderBigDown, // -big step
};

enum PortAction : int
{
    kPortHelp, // toggle the key help overlay
    kPortQuit,
    kPortMenu, // open the port settings menu
};

enum LayerKey : int
{
    kLayerLock,   // toggles the pads layer (CAPSLOCK: follows the Caps Lock state)
    kLayerHold,   // pads layer while held
    kLayerEscape, // held in the pads layer: keys do what they do in the main layer
};

struct KeyAction
{
    ActionKind kind = ActionKind::kNone;
    int value = 0;
    bool operator==(const KeyAction& o) const { return kind == o.kind && value == o.value; }
};

// One configurable action: its [keys] name and what it does.
struct ActionInfo
{
    const char* name;
    KeyAction action;
    const char* description; // short, for the help overlay and docs
};

class Keymap
{
  public:
    static constexpr int kPadCount = 48;
    static constexpr int kPadRows = 4;
    static constexpr int kPadColumns = 12;

    // The built-in layout.
    Keymap();

    // Applies [keys] from polypi.ini on top of the defaults. Unknown actions / key names are logged
    // and skipped. Returns the number of problems found.
    int load(const PortConfig& config);
    // Sets one action's keys from a value string. False if anything in it was not understood (the
    // understood parts are applied).
    bool setBinding(const std::string& actionName, const std::string& value);

    // All configurable actions in display order (buttons, encoder, port, layer keys, pads).
    static const std::vector<ActionInfo>& actions();
    static const ActionInfo* findAction(const std::string& name);

    // Main-layer lookup (exact modifiers).
    KeyAction mainAction(KeyChord chord) const;
    // Pad bound to a key in the pads layer (no modifiers), or -1.
    int padForKey(uint16_t scancode) const;
    // Layer control keys (0 = none).
    uint16_t layerKey(LayerKey which) const;

    // Keys bound to an action (empty if none).
    std::vector<KeyChord> keysFor(const KeyAction& action) const;
    // "CTRL+Q", "F2"...; "" for none. keysText: all keys of an action, joined with " / ".
    static std::string chordName(KeyChord chord);
    std::string keysText(const KeyAction& action, const char* separator = " / ") const;
    // Short label for a key on the on-screen pad grid ("Q", "1", ";"...).
    static std::string keyLabel(uint16_t scancode);

    static bool parseChord(const std::string& text, KeyChord& out);
    static uint16_t scancodeFromName(const std::string& name);
    static const char* nameFromScancode(uint16_t scancode);

    // Encoder auto-repeat while Q/A is held.
    int encoderRepeatDelayMs = 400; // first repeat after
    int encoderRepeatRate = 12;     // clicks per second at the start
    int encoderRepeatMaxRate = 30;  // clicks per second after the ramp
    int encoderRepeatRampMs = 2000; // time from start to max rate
    int encoderBigStep = 10;        // value of one CTRL+Q/A step
    int encoderBigRepeatRate = 8;   // big steps per second while held

  private:
    struct Binding
    {
        KeyChord chord;
        KeyAction action;
    };
    void bind(const KeyAction& action, KeyChord chord);
    void unbindAction(const KeyAction& action);

    std::vector<Binding> bindings;
};

} // namespace polypi
