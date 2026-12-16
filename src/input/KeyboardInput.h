// Turns key events into tracker buttons, pads and encoder moves.
//
// Two layers:
//  - main: keys are tracker buttons and the encoder (Q/A);
//  - pads: while Caps Lock is on (or the pads-hold key, right Alt, is held) the four QWERTY rows are
//    the 4x12 pad grid. Keys without a pad (arrows, Space, Enter, F-keys...) keep their main-layer
//    meaning, and with the escape key (left Alt) held every key does what it does in the main layer
//    (Alt+Q/A turn the encoder).
// A key releases whatever it pressed, even if the layer changed in between. Hold events and encoder
// acceleration come from the devices (InputDevices.h), as on the hardware.
//
// SDL-free: the front end passes scancodes (SDL_Scancode = USB HID usage) and the Caps Lock state.
#pragma once

#include "input/InputDevices.h"
#include "input/Keymap.h"

#include <array>
#include <cstdint>

namespace polypi
{

class KeyboardInput
{
  public:
    KeyboardInput(const Keymap& keymap, SwitchGroupImpl& buttons, SwitchGroupImpl& pads, EncoderImpl& encoder);

    // Modifier keys the system reports as held with an event: bit N = scancode 224 + N (kSysLCtrl...).
    enum SystemMod : uint8_t
    {
        kSysLCtrl = 1 << 0,
        kSysLShift = 1 << 1,
        kSysLAlt = 1 << 2,
        kSysLGui = 1 << 3,
        kSysRCtrl = 1 << 4,
        kSysRShift = 1 << 5,
        kSysRAlt = 1 << 6,
        kSysRGui = 1 << 7,
    };

    // A key went down or up. Auto-repeat events of the OS must be filtered out by the caller (or
    // passed with repeat = true: they are ignored). capsLock: the OS's Caps Lock state with the event.
    // systemMods (SystemMod bits): the modifiers the system says are held. A modifier counts as held
    // if either its own key event came here or the system reports it: the modifier's own event can be
    // lost on the way (taken by another program or a remapping tool, pressed while the port menu had
    // the keyboard, a key remapped to Ctrl by the desktop's keymap), and then Ctrl+A must not turn into A.
    void keyEvent(uint16_t scancode, bool down, bool repeat, bool capsLock, uint32_t nowMs, uint8_t systemMods = 0);
    // Caps Lock state seen outside key events (window focus regained...).
    void setCapsLock(bool on);
    // Releases everything (the window lost focus: key-up events would never come).
    void releaseAll(uint32_t nowMs);
    // Encoder auto-repeat. Call every main-loop iteration.
    void update(uint32_t nowMs);

    bool padsLayer() const { return padsLocked() || holdKeyDown; }
    bool padsLocked() const { return usesCapsLock ? capsLock : lockToggled; }
    bool escapeHeld() const { return escapeKeyDown; }
    bool helpVisible() const { return help; }
    void setHelpVisible(bool on);
    // True once the quit key was pressed.
    bool quitRequested() const { return quit; }
    // True once after the menu key was pressed (the front end opens the port settings menu).
    bool takeMenuRequest()
    {
        const bool r = menuRequest;
        menuRequest = false;
        return r;
    }
    // Grows when anything the overlay shows changes (layer, help, pressed keys).
    uint32_t version() const { return stateVersion; }

    const Keymap& keymap() const { return map; }

  private:
    struct Held
    {
        KeyAction action; // what the key press did (kNone: nothing)
        uint32_t since = 0;
        uint32_t lastRepeat = 0;
        double accumulated = 0;
    };

    void press(const KeyAction& action, uint16_t scancode, uint32_t nowMs);
    void release(uint16_t scancode, uint32_t nowMs);
    uint8_t chordMods() const;
    bool isDown(uint16_t scancode) const { return scancode < kMaxKeys && down[scancode]; }
    // Down by its own event, or (modifier keys) by the system's report with the current event.
    bool modDown(uint16_t scancode) const
    {
        return isDown(scancode) || (scancode >= 224 && scancode <= 231 && (systemMods >> (scancode - 224)) & 1);
    }

    static constexpr int kMaxKeys = 256;

    const Keymap& map;
    SwitchGroupImpl& buttons;
    SwitchGroupImpl& pads;
    EncoderImpl& encoder;

    std::array<bool, kMaxKeys> down{};
    std::array<Held, kMaxKeys> held{};
    // Several keys may press one switch (Enter and Insert): it is released with the last one.
    std::array<uint8_t, SwitchGroupImpl::kMaxSwitches> buttonRefs{};
    std::array<uint8_t, SwitchGroupImpl::kMaxSwitches> padRefs{};

    uint8_t systemMods = 0; // SystemMod bits of the event being handled
    bool usesCapsLock = true;
    bool capsLock = false;
    bool lockToggled = false;
    bool holdKeyDown = false;
    bool escapeKeyDown = false;
    bool help = false;
    bool quit = false;
    bool menuRequest = false;
    uint32_t stateVersion = 0;
};

} // namespace polypi
