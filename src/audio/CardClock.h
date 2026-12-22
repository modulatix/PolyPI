// When the sound card plays each frame, worked out from when SDL asks for more. The MIDI that goes with a block has to
// leave when the block is heard (midi/MidiTime.h), and SDL does not tell what the card still holds.
//
// SDL's ALSA buffer is two periods, and SDL asks for a period as soon as one is free: at the earliest possible moment
// the card holds exactly one. Every request comes that late or later (SDL sleeps up to 5 ms between looks, the Pi's
// 3.5 mm output takes the sound in steps of 10 ms), while the card itself plays evenly. So the earliest request of the
// last seconds, counted against the frames given so far, tells where the card is - without the jitter of the single
// ones, and following the drift between the card's clock and ours.
//
// request() and took() are for the device's thread, known() and heardNs() for any.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace polypi
{

class CardClock
{
  public:
    static constexpr int kRate = 44100;
    static constexpr int64_t kWindowNs = 5'000'000'000; // the earliest request of the last 5 to 10 s counts
    static constexpr int64_t kFirstWindowNs = 1'000'000'000;
    static constexpr int64_t kRefillGapNs = 2'000'000;  // two requests this close: the card had run empty

    static constexpr int64_t framesToNs(int64_t frames)
    {
        return frames / kRate * 1'000'000'000 + frames % kRate * 1'000'000'000 / kRate;
    }

    // Before the device runs. holds: what the card holds when it can ask for more at the earliest (frames of 44100 Hz).
    void reset(int holds)
    {
        held = holds;
        given = silence = 0;
        lastNs = windowNs = kNever;
        earliest = earlier = kNone;
        base.store(kNone, std::memory_order_relaxed);
    }

    // The device asks for its next buffer (once per buffer, before it takes the frames).
    void request(int64_t nowNs)
    {
        const int64_t zero = nowNs - framesToNs(given); // when the card would have been here at its first frame
        if (nowNs - lastNs < kRefillGapNs)
        {
            // SDL fills both periods of an empty card: a start, or the card stood still in an underrun. It holds one
            // period now, but may take a few ms to begin: that counts only until there are a second's requests.
            earlier = zero;
            earliest = kNone;
            windowNs = nowNs + kFirstWindowNs - kWindowNs;
            lastNs = nowNs;
            publish();
            return;
        }
        if (nowNs - windowNs >= kWindowNs)
        {
            earlier = earliest;
            earliest = kNone;
            windowNs = nowNs;
        }
        lastNs = nowNs;
        earliest = std::min(earliest, zero);
        publish();
    }

    // Frames it got: from the queue, and silence where the queue was short.
    void took(int frames, int silent)
    {
        given += frames;
        if (silent > 0)
        {
            silence += silent;
            publish();
        }
    }

    bool known() const { return base.load(std::memory_order_relaxed) != kNone; }
    // When the frame number `frame` of all that were ever put into the queue is heard.
    int64_t heardNs(int64_t frame) const { return base.load(std::memory_order_relaxed) + framesToNs(frame); }

  private:
    static constexpr int64_t kNever = INT64_MIN / 2, kNone = INT64_MAX;

    void publish()
    {
        const int64_t zero = std::min(earliest, earlier);
        if (zero != kNone)
            base.store(zero + framesToNs(held + silence), std::memory_order_relaxed);
    }

    std::atomic<int64_t> base{ kNone }; // when frame 0 of the queue was heard, had the card played evenly since
    int held = 0;
    int64_t given = 0;   // frames the card got
    int64_t silence = 0; // of them not from the queue
    int64_t lastNs = kNever, windowNs = kNever;
    int64_t earliest = kNone, earlier = kNone; // the smallest `zero` of this window and of the one before
};

} // namespace polypi
