#include "audio/NullAudio.h"

#include "Tracker.h"
#include "polypi_irq.h"

#include <chrono>
#include <mutex>

namespace polypi
{

void NullAudio::start(Tracker* t)
{
    if (running.exchange(true))
        return;
    tracker = t;
    thread = std::thread([this] { run(); });
}

void NullAudio::stop()
{
    running = false;
    if (thread.joinable())
        thread.join();
}

void NullAudio::run()
{
    using Clock = std::chrono::steady_clock;
    const auto blockPeriod = std::chrono::duration_cast<Clock::duration>(
      std::chrono::duration<double>(kBlockSamples / kSampleRate));

    alignas(16) static int16_t left[kBlockSamples];
    alignas(16) static int16_t right[kBlockSamples];
    alignas(16) static uint32_t input[kBlockSamples]; // interleaved stereo int16 silence

    auto next = Clock::now();
    while (running.load(std::memory_order_relaxed))
    {
        const auto begin = Clock::now();
        {
            std::lock_guard<IrqLock> irq(globalInterruptLock());
            tracker->updateInputAudioBuffers(input, nullptr, kBlockSamples);
            tracker->updateAudioBuffers(left, right, kBlockSamples);
        }
        const auto took = Clock::now() - begin;
        const uint32_t us =
          static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::microseconds>(took).count());
        if (us > maxUs.load(std::memory_order_relaxed))
            maxUs.store(us, std::memory_order_relaxed);
        if (took > blockPeriod)
            overrunCount.fetch_add(1, std::memory_order_relaxed);
        blockCount.fetch_add(1, std::memory_order_relaxed);

        next += blockPeriod;
        const auto now = Clock::now();
        if (next < now - 50 * blockPeriod)
            next = now; // fell far behind (debugger, suspend): don't try to catch up
        std::this_thread::sleep_until(next);
    }
}

} // namespace polypi
