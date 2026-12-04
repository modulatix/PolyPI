// The main loop's numbers, logged every 10 s: loop rate and the slowest Tracker::update(), screen frames,
// the cost of the emulated screen (FT81x render) and of presenting it, and the audio status.
#pragma once

#include <chrono>
#include <cstdint>

class PlatformImpl;
namespace ft81x
{
class Emulator;
}

namespace polypi
{
class AudioOutput;
class SdlVideo;

class LoopStats
{
  public:
    using Clock = std::chrono::steady_clock;

    LoopStats(PlatformImpl& platform, ft81x::Emulator* chip, SdlVideo& video, AudioOutput& audio, int renderThreads);

    // After platform.update() + tracker->update() (start/end of the two calls).
    void updated(Clock::time_point t0, Clock::time_point t1);
    // After present(): how long it took, if a frame was presented.
    void presented(double ms);
    // Logs the report every 10 s.
    void maybeReport(Clock::time_point now);

    double secondsRunning(Clock::time_point now) const;
    uint64_t iterations() const { return iterations_; }

  private:
    PlatformImpl& platform;
    ft81x::Emulator* chip;
    SdlVideo& video;
    AudioOutput& audio;
    int renderThreads;

    Clock::time_point start = Clock::now();
    Clock::time_point lastReport = start;
    uint64_t iterations_ = 0, lastIterations = 0;
    uint32_t lastFrames = 0;
    uint64_t lastPresents = 0;
    double maxUpdateMs = 0;
    double renderMsSum = 0, renderMsMax = 0, presentMsSum = 0, presentMsMax = 0;
    uint64_t renderCount = 0, lastRenders = 0, presentCount = 0;
};
} // namespace polypi
