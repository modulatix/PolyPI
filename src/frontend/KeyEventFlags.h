// The modifier keys a key event itself says are held, where SDL drops that information.
//
// macOS: SDL's Cocoa back end learns of Ctrl/Option/Cmd only from their own flagsChanged events and
// ignores the modifier flags every key event carries. When the Ctrl event is swallowed on the way (an
// event tap of another program, a remapping or remote-control tool, input posted by software), SDL
// delivers Ctrl+A as a bare A. While SDL queues a key event it is handling the NSEvent of that key
// ([NSApp currentEvent]); an SDL event watch reads that event's flags then and keeps them until the
// event is taken from the queue. Other platforms: nothing to add (SDL's own modifier state is used).
#pragma once

#include <SDL3/SDL.h>

#include <cstdint>

namespace polypi
{

class KeyEventFlags
{
  public:
    KeyEventFlags();
    ~KeyEventFlags();
    KeyEventFlags(const KeyEventFlags&) = delete;
    KeyEventFlags& operator=(const KeyEventFlags&) = delete;

    // KeyboardInput::SystemMod bits the system's own event carried for this SDL key event; 0 if unknown.
    uint8_t modifiers(const SDL_KeyboardEvent& k) const;

  private:
    static bool watch(void* self, SDL_Event* e);

    struct Entry
    {
        uint64_t timestamp = 0;
        uint16_t scancode = 0;
        uint8_t mods = 0;
    };
    static constexpr int kEntries = 16;
    Entry entries[kEntries];
    [[maybe_unused]] int next = 0; // used by the macOS event watch only
    bool watching = false;
};

} // namespace polypi
