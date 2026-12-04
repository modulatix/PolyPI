// The pages of the port settings menu: SD card folder, screen, sound, pads; MIDI
// (MidiMenuPage.cpp). Every change is saved to polypi.ini at once (PortConfig::set keeps comments);
// what can be applied on the fly is applied, the rest is marked "after restart".
#pragma once

#include "frontend/menu/PortMenu.h"

#include <memory>
#include <string>

class PlatformImpl;

namespace polypi
{
class PortConfig;
class SdlInput;
class SdlVideo;

struct PortMenuContext
{
    PortConfig& config;
    PlatformImpl& platform;
    SdlVideo& video;
    SdlInput& input;
    bool sdFromCommandLine = false; // --sd given: it wins over [storage] root at the next start too
    // What the running sound uses (sound settings apply after a restart).
    struct Audio
    {
        std::string driver;       // --audio: sdl, wav, null, none
        std::string sdlDriver;    // [audio] sdl_driver
        std::string device;       // as configured ("" = default)
        std::string inputDevice;
        bool input = true;
        int buffer = 256;
    } audio;
    std::string fullscreenAtStart; // [video] fullscreen when the window opened
};

// The MIDI page (MidiMenuPage.cpp): devices, clock master, channel table, panic.
std::unique_ptr<menu::Page> makeMidiPage(PortMenuContext& ctx);

// Adds SD card, Screen, Sound, Pads and MIDI pages. ctx must outlive the menu.
void addStandardPages(menu::Menu& menu, PortMenuContext& ctx);

} // namespace polypi
