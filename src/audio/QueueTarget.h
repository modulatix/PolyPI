// How many frames to keep queued for the sound card: its biggest burst of requests plus one block, so that a whole
// block period is left to render after the card has taken everything it asks for in one go.
//
// Most cards ask for one buffer at a time, some for more: CoreAudio at 48 kHz makes two requests of 256 in a row every
// 10.7 ms. A burst also comes when SDL fills an empty ALSA buffer (two periods), at the start and after an underrun of
// the card: that one says nothing about the card. So the queue grows at once with a bigger burst and goes back to what
// the card asked for lately when no such burst came again for a while. Growing late costs a short gap, so each time it
// was wrong to go back it waits four times longer before it tries again.
//
// request() is for the device's thread; frames() and burst() may be read from any.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace polypi
{

class QueueTarget
{
  public:
    static constexpr int kBlockFrames = 128;
    // It does not go back below this (8.7 ms): with a very small buffer one block is little to spare for a wait on
    // the firmware's critical sections.
    static constexpr int kLeastAfterBurst = 3 * kBlockFrames;
    static constexpr int64_t kBurstGapNs = 2'000'000;       // requests closer than this are one burst
    static constexpr int64_t kFirstWaitNs = 2'000'000'000;  // without a big burst before going back

    static constexpr int kMost = 63 * kBlockFrames; // what the renderer's ring can hold

    // The queue for a burst: whole blocks, and one more.
    static constexpr int framesFor(int burst)
    {
        return std::min((burst + kBlockFrames - 1) / kBlockFrames * kBlockFrames + kBlockFrames, kMost);
    }

    // Before the device runs.
    void reset(int bufferFrames)
    {
        target.store(framesFor(bufferFrames), std::memory_order_relaxed);
        biggest.store(0, std::memory_order_relaxed);
        current = recent = 0;
        lastNs = sinceNs = INT64_MIN / 2;
        waitNs = kFirstWaitNs;
        wentBack = grewNow = false;
    }

    // The device asks for `frames` at `nowNs`. True if the queue has just grown for it (it may be short this once).
    bool request(int frames, int64_t nowNs)
    {
        const bool sameBurst = nowNs - lastNs < kBurstGapNs;
        lastNs = nowNs;
        if (!sameBurst)
        {
            current = 0;
            grewNow = false;
            if (nowNs - sinceNs >= waitNs)
                lookBack(nowNs);
        }
        current += frames;
        if (framesFor(current) > target.load(std::memory_order_relaxed))
        {
            if (wentBack)
                waitNs *= 4;
            wentBack = false;
            grewNow = true;
            sinceNs = nowNs;
            recent = 0;
            biggest.store(current, std::memory_order_relaxed);
            target.store(framesFor(current), std::memory_order_relaxed);
            return true;
        }
        // The burst that made the queue grow does not count for what comes after it.
        if (!grewNow)
            recent = std::max(recent, current);
        return false;
    }

    int frames() const { return target.load(std::memory_order_relaxed); }
    int burst() const { return biggest.load(std::memory_order_relaxed); }

  private:
    // Between two bursts: is less enough for those since sinceNs?
    void lookBack(int64_t nowNs)
    {
        if (recent > 0)
        {
            const int enough = std::max(framesFor(recent), kLeastAfterBurst);
            if (enough < target.load(std::memory_order_relaxed))
            {
                target.store(enough, std::memory_order_relaxed);
                wentBack = true;
            }
            biggest.store(recent, std::memory_order_relaxed);
        }
        sinceNs = nowNs;
        recent = 0;
    }

    std::atomic<int> target{ framesFor(256) };
    std::atomic<int> biggest{ 0 }; // burst the target was last set or checked for
    int current = 0;               // the burst going on
    int recent = 0;                // the biggest since sinceNs
    bool grewNow = false;          // the burst going on made the queue grow
    int64_t lastNs = INT64_MIN / 2;
    int64_t sinceNs = INT64_MIN / 2;
    int64_t waitNs = kFirstWaitNs;
    bool wentBack = false;
};

} // namespace polypi
