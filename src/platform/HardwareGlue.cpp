// Free functions the firmware core expects from its platform besides Platform.h (on i.MX:
// platforms/imx/source/{interruptsControl,hardware}.cpp and the log hooks in PlatformTrackerIMX.cpp).
#include "platform/HardwareGlue.h"

#include "platform/Log.h"
#include "platform/PlatformImpl.h"
#include "polypi_irq.h"

#include <cstdarg>

namespace
{
PlatformImpl* gluePlatform = nullptr;

// Depth of disableAudioInterrupt() on this thread. The device's version tolerates an enable without
// a matching disable (it only counts down to zero); a mutex does not, so keep count per thread.
thread_local int audioIrqDisableDepth = 0;
} // namespace

namespace polypi
{
void setGluePlatform(PlatformImpl* platform)
{
    gluePlatform = platform;
}
} // namespace polypi

// ---- interruptsControl: "the audio interrupt" is the audio thread, which runs
// Tracker::updateAudioBuffers() under polypi::globalInterruptLock(). Holding that lock keeps it out.
void disableAudioInterrupt()
{
    polypi::globalInterruptLock().lock();
    ++audioIrqDisableDepth;
}

void enableAudioInterrupt()
{
    if (audioIrqDisableDepth > 0)
    {
        --audioIrqDisableDepth;
        polypi::globalInterruptLock().unlock();
    }
}

// ---- audio-out mute (startup, shutdown, export)
void muteAudioOutByKey()
{
    if (gluePlatform != nullptr)
        gluePlatform->setAudioOutEnabled(false);
    // Barrier: wait until a block the render thread may be in has finished. The exporter sets
    // AudioStream::renderMode right before this call and then runs the audio graph on the main thread
    // (artificial_isr); on the MCU the interrupt cannot be in the middle of a block at that point, here
    // the render thread could be. After the barrier it sees renderMode and leaves the graph alone.
    polypi::globalInterruptLock().lock();
    polypi::globalInterruptLock().unlock();
}

void unmuteAudioOutByKey()
{
    if (gluePlatform != nullptr)
        gluePlatform->setAudioOutEnabled(true);
}

uint8_t isAudioOutMuted()
{
    return gluePlatform != nullptr && !gluePlatform->isAudioOutEnabled();
}

// ---- firmware log (LOG/LOGF in core/source/log.h, compiled in with ENABLE_LOG)
void _debuglog(const char* msg)
{
    polypi::logf(polypi::LogLevel::kInfo, "tracker", "%s", msg);
}

void _debuglogf(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    polypi::logv(polypi::LogLevel::kInfo, "tracker", format, args);
    va_end(args);
}
