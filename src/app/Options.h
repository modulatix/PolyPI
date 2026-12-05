// polypi's settings: the command line (Args) and, resolved against polypi.ini, everything the
// program needs to start (Settings). The command line always wins over the file.
#pragma once

#include "audio/AudioRenderer.h"
#include "frontend/SdlAudio.h"
#include "frontend/SdlInput.h"
#include "frontend/SdlVideo.h"
#include "platform/Log.h"
#include "platform/PlatformImpl.h"

#include <string>
#include <vector>

namespace polypi
{
class PortConfig;

// The command line as given; empty / sentinel values mean "not given".
struct Args
{
    std::string configPath;
    std::string sdRoot;
    std::string logFile;
    std::string logLevel;
    std::string display;
    std::string audio;
    std::string dumpFrame;
    std::string screenshot;
    std::string fit;
    std::string filter;
    std::string driver;
    std::string window;
    std::string keysScript;
    std::string scriptOut;
    std::string padsOverlay;
    std::string audioDevice;
    std::string audioInputDevice;
    std::string audioFile;   // WAV: the output of --audio wav, or a copy of what goes to the card
    std::string audioInFile; // WAV played into the codec input instead of the capture device
    std::string midi;        // --midi: MIDI backend (overrides [midi] backend)
    int audioBuffer = 0;
    int audioInput = -2;     // -2: not given; 1 --audio-input, 0 --no-audio-input
    bool listAudioDevices = false;
    int renderThreads = 0;   // --render-threads, 0: [video] render_threads
    std::vector<std::string> configSets;     // --set section.key=value
    std::vector<std::string> configDefaults; // --set-default: only keys that are missing or empty
    bool printKeymap = false;
    int fullscreen = -2;     // -2: not given; 1 --fullscreen, 0 --windowed
    bool debugAreas = false;
    double seconds = 0;      // 0: until a signal / the window is closed
};

// Parses argv into args; prints the usage and exits for --help. False: bad command line (message printed).
bool parseArgs(int argc, char** argv, Args& args);

// --set / --set-default: writes the keys into polypi.ini and returns the exit code.
int applyConfigSets(const Args& args, PortConfig& config);

// What the program runs with: the command line over polypi.ini over the defaults.
struct Settings
{
    LogLevel logLevel = LogLevel::kInfo;
    std::string logFile;
    std::string display;  // sdl, ft81x or null
    std::string audio;    // sdl, wav, null or none
    std::string sdRoot;
    bool window = false;  // display == "sdl"
    bool desktop = false; // a Linux desktop session (Wayland or X11), not the console: desktopSession()
    PlatformImpl::Options platform;
    SdlVideo::Options video;
    SdlAudio::Options sdlAudio;
    AudioRenderer::Options render;
    PadOverlayOptions pads;
};

// Log level and file ([log], --log-level, --log): resolved first, so the rest is logged where it should be.
void resolveLog(const Args& args, const PortConfig& config, Settings& settings);

// Linux: true inside a desktop session (WAYLAND_DISPLAY or DISPLAY set) unless the video driver is forced to
// the console (kmsdrm) or to no screen (offscreen, dummy). The sound then goes to the desktop's sound server
// ([audio] desktop_device) instead of a card ([audio] device), which the server holds. Always false elsewhere.
bool desktopSession(const std::string& videoDriver);

// Everything else. False: a bad value (logged).
bool resolveSettings(const Args& args, const PortConfig& config, Settings& settings);
} // namespace polypi
