#include "app/LoopStats.h"

#include "app/AudioOutput.h"
#include "polypi_irq.h"
#include "frontend/SdlVideo.h"
#include "platform/Log.h"
#include "platform/PlatformImpl.h"

#include <algorithm>

namespace polypi
{
namespace
{
const char* kTag = "main";
}

LoopStats::LoopStats(PlatformImpl& platform, ft81x::Emulator* chip, SdlVideo& video, AudioOutput& audio,
                     int renderThreads)
  : platform(platform), chip(chip), video(video), audio(audio), renderThreads(renderThreads)
{
    lastFrames = platform.displayFrames();
    lastRenders = chip ? chip->stats().renders : 0;
}

void LoopStats::updated(Clock::time_point t0, Clock::time_point t1)
{
    maxUpdateMs = std::max(maxUpdateMs, std::chrono::duration<double, std::milli>(t1 - t0).count());
    ++iterations_;
    if (chip && chip->stats().renders != lastRenders)
    {
        const auto& st = chip->stats();
        renderCount += st.renders - lastRenders;
        lastRenders = st.renders;
        renderMsSum += st.lastRenderMs;
        renderMsMax = std::max(renderMsMax, st.lastRenderMs);
    }
}

void LoopStats::presented(double ms)
{
    presentMsSum += ms;
    presentMsMax = std::max(presentMsMax, ms);
    ++presentCount;
}

double LoopStats::secondsRunning(Clock::time_point now) const
{
    return std::chrono::duration<double>(now - start).count();
}

void LoopStats::maybeReport(Clock::time_point now)
{
    if (now - lastReport < std::chrono::seconds(10))
        return;
    const double dt = std::chrono::duration<double>(now - lastReport).count();
    const uint32_t frames = platform.displayFrames();
    PLOG_I(kTag, "t=%.0fs loop %.0f/s (max update %.1f ms), screen %.1f fps (presented %.1f/s)", secondsRunning(now),
           (iterations_ - lastIterations) / dt, maxUpdateMs, (frames - lastFrames) / dt,
           (video.presentedFrames() - lastPresents) / dt);
    if (renderCount > 0 || presentCount > 0)
        PLOG_I(kTag, "screen: emulator %.1f ms avg / %.1f max (%d thread(s)), present %.1f ms avg / %.1f max",
               renderCount ? renderMsSum / renderCount : 0.0, renderMsMax, renderThreads,
               presentCount ? presentMsSum / presentCount : 0.0, presentMsMax);
    renderMsSum = renderMsMax = presentMsSum = presentMsMax = 0;
    renderCount = presentCount = 0;
    audio.logStatus();
    if (const uint64_t n = unbalancedInterruptEnables())
        PLOG_D("audio", "unbalanced ENABLE_GLOBAL_INTERRUPTS() ignored: %llu", static_cast<unsigned long long>(n));
    lastReport = now;
    lastIterations = iterations_;
    lastFrames = frames;
    lastPresents = video.presentedFrames();
    maxUpdateMs = 0;
}
} // namespace polypi
