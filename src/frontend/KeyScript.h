// Scripted keyboard input for automated checks (--keys-script): the script's keys become SDL key
// events (SDL_PushEvent), so they take exactly the path of a real keyboard (SdlVideo::pollEvents ->
// SdlInput -> KeyboardInput -> firmware), and the script takes screenshots along the way.
//
// One command per line, '#' starts a comment. Keys are Keymap names (Q, F2, CTRL+Q, LALT+Q...;
// here SHIFT+ is allowed: it holds the tracker's Shift).
//   tap KEY [KEY...]      press and release each key in turn (hold/gap: see "taptime")
//   down KEY / up KEY     press / release (with the modifiers of the chord)
//   hold KEY MS           press, wait MS, release
//   flagtap MOD+KEY       tap KEY with MOD (CTRL, RCTRL, ALT, RALT, GUI, RGUI) only in the event's modifier
//                         state, without key events of the modifier itself: as when the modifier's own
//                         event was swallowed on the way (another program, a remapping tool)
//   repeat N CMD...       run CMD N times (e.g. "repeat 8 tap DOWN")
//   caps on|off           Caps Lock (pads layer) on/off
//   type TEXT             text input (SDL_EVENT_TEXT_INPUT) as typed into a text field, e.g. in the
//                         port menu; the rest of the line, ${OUT} replaced
//   wait MS               let the firmware run
//   taptime HOLD GAP      tap timing in ms (default 60 60)
//   shot FILE.png         save the window (with the overlay) as PNG
//   frame FILE.ppm        save the tracker screen (800x480) as PPM
//   log TEXT              write TEXT to the log
//   quit                  stop polypi (also at the end of the script)
// ${OUT} in file names is replaced by --script-out (default: the current directory).
#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace polypi
{

class KeyScript
{
  public:
    struct Hooks
    {
        std::function<bool(const std::string&)> screenshot; // PNG of the window
        std::function<bool(const std::string&)> frame;      // PPM of the tracker screen
    };

    // Reads and checks the whole script. False (and logs the line) on an error.
    bool load(const std::string& path, const std::string& outDir);
    void setHooks(Hooks h) { hooks = std::move(h); }
    // Runs what is due. Returns false once the script has finished (quit or end of file).
    bool step(uint32_t nowMs, SDL_Window* window);
    int failures() const { return failed; }

  private:
    enum class Op
    {
        kKeyDown,
        kKeyUp,
        kWait,
        kCaps,
        kText,
        kShot,
        kFrame,
        kLog,
        kQuit,
    };
    struct Item
    {
        Op op;
        uint16_t scancode = 0;
        int value = 0;
        std::string text;
        int line = 0;
    };

    bool parseLine(const std::string& line, int lineNo, std::vector<Item>& out);
    bool parseKeys(const std::string& token, std::vector<uint16_t>& keys);
    void pushKey(uint16_t scancode, bool down, SDL_Window* window, SDL_Keymod extraMod = 0);
    SDL_Keymod modState() const;

    std::deque<Item> items;
    std::string out;
    Hooks hooks;
    int tapHoldMs = 60;
    int tapGapMs = 60;
    uint32_t nextTime = 0;
    bool started = false;
    bool caps = false;
    std::vector<uint16_t> downKeys;
    std::deque<std::string> typed; // text of pushed SDL_EVENT_TEXT_INPUT events (SDL keeps the pointer)
    int failed = 0;
};

} // namespace polypi
