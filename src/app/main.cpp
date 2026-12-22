// polypi: Polyend Tracker CE firmware as a Linux/macOS program.
//
// Boots the firmware the way platforms/imx/source/PlatformTrackerIMX.cpp does (start display,
// platform init, Tracker::init) and runs its main loop on the main thread: SDL events,
// Tracker::update(), presenting the emulated screen, keyboard control. Audio runs in its own render
// thread (AudioOutput). --display ft81x / null run without a window.
//
//   Options.*      command line + polypi.ini -> Settings
//   Startup.*      MIDI start, screen dump
//   AudioOutput.*  where the sound goes
//   LoopStats.*    the 10 s report of the main loop
#include "app/AudioOutput.h"
#include "app/LoopStats.h"
#include "app/Options.h"
#include "app/Startup.h"
#include "config/PortConfig.h"
#include "frontend/KeyScript.h"
#include "frontend/SdlInput.h"
#include "frontend/SdlVideo.h"
#include "frontend/menu/PortMenuPages.h"
#include "input/Keymap.h"
#include "platform/HardwareGlue.h"
#include "platform/Log.h"
#include "platform/PlatformImpl.h"
#include "storage/CardSeed.h"
#include "Tracker.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>

namespace
{
const char* kTag = "main";

std::atomic<bool> quitRequested{ false };
int quitSignal = 0;

void onSignal(int sig)
{
    quitSignal = sig;
    quitRequested = true;
}

// State the exit paths need (the firmware may end the program from inside Tracker::update()).
PlatformImpl* gPlatform = nullptr;
polypi::SdlVideo* gVideo = nullptr;
polypi::AudioOutput* gAudio = nullptr;
std::string gDumpFramePath;

void onFirmwareExit(int code, const char* reason)
{
    // Called from inside the firmware (possibly holding the interrupt lock): do not wait for other
    // threads, just leave. Files the firmware wrote are already closed/synced.
    PLOG_I(kTag, "firmware ended the program: %s (exit code %d)", reason, code);
    if (gPlatform != nullptr && !gDumpFramePath.empty())
        polypi::dumpFrame(*gPlatform, gDumpFramePath);
    if (gAudio != nullptr)
        gAudio->closeFiles();
    if (gPlatform != nullptr)
        gPlatform->midi().stop(); // notes still sounding on the synths: all off
    if (gVideo != nullptr)
        gVideo->shutdown(); // main thread (inside Tracker::update): give the console/KMS back cleanly
    polypi::logClose();
    std::_Exit(code);
}

// --debug-areas: tint the free areas around the screen.
void tintFreeAreas(SDL_Renderer* r, const polypi::FrameLayout& layout)
{
    const uint8_t tint[4][3] = { { 60, 20, 20 }, { 20, 60, 20 }, { 20, 20, 60 }, { 60, 60, 20 } };
    const SDL_FRect areas[4] = { layout.left, layout.right, layout.top, layout.bottom };
    for (int i = 0; i < 4; ++i)
    {
        SDL_SetRenderDrawColor(r, tint[i][0], tint[i][1], tint[i][2], 255);
        SDL_RenderFillRect(r, &areas[i]);
    }
}
} // namespace

int main(int argc, char** argv)
{
    polypi::Args args;
    if (!polypi::parseArgs(argc, argv, args))
        return polypi::kExitError;

    static polypi::PortConfig config;
    if (!config.load(args.configPath))
        return polypi::kExitError;
    if (!args.configSets.empty() || !args.configDefaults.empty())
        return polypi::applyConfigSets(args, config);

    // ---- keyboard layout ([keys])
    static polypi::Keymap keymap;
    const int keyProblems = keymap.load(config);
    if (args.printKeymap)
    {
        std::printf("| action | keys | what |\n|---|---|---|\n");
        for (const polypi::ActionInfo& a : polypi::Keymap::actions())
            std::printf("| `%s` | %s | %s |\n", a.name, keymap.keysText(a.action, ", ").c_str(), a.description);
        return keyProblems == 0 ? 0 : polypi::kExitError;
    }

    // ---- log, then everything else from the command line and polypi.ini
    polypi::Settings settings;
    polypi::resolveLog(args, config, settings);
    polypi::logSetLevel(settings.logLevel);
    if (!settings.logFile.empty())
    {
        polypi::makeDirs(polypi::parentDir(settings.logFile));
        if (!polypi::logOpenFile(settings.logFile))
            PLOG_E(kTag, "cannot open log file %s", settings.logFile.c_str());
    }
    PLOG_I(kTag, "PolyPI %s, Tracker firmware %s %d.%d.%d", POLYPI_BUILD_ID, FW_EDITION_NAME, FW_VER_MAJOR,
           FW_VER_MINOR, FW_VER_PATCH);
    if (!polypi::resolveSettings(args, config, settings))
        return polypi::kExitError;
    if (args.listAudioDevices)
    {
        polypi::SdlAudio::listDevices(settings.sdlAudio);
        return 0;
    }
    gDumpFramePath = args.dumpFrame;
    // A program that carries the stock card content (the macOS app: Contents/Resources/sd-card; the Debian
    // package: /usr/share/polypi/sd-card) puts it on the card before the firmware mounts it, so a new card
    // works from the first start.
    if (const char* base = SDL_GetBasePath())
    {
        const std::string stock = polypi::stockCardDir(base);
        if (!stock.empty())
            polypi::seedCard(stock, settings.sdRoot);
    }
    PLOG_I(kTag, "display: %s, audio: %s, SD card: %s", settings.display.c_str(), settings.audio.c_str(),
           settings.sdRoot.c_str());

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    // ---- boot, in the order of PlatformTrackerIMX.cpp
    static PlatformImpl platform(settings.platform); // static: the firmware keeps pointers to it until the end
    gPlatform = &platform;
    platform.setExitHandler(onFirmwareExit);
    polypi::setGluePlatform(&platform);

    if (!polypi::startMidi(platform, config, args.midi))
        return polypi::kExitError;

    Tracker* tracker = Tracker::getInstance();
    const auto bootStart = std::chrono::steady_clock::now();
    if (auto startDisplay = tracker->getStartDisplayFunc())
        startDisplay(&platform);
    platform.init();
    tracker->init(&platform);
    PLOG_I(kTag, "Tracker::init() done in %.0f ms",
           std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - bootStart).count());

    // ---- window: opens after the firmware's boot, the start screen is already rendered by then
    static polypi::SdlVideo video;
    ft81x::Emulator* chip = platform.displayChip();
    if (settings.window)
    {
        if (!video.init(settings.video))
            return polypi::kExitError;
        gVideo = &video;
        if (args.debugAreas)
            video.setOverlay(tintFreeAreas);
    }

    // ---- keyboard: keys -> buttons/pads/encoder, overlay around the screen, port menu (F12)
    static std::unique_ptr<polypi::SdlInput> input;
    polypi::KeyScript script;
    bool scripted = false;
    polypi::PortMenuContext* menu = nullptr;
    if (settings.window)
    {
        input = std::make_unique<polypi::SdlInput>(platform, keymap);
        input->setPadOverlay(settings.pads);
        PLOG_I(kTag, "pad grid: %s, opacity %.0f%%, autohide %s", polypi::toString(settings.pads.mode),
               settings.pads.opacity * 100.0,
               settings.pads.autohideMs > 0 ? (std::to_string(settings.pads.autohideMs / 1000.0).substr(0, 4) + " s").c_str()
                                            : "off");
        if (!args.debugAreas)
            input->attach(video);
        else
            video.setEventHandler([](const SDL_Event& e) { input->handleEvent(e); });

        static polypi::PortMenuContext menuContext{ config, platform, video, *input };
        menuContext.sdFromCommandLine = !args.sdRoot.empty();
        menuContext.audio.driver = settings.audio;
        menuContext.audio.sdlDriver = settings.sdlAudio.sdlDriver;
        menuContext.audio.device = settings.sdlAudio.device;
        menuContext.audio.inputDevice = settings.sdlAudio.inputDevice;
        menuContext.audio.deviceKey = settings.sdlAudio.deviceKey;
        menuContext.audio.inputDeviceKey = settings.sdlAudio.inputDeviceKey;
        menuContext.audio.desktop = settings.desktop;
        menuContext.audio.input = settings.sdlAudio.input;
        menuContext.audio.buffer = settings.sdlAudio.bufferFrames;
        menuContext.fullscreenAtStart = config.getString("video", "fullscreen", "auto");
        polypi::addStandardPages(input->portMenu(), menuContext);
        menu = &menuContext;

        if (!args.keysScript.empty())
        {
            if (!script.load(args.keysScript, args.scriptOut))
                return polypi::kExitError;
            script.setHooks({ [chip](const std::string& path) { return video.saveScreenshot(*chip, path); },
                              [](const std::string& path) { return polypi::dumpFrame(*gPlatform, path); } });
            scripted = true;
            input->setIgnoreFocus(true);
        }
    }

    // ---- audio: the render thread is the device's I2S interrupt
    static polypi::AudioOutput audio;
    if (!audio.start(tracker, &platform,
                     { settings.audio, settings.sdlAudio, settings.render, args.audioFile, args.audioInFile }))
        return polypi::kExitError;
    gAudio = &audio;
    if (menu != nullptr)
        menu->audio.deviceBuffer = audio.bufferFrames();

    // ---- main loop
    using Clock = polypi::LoopStats::Clock;
    polypi::LoopStats stats(platform, chip, video, audio, settings.platform.renderThreads);
    int exitCode = 0;
    while (!quitRequested.load())
    {
        if (scripted && !script.step(platform.timerImpl().millis(), video.window()))
        {
            PLOG_I(kTag, "key script finished (%d failures)", script.failures());
            exitCode = script.failures() == 0 ? 0 : polypi::kExitError;
            break;
        }
        if (settings.window && !video.pollEvents())
        {
            PLOG_I(kTag, "quit requested from the window");
            break;
        }
        if (input)
        {
            input->update();
            if (input->quitRequested())
            {
                PLOG_I(kTag, "quit key");
                break;
            }
        }
        const auto t0 = Clock::now();
        platform.update();
        tracker->update();
        const auto t1 = Clock::now();
        stats.updated(t0, t1);
        // The firmware swaps only when its screen changes, so this presents (and waits for vsync)
        // only then; otherwise the loop spins like on the device, with a short sleep below.
        const auto p0 = Clock::now();
        const bool presented = settings.window && video.present(*chip);
        if (presented)
            stats.presented(std::chrono::duration<double, std::milli>(Clock::now() - p0).count());
        stats.maybeReport(t1);
        if (args.seconds > 0 && stats.secondsRunning(t1) >= args.seconds)
            break;
        // The device spins; here, don't burn a whole core when there was nothing to show.
        if (!presented)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    // ---- shutdown
    if (quitSignal != 0)
        PLOG_I(kTag, "signal %d: stopping", quitSignal);
    audio.stop();
    platform.shutdown();
    if (!args.dumpFrame.empty())
        polypi::dumpFrame(platform, args.dumpFrame);
    if (settings.window && !args.screenshot.empty())
        video.saveScreenshot(*chip, args.screenshot);
    video.shutdown();
    PLOG_I(kTag, "stopped after %.1f s, %llu loop iterations, %u screen frames", stats.secondsRunning(Clock::now()),
           static_cast<unsigned long long>(stats.iterations()), platform.displayFrames());
    polypi::logClose();
    // Skip static destructors: the firmware's globals were never meant to be torn down.
    std::fflush(nullptr);
    std::_Exit(exitCode);
}
