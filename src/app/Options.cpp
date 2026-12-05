#include "app/Options.h"

#include "config/PortConfig.h"
#include "storage/FileSystemImpl.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <unistd.h>

namespace polypi
{
namespace
{
const char* kTag = "main";

void printUsage(const char* argv0)
{
    std::printf(
      "Usage: %s [options]\n"
      "  --config <file>     polypi.ini to use (default: /boot/firmware/polypi.ini,\n"
      "                      ~/.config/polypi/polypi.ini, /etc/polypi.ini - first found)\n"
      "  --sd <dir>          directory that plays the SD card (overrides [storage] root;\n"
      "                      default ~/PolyPI)\n"
      "  --seconds <n>       run n seconds, then exit (0: until quit)\n"
      "  --display <kind>    sdl (emulated screen in a window / on the display, default),\n"
      "                      ft81x (emulated screen, no window) or null (nothing)\n"
      "  --fit <mode>        letterbox (default), integer or stretch\n"
      "  --filter <f>        pixelart (default), nearest or linear\n"
      "  --fullscreen        fullscreen (default on the console/KMSDRM)\n"
      "  --windowed          a window (default on a desktop)\n"
      "  --window <WxH>      window size in pixels (default 1600x960)\n"
      "  --driver <name>     SDL video driver (kmsdrm, cocoa, x11, wayland, offscreen...)\n"
      "  --screenshot <file> on exit, save the window contents as PNG\n"
      "  --render-threads <n>  threads that render the emulated screen (1..8; [video] render_threads)\n"
      "  --debug-areas       tint the free areas around the screen (layout check)\n"
      "  --keys-script <f>   play keys from a script as SDL events, then quit (checks)\n"
      "  --script-out <dir>  ${OUT} in the script's file names (default .)\n"
      "  --pads-overlay <m> pad grid: top (default), bottom, side or off\n"
      "  --print-keymap      print the key layout (defaults + [keys]) as a table and exit\n"
      "  --audio <kind>      sdl (sound card, default), wav (write --audio-file at the card's pace),\n"
      "                      null (render and discard, for tests) or none (no audio thread)\n"
      "  --audio-device <d>  playback device: index or part of the name (--list-audio-devices)\n"
      "  --audio-input-device <d>  capture device, same forms\n"
      "  --audio-input / --no-audio-input  record from the capture device (default on)\n"
      "  --audio-buffer <n>  device buffer in frames (default 256)\n"
      "  --audio-file <f>    WAV output of --audio wav; with sdl, a copy of what the card plays\n"
      "  --audio-in-file <f> play a WAV (16-bit, 44.1 kHz) into the input instead of capturing\n"
      "  --list-audio-devices  print the sound cards and exit\n"
      "  --midi <backend>    alsa (Linux default), coremidi (macOS default), virtual ([midi] virtual_devices) or none\n"
      "  --dump-frame <file> on exit, save the last screen as a PPM image\n"
      "  --log <file>        also append the log to a file\n"
      "  --log-level <l>     debug, info, warn or error\n"
      "  --set <s.k=v>       write key k of section [s] into polypi.ini (comments kept) and exit;\n"
      "                      several allowed, e.g. --set audio.device=hdmi (setup scripts)\n"
      "  --set-default <s.k=v>  the same, only if the key is missing or empty\n"
      "  --help\n",
      argv0);
}

bool parseLogLevel(const std::string& s, LogLevel& out)
{
    if (s == "debug") out = LogLevel::kDebug;
    else if (s == "info") out = LogLevel::kInfo;
    else if (s == "warn") out = LogLevel::kWarn;
    else if (s == "error") out = LogLevel::kError;
    else return false;
    return true;
}

// "1600x960" -> 1600, 960
bool parseSize(const std::string& s, int& w, int& h)
{
    int a = 0, b = 0;
    char x = 0;
    if (std::sscanf(s.c_str(), "%d%c%d", &a, &x, &b) != 3 || (x != 'x' && x != 'X') || a <= 0 || b <= 0)
        return false;
    w = a;
    h = b;
    return true;
}

// on/off/auto -> 1/0/-1
bool parseTriState(const std::string& s, int& out)
{
    if (s == "on" || s == "yes" || s == "true" || s == "1") out = 1;
    else if (s == "off" || s == "no" || s == "false" || s == "0") out = 0;
    else if (s == "auto" || s.empty()) out = -1;
    else return false;
    return true;
}

// "auto" -> -1, "off" -> 0, else the number
int parsePriority(const std::string& s)
{
    return s == "auto" ? -1 : (s == "off" ? 0 : std::atoi(s.c_str()));
}

// The SD card directory: --sd, else [storage] root, else FileSystemImpl::defaultRoot() (~/PolyPI),
// which is created if missing. Relative paths: --sd from the current directory, the ini's from home.
// An explicit directory is not created: a missing one (USB stick not mounted yet) is "no card".
std::string resolveSdRoot(const Args& args, const PortConfig& config)
{
    std::string root;
    std::string base;
    if (!args.sdRoot.empty())
    {
        root = expandUser(args.sdRoot);
        char cwd[4096];
        if (::getcwd(cwd, sizeof(cwd)) != nullptr)
            base = cwd;
    }
    else
    {
        root = config.getPath("storage", "root");
        base = homeDir();
    }
    if (root.empty())
    {
        root = FileSystemImpl::defaultRoot();
        if (!makeDirs(root))
            PLOG_E(kTag, "cannot create the SD card directory %s", root.c_str());
        return root;
    }
    if (root[0] != '/' && !base.empty())
        root = base + "/" + root;
    return root;
}

// [video], overridden by the command line.
bool resolveVideo(const Args& args, const PortConfig& config, SdlVideo::Options& video)
{
    std::string fit = args.fit.empty() ? config.getString("video", "fit", "letterbox") : args.fit;
    std::string filter = args.filter.empty() ? config.getString("video", "filter", "pixelart") : args.filter;
    std::string size = args.window.empty() ? config.getString("video", "window", "1600x960") : args.window;
    std::string fullscreen = config.getString("video", "fullscreen", "auto");
    std::string vsync = config.getString("video", "vsync", "on");
    std::string backlight = config.getString("video", "backlight", "on");
    int vs = 1, bl = 1;
    video.driver = args.driver.empty() ? config.getString("video", "driver", "") : args.driver;
    if (!parseFitMode(fit, video.fit))
    {
        PLOG_E(kTag, "unknown fit mode '%s' (letterbox, integer or stretch)", fit.c_str());
        return false;
    }
    if (!parseScaleFilter(filter, video.filter))
    {
        PLOG_E(kTag, "unknown filter '%s' (pixelart, nearest or linear)", filter.c_str());
        return false;
    }
    if (!parseSize(size, video.windowWidth, video.windowHeight))
    {
        PLOG_E(kTag, "bad window size '%s' (WxH, e.g. 1600x960)", size.c_str());
        return false;
    }
    if (!parseTriState(fullscreen, video.fullscreen) || !parseTriState(vsync, vs) || !parseTriState(backlight, bl))
    {
        PLOG_E(kTag, "[video] fullscreen/vsync/backlight: on, off or auto");
        return false;
    }
    if (args.fullscreen != -2)
        video.fullscreen = args.fullscreen;
    video.vsync = vs != 0;
    video.applyBacklight = bl != 0;
    return true;
}

// [audio], overridden by the command line. In a desktop session the devices come from desktop_device /
// desktop_input_device (empty: the sound server's default), on the console from device / input_device.
bool resolveAudio(const Args& args, const PortConfig& config, bool desktop, SdlAudio::Options& sdl,
                  AudioRenderer::Options& render)
{
    sdl.sdlDriver = config.getString("audio", "sdl_driver", "");
    sdl.deviceKey = desktop ? "desktop_device" : "device";
    sdl.inputDeviceKey = desktop ? "desktop_input_device" : "input_device";
    sdl.device = args.audioDevice.empty() ? config.getString("audio", sdl.deviceKey.c_str(), "") : args.audioDevice;
    sdl.inputDevice =
      args.audioInputDevice.empty() ? config.getString("audio", sdl.inputDeviceKey.c_str(), "") : args.audioInputDevice;
    int in = 1;
    if (!parseTriState(config.getString("audio", "input", "on"), in) || in < 0)
    {
        PLOG_E(kTag, "[audio] input: on or off");
        return false;
    }
    sdl.input = (args.audioInput != -2 ? args.audioInput : in) != 0;
    const int buffer = args.audioBuffer > 0 ? args.audioBuffer : static_cast<int>(config.getInt("audio", "buffer", 256));
    if (buffer < 32 || buffer > 4096)
    {
        PLOG_E(kTag, "audio buffer %d out of range (32..4096 frames)", buffer);
        return false;
    }
    sdl.bufferFrames = render.bufferFrames = buffer;
    render.rtPriority = parsePriority(config.getString("audio", "rt_priority", "auto"));
    sdl.rtPriority = render.rtPriority;
    render.pinCore = static_cast<int>(config.getInt("audio", "pin_core", -1));
    return true;
}

// [pads]: where the pad grid goes, its opacity and autohide (seconds without pad keys).
bool resolvePads(const Args& args, const PortConfig& config, PadOverlayOptions& pads)
{
    const std::string mode = args.padsOverlay.empty() ? config.getString("pads", "overlay", "top") : args.padsOverlay;
    if (!parsePadOverlay(mode, pads.mode))
    {
        PLOG_E(kTag, "unknown pads overlay '%s' (bottom, top, side or off)", mode.c_str());
        return false;
    }
    std::string opacity = config.getString("pads", "opacity", "35%");
    double op = std::atof(opacity.c_str());
    if (!opacity.empty() && opacity.back() == '%')
        op /= 100.0;
    else if (op > 1.0)
        op /= 100.0; // "35" means 35%
    pads.opacity = static_cast<float>(std::clamp(op, 0.05, 1.0));
    pads.autohideMs = static_cast<int>(std::max(0.0, std::atof(config.getString("pads", "autohide", "0").c_str())) * 1000);
    return true;
}
} // namespace

bool parseArgs(int argc, char** argv, Args& args)
{
    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];
        auto value = [&](std::string& out) {
            if (i + 1 >= argc)
            {
                std::fprintf(stderr, "%s needs a value\n", a.c_str());
                return false;
            }
            out = argv[++i];
            return true;
        };
        auto number = [&](auto& out, auto convert) {
            std::string n;
            if (!value(n))
                return false;
            out = convert(n.c_str());
            return true;
        };
        if (a == "--help" || a == "-h")
        {
            printUsage(argv[0]);
            std::exit(0);
        }
        else if (a == "--config") { if (!value(args.configPath)) return false; }
        else if (a == "--sd") { if (!value(args.sdRoot)) return false; }
        else if (a == "--log") { if (!value(args.logFile)) return false; }
        else if (a == "--log-level") { if (!value(args.logLevel)) return false; }
        else if (a == "--display") { if (!value(args.display)) return false; }
        else if (a == "--audio") { if (!value(args.audio)) return false; }
        else if (a == "--dump-frame") { if (!value(args.dumpFrame)) return false; }
        else if (a == "--screenshot") { if (!value(args.screenshot)) return false; }
        else if (a == "--fit") { if (!value(args.fit)) return false; }
        else if (a == "--filter") { if (!value(args.filter)) return false; }
        else if (a == "--driver") { if (!value(args.driver)) return false; }
        else if (a == "--window") { if (!value(args.window)) return false; }
        else if (a == "--fullscreen") args.fullscreen = 1;
        else if (a == "--windowed") args.fullscreen = 0;
        else if (a == "--debug-areas") args.debugAreas = true;
        else if (a == "--keys-script") { if (!value(args.keysScript)) return false; }
        else if (a == "--script-out") { if (!value(args.scriptOut)) return false; }
        else if (a == "--print-keymap") args.printKeymap = true;
        else if (a == "--pads-overlay") { if (!value(args.padsOverlay)) return false; }
        else if (a == "--audio-device") { if (!value(args.audioDevice)) return false; }
        else if (a == "--audio-input-device") { if (!value(args.audioInputDevice)) return false; }
        else if (a == "--audio-file") { if (!value(args.audioFile)) return false; }
        else if (a == "--audio-in-file") { if (!value(args.audioInFile)) return false; }
        else if (a == "--midi") { if (!value(args.midi)) return false; }
        else if (a == "--audio-input") args.audioInput = 1;
        else if (a == "--no-audio-input") args.audioInput = 0;
        else if (a == "--list-audio-devices") args.listAudioDevices = true;
        else if (a == "--set")
        {
            std::string kv;
            if (!value(kv))
                return false;
            args.configSets.push_back(kv);
        }
        else if (a == "--set-default")
        {
            std::string kv;
            if (!value(kv))
                return false;
            args.configDefaults.push_back(kv);
        }
        else if (a == "--render-threads") { if (!number(args.renderThreads, std::atoi)) return false; }
        else if (a == "--audio-buffer") { if (!number(args.audioBuffer, std::atoi)) return false; }
        else if (a == "--seconds") { if (!number(args.seconds, std::atof)) return false; }
        else
        {
            std::fprintf(stderr, "unknown option %s (see --help)\n", a.c_str());
            return false;
        }
    }
    return true;
}

int applyConfigSets(const Args& args, PortConfig& config)
{
    std::vector<std::pair<std::string, bool>> all; // (s.k=v, only if missing)
    for (const std::string& kv : args.configSets)
        all.emplace_back(kv, false);
    for (const std::string& kv : args.configDefaults)
        all.emplace_back(kv, true);
    for (const auto& [kv, onlyMissing] : all)
    {
        const size_t dot = kv.find('.'), eq = kv.find('=');
        if (dot == std::string::npos || eq == std::string::npos || dot > eq)
        {
            std::fprintf(stderr, "--set %s: expected section.key=value\n", kv.c_str());
            return kExitError;
        }
        const std::string section = kv.substr(0, dot), key = kv.substr(dot + 1, eq - dot - 1);
        if (onlyMissing && !config.getString(section.c_str(), key.c_str(), "").empty())
            continue;
        if (!config.set(section.c_str(), key.c_str(), kv.substr(eq + 1)))
        {
            std::fprintf(stderr, "--set %s: cannot save %s\n", kv.c_str(), config.path().c_str());
            return kExitError;
        }
    }
    std::printf("%s\n", config.path().c_str());
    return 0;
}

void resolveLog(const Args& args, const PortConfig& config, Settings& settings)
{
    const std::string level = args.logLevel.empty() ? config.getString("log", "level", "info") : args.logLevel;
    if (!parseLogLevel(level, settings.logLevel))
        PLOG_W(kTag, "unknown log level '%s'", level.c_str());
    settings.logFile = args.logFile.empty() ? config.getPath("log", "file") : expandUser(args.logFile);
#ifdef __APPLE__
    // Started from the Finder (the macOS app): no terminal to read stderr, so keep a log file.
    if (settings.logFile.empty() && !::isatty(STDERR_FILENO))
        settings.logFile = homeDir() + "/Library/Logs/PolyPI.log";
#endif
}

bool desktopSession(const std::string& videoDriver)
{
#ifdef __linux__
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    const char* x11 = std::getenv("DISPLAY");
    if ((wayland == nullptr || *wayland == '\0') && (x11 == nullptr || *x11 == '\0'))
        return false;
    return videoDriver != "kmsdrm" && videoDriver != "offscreen" && videoDriver != "dummy";
#else
    (void)videoDriver;
    return false;
#endif
}

bool resolveSettings(const Args& args, const PortConfig& config, Settings& s)
{
    s.display = args.display.empty() ? config.getString("video", "display", "sdl") : args.display;
    s.audio = args.audio.empty() ? config.getString("audio", "driver", "sdl") : args.audio;
    s.sdRoot = resolveSdRoot(args, config);
    s.window = s.display == "sdl";
    if (s.display == "sdl" || s.display == "ft81x")
        s.platform.display = PlatformImpl::DisplayKind::kFt81x;
    else if (s.display == "null")
        s.platform.display = PlatformImpl::DisplayKind::kNull;
    else
    {
        PLOG_E(kTag, "unknown display '%s' (sdl, ft81x or null)", s.display.c_str());
        return false;
    }
    if (!resolveVideo(args, config, s.video))
        return false;
    s.desktop = desktopSession(s.video.driver);
    if (!resolveAudio(args, config, s.desktop, s.sdlAudio, s.render))
        return false;
    if (s.window && !resolvePads(args, config, s.pads))
        return false;
    if (!args.keysScript.empty() && !s.window)
    {
        PLOG_E(kTag, "--keys-script needs --display sdl (--driver offscreen runs it without a window)");
        return false;
    }
    if (!args.screenshot.empty() && !s.window)
    {
        PLOG_E(kTag, "--screenshot needs --display sdl (use --dump-frame without a window)");
        return false;
    }
    if (s.audio != "sdl" && s.audio != "wav" && s.audio != "null" && s.audio != "none")
    {
        PLOG_E(kTag, "unknown audio driver '%s' (sdl, wav, null or none)", s.audio.c_str());
        return false;
    }
    if (s.audio == "wav" && args.audioFile.empty())
    {
        PLOG_E(kTag, "--audio wav needs --audio-file <out.wav>");
        return false;
    }
    s.platform.renderThreads =
      args.renderThreads > 0 ? args.renderThreads : static_cast<int>(config.getInt("video", "render_threads", 1));
    s.platform.configBinPath = stateDir(config) + "/config.bin";
    s.platform.sdRoot = s.sdRoot;
    return true;
}
} // namespace polypi
