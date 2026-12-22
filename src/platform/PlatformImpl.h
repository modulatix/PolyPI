// Platform for Raspberry Pi / Linux (and macOS for development): the firmware's hardware boundary
// (core/include/Platform.h). See docs/architecture.md.
#pragma once

#include "platform/ConfigManagerImpl.h"
#include "platform/CrcCalculatorImpl.h"
#include "platform/DisplayDriverNull.h"
#include "storage/FileSystemImpl.h"
#include "input/InputDevices.h"
#include "midi/MidiPorts.h"
#include "midi/MidiRouter.h"
#include "Platform.h"
#include "platform/Sgtl5000Impl.h"
#include "platform/StubDevices.h"
#include "platform/TimerImpl.h"

#include "ft81x/DisplayDriverFt81x.h"
#include "ft81x/Emulator.h"

#include <memory>
#include <optional>
#include <string>

namespace polypi
{
class PortConfig;

// Exit codes of polypi when the firmware ends the program.
enum ExitCode : int
{
    kExitPowerOff = 0,   // Platform::setPowerMode(false)
    kExitError = 1,
    kExitReset = 3,      // Platform::resetMCU(): a supervisor (systemd) may restart us
    kExitBootloader = 4, // Platform::runBootloader(): firmware update requested (not supported)
};
} // namespace polypi

class PlatformImpl final : public Platform
{
  public:
    enum class DisplayKind
    {
        kNull,
        kFt81x
    };

    struct Options
    {
        DisplayKind display = DisplayKind::kFt81x;
        int renderThreads = 1;
        std::string configBinPath; // firmware config (ConfigManager)
        std::string sdRoot;        // directory that plays the SD card (FileSystemImpl)
        // PolyPI's own plugin files, put on the card (BundledPlugins.h). Not set: looked up next to the program.
        std::optional<std::string> pluginsDir;
    };

    // Called (once) when the firmware powers off / resets: must stop the program's threads and not
    // return (the device's code does not expect these calls to return).
    using ExitHandler = void (*)(int exitCode, const char* reason);

    explicit PlatformImpl(const Options& options);
    ~PlatformImpl();

    void init();
    void update();
    void setExitHandler(ExitHandler handler) { exitHandler = handler; }
    // Stops the platform's own threads (MIDI clock timer, MIDI router).
    void shutdown();

    // --- Platform
    void setPowerMode(bool mode) override;
    void resetMCU() override;
    void runBootloader(char* fileName) override;
    void setPowerButtonCallback(PowerButtonCallback callback) override { powerButtonCallback = callback; }
    bool getPowerButtonState() override { return true; }
    bool readForceStartUp() override { return false; }

    Sgtl5000* getCodecAudio() override { return &codec; }
    Radio* getRadio() override { return &radio; }
    SwitchGroup* getButtons() override { return &buttons; }
    SwitchGroup* getPads() override { return &pads; }
    Leds* getLeds() override { return &leds; }
    Battery* getBattery() override { return &battery; }
    Timer* getTimer() override { return &timer; }
    Encoder* getEncoder() override { return &encoder; }
    DisplayDriver* getDisplayDriver() override { return displayDriver; }
    UsbAudio* getUsbAudio() override { return &usbAudio; }
    UartMidi* getUartMidi() override { return &uartMidi; }
    UsbMidi* getUsbMidi() override { return &usbMidi; }
    ConfigManager* getConfigManager() override { return &configManager; }
    FileSystem* getFileSystem() override { return &fileSystem; }
    CrcCalculator* getCrcCalculator() override { return &crcCalculator; }
    SystemInfo* getSystemInfo() override { return &systemInfo; }
    Usb* getUsb() override { return &usb; }

    // --- for the front end
    PowerButtonCallback getPowerButtonCallback() const { return powerButtonCallback; }
    SwitchGroupImpl& buttonsImpl() { return buttons; }
    SwitchGroupImpl& padsImpl() { return pads; }
    Sgtl5000Impl& codecImpl() { return codec; }
    LedsImpl& ledsImpl() { return leds; }
    EncoderImpl& encoderImpl() { return encoder; }
    TimerImpl& timerImpl() { return timer; }
    // MIDI devices and routing: main.cpp loads [midi] and starts it with a backend.
    polypi::midi::Router& midi() { return midiRouter; }
    // The SD card directory: setRoot() switches cards at run time (port settings menu).
    FileSystemImpl& fileSystemImpl() { return fileSystem; }
    // The emulated screen chip; null with DisplayKind::kNull.
    ft81x::Emulator* displayChip() { return chip.get(); }
    // Frames the firmware has swapped so far.
    uint32_t displayFrames() const;

    // Audio-out mute driven by the firmware (startup/shutdown/export), see hardware.cpp on i.MX.
    void setAudioOutEnabled(bool enabled) { audioOutEnabled = enabled; }
    bool isAudioOutEnabled() const { return audioOutEnabled; }

  private:
    [[noreturn]] void exitProgram(int code, const char* reason);

    TimerImpl timer;
    CrcCalculatorImpl crcCalculator;
    ConfigManagerImpl configManager;
    FileSystemImpl fileSystem;
    Sgtl5000Impl codec;
    RadioStub radio;
    SwitchGroupImpl buttons;
    SwitchGroupImpl pads;
    LedsImpl leds;
    BatteryStub battery;
    EncoderImpl encoder;
    UsbAudioStub usbAudio;
    polypi::midi::Router midiRouter; // before the ports that use it
    polypi::midi::RoutedUsbMidi usbMidi{ midiRouter };
    polypi::midi::RoutedUartMidi uartMidi{ midiRouter };
    UsbStub usb;

    std::unique_ptr<ft81x::Emulator> chip;
    // final: DisplayDriver has no virtual destructor, and this one is destroyed by its exact type.
    struct Ft81xDriver final : DisplayDriverFt81x
    {
        using DisplayDriverFt81x::DisplayDriverFt81x;
    };
    std::optional<Ft81xDriver> ft81xDriver;
    DisplayDriverNull nullDriver;
    DisplayDriver* displayDriver = nullptr;

    PowerButtonCallback powerButtonCallback = nullptr;
    ExitHandler exitHandler = nullptr;
    std::atomic<bool> audioOutEnabled{ true };
    SystemInfo systemInfo;
    std::string configBinPath;
    std::string sdRoot;
    std::string pluginsDir;
};
