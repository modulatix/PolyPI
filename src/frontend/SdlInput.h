// SDL side of the keyboard control: feeds SDL key events into KeyboardInput and draws what goes
// with it around the tracker screen (SdlVideo overlay, output pixels):
//  - the layer indicator ("PADS" lit while the pads layer is on),
//  - MIDI In/Out activity at the bottom of the same area,
//  - the 4x12 pad grid with the firmware's pad backlight (Leds) and the pads being pressed,
//  - short hints for the current layer.
// All of it goes into the free areas around the frame and never covers the tracker screen. With no
// free area (5:3 output, stretch) only a small "PADS" tag sits in a corner while the pads layer is
// on, and the grid comes with the F1 help overlay - the only thing drawn over the screen, on demand.
#pragma once

#include "input/KeyboardInput.h"
#include "frontend/KeyEventFlags.h"
#include "frontend/menu/PortMenu.h"
#include "frontend/SdlVideo.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <string>

class PlatformImpl;

namespace polypi
{

// Where the pad grid goes ([pads] overlay in polypi.ini).
enum class PadOverlay
{
    kBottom, // translucent, over the bottom quarter of the tracker screen (like touch-screen emulators)
    kTop,    // same, over the top quarter
    kSide,   // in the free areas around the frame (no overlap with the screen)
    kOff,    // only in the F1 help
};
bool parsePadOverlay(const std::string& s, PadOverlay& out);
const char* toString(PadOverlay mode);

struct PadOverlayOptions
{
    PadOverlay mode = PadOverlay::kTop;
    float opacity = 0.35f; // of the unlit pads; lit/pressed pads and labels are stronger
    int autohideMs = 0;    // hide the grid after this long without pad keys (0: never)
};

// Colours of one pad on every on-screen grid (F1 help, side grid, overlay over the screen), so they
// cannot drift apart. The overlay only adds transparency ([pads] opacity) on top.
struct PadColors
{
    struct Rgb
    {
        uint8_t r, g, b;
    };
    Rgb fill;      // unlit / lit by the firmware's Leds / pressed
    Rgb label;     // the key name on the pad
    Rgb border;    // drawn while the pads layer is active (not on pressed pads)
    bool hasBorder;
};
// pressed: pad down; level: Leds brightness (0 = off); active: the pads layer is on (keys play pads).
PadColors padColors(bool pressed, uint8_t level, bool active);

class SdlInput
{
  public:
    SdlInput(PlatformImpl& platform, const Keymap& keymap);

    // Installs the event handler and the overlay on the video front end.
    void attach(SdlVideo& video);
    void handleEvent(const SDL_Event& e);
    // Encoder repeat; asks the video for a redraw when the overlay changed. Every loop iteration.
    void update();

    KeyboardInput& keyboard() { return kb; }
    // Scripted input (--keys-script): keys do not come from the physical keyboard, so losing the
    // window focus must not release them.
    void setIgnoreFocus(bool on) { ignoreFocus = on; }
    void setPadOverlay(const PadOverlayOptions& options)
    {
        padOverlay = options;
        if (video != nullptr)
            video->requestRedraw();
    }
    const PadOverlayOptions& padOverlayOptions() const { return padOverlay; }
    bool quitRequested() const { return kb.quitRequested() || quitFromMenu; }

    // The port settings menu, opened by the "menu" key (F12). While it is open every key goes
    // to it and none to the tracker.
    menu::Menu& portMenu() { return settings; }

    // Draws the overlay (public for --debug-areas style checks).
    void draw(SDL_Renderer* r, const FrameLayout& layout);

  private:
    // Modifier keys held with a key event, as SDL and the system's own event say (KeyboardInput::SystemMod).
    uint8_t heldModifiers(const SDL_KeyboardEvent& k) const;
    struct Rgb
    {
        uint8_t r, g, b;
    };
    void text(SDL_Renderer* r, float x, float y, const std::string& s, int scale, Rgb color, uint8_t alpha = 255);
    void drawIndicator(SDL_Renderer* r, const SDL_FRect& area, bool vertical);
    // reserveBottom: room kept free at the bottom of the area (the MIDI indicator).
    void drawHints(SDL_Renderer* r, const SDL_FRect& area, float reserveBottom = 0);
    // MIDI In/Out activity at the bottom of an info area; returns the height it took (0: MIDI off).
    float drawMidiActivity(SDL_Renderer* r, const SDL_FRect& area);
    // transposed: 12 rows x 4 columns (keyboard rows become columns) for tall side bars.
    // opacity < 1: translucent, drawn over the tracker screen.
    void drawPadGrid(SDL_Renderer* r, const SDL_FRect& area, bool transposed, float cellW, float cellH,
                     float opacity = 1.0f);
    void drawFrameGrid(SDL_Renderer* r, const FrameLayout& layout);
    bool frameGridVisible() const;
    void drawCornerTag(SDL_Renderer* r, const FrameLayout& layout);
    void drawHelp(SDL_Renderer* r, const FrameLayout& layout, bool withGrid);
    std::string keys(const char* action, int maxKeys = 2) const;

    PlatformImpl& platform;
    const Keymap& map;
    KeyboardInput kb;
    KeyEventFlags keyFlags; // modifiers carried by the system's key events (macOS)
    SdlVideo* video = nullptr;
    uint32_t shownVersion = 0;
    uint32_t shownLeds = 0;
    bool ignoreFocus = false;
    PadOverlayOptions padOverlay;
    uint32_t lastPadActivity = 0;
    bool wasPadsLayer = false;
    bool gridHidden = false;
    menu::Menu settings;
    uint32_t shownMenu = 0;
    bool quitFromMenu = false;
    // MIDI activity marks: lit until (ms), counters last seen, what was drawn.
    uint64_t midiInSeen = 0, midiOutSeen = 0;
    uint32_t midiInUntil = 0, midiOutUntil = 0;
    int midiShown = -1; // bits: 1 in lit, 2 out lit, 4 enabled, 8.. connected count
};

// Friendly key text for hints: "CTRL+Q" -> "Ctrl+Q", "PAGEUP" -> "PgUp".
std::string prettyKey(const std::string& chordName);

} // namespace polypi
