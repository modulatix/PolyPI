// Pieces of polypi's start and exit that are not the main loop.
#pragma once

#include <string>

class PlatformImpl;

namespace polypi
{
class PortConfig;

// MIDI: [midi] backend = auto (ALSA on Linux, CoreMIDI on macOS), alsa, coremidi, virtual or none (cliBackend: --midi
// overrides it); the router loads the devices and routes from [midi] and saves them back.
// False: an unknown backend name (logged). A backend that fails to start only turns MIDI off.
bool startMidi(PlatformImpl& platform, PortConfig& config, const std::string& cliBackend);

// Saves the emulated screen as a binary PPM (--dump-frame, key scripts). Needs the FT81x display.
bool dumpFrame(PlatformImpl& platform, const std::string& path);
} // namespace polypi
