#include "platform/PlatformImpl.h"

#include "platform/Log.h"
#include "native/NativePlugins.h"
#include "plugins/BundledPlugins.h"

#include <cstdlib>

#ifndef POLYPI_BUILD_ID
#define POLYPI_BUILD_ID "polypi"
#endif

// Input handlers of the firmware (core/source/mtActions.cpp), wired up by the platform as in
// platforms/imx/source/hardware.cpp.
void onPotChange(uint8_t n, int16_t value);
void onButtonPush(uint8_t n);
void onButtonRelease(uint8_t n);
void onButtonHold(uint8_t n);
void onPadPush(uint8_t n);
void onPadRelease(uint8_t n);
void onPadHold(uint8_t n);

namespace
{
const char* kTag = "platform";
}

PlatformImpl::PlatformImpl(const Options& options)
    : configBinPath(options.configBinPath), sdRoot(options.sdRoot),
      pluginsDir(options.pluginsDir.value_or(polypi::bundledPluginsDir()))
{
    systemInfo.buildId = POLYPI_BUILD_ID;

    if (options.display == DisplayKind::kFt81x)
    {
        chip = std::make_unique<ft81x::Emulator>();
        chip->setRenderThreads(options.renderThreads);
        ft81xDriver.emplace(*chip);
        displayDriver = &*ft81xDriver;
    }
    else
    {
        displayDriver = &nullDriver;
    }
}

PlatformImpl::~PlatformImpl()
{
    shutdown();
}

void PlatformImpl::init()
{
    uartMidi.init();
    configManager.init(configBinPath);
    PLOG_I(kTag, "firmware config: %s", configManager.path().c_str());
    fileSystem.setMountedHook(
      [this](FileSystemImpl& fs)
      {
          polypi::installBundledPlugins(fs, pluginsDir);
          polypi::installNativeEffectStubs(fs);
      });
    fileSystem.init(sdRoot);

    buttons.setActionCallback(SwitchGroup::kPress, onButtonPush);
    buttons.setActionCallback(SwitchGroup::kRelease, onButtonRelease);
    buttons.setActionCallback(SwitchGroup::kHold, onButtonHold);
    pads.setActionCallback(SwitchGroup::kPress, onPadPush);
    pads.setActionCallback(SwitchGroup::kRelease, onPadRelease);
    pads.setActionCallback(SwitchGroup::kHold, onPadHold);
    encoder.setChangeCallback(onPotChange);
}

void PlatformImpl::update()
{
    usb.update();
    fileSystem.update();
    midiRouter.update();
    // updateHardware() on i.MX: hold events and the encoder's 100 ms window.
    const uint32_t now = timer.millis();
    buttons.update(now);
    pads.update(now);
    encoder.update(now);
}

void PlatformImpl::shutdown()
{
    timer.shutdown();
    midiRouter.update(); // unsaved [midi] changes (main thread)
    midiRouter.stop();
}

uint32_t PlatformImpl::displayFrames() const
{
    return chip ? chip->frameNumber() : nullDriver.frameCount();
}

void PlatformImpl::exitProgram(int code, const char* reason)
{
    displayDriver->setPowerState(false);
    if (exitHandler != nullptr)
        exitHandler(code, reason);
    // No handler (or it returned): stop our own threads and leave.
    PLOG_I(kTag, "exit (%d): %s", code, reason);
    shutdown();
    polypi::logClose();
    std::_Exit(code);
}

void PlatformImpl::setPowerMode(bool mode)
{
    if (!mode)
        exitProgram(polypi::kExitPowerOff, "power off");
}

void PlatformImpl::resetMCU()
{
    exitProgram(polypi::kExitReset, "reset requested");
}

void PlatformImpl::runBootloader(char* fileName)
{
    PLOG_W(kTag, "firmware update (%s) is not supported on PolyPI", fileName ? fileName : "?");
    exitProgram(polypi::kExitBootloader, "bootloader requested");
}
