// Timer on the host monotonic clock. The MIDI clock one-shot (an interrupt on the hardware) runs
// on its own thread and calls back under the global "interrupts disabled" lock, so it is
// serialized with the main loop's critical sections and with the audio thread, as on the device.
// The callback sends the clock pulse; MIDI it produces is stamped with the pulse's planned time
// (deadline + the audio lead of the block that scheduled it, MidiTime.h), even when it fires early
// because the next block replaced it.
#pragma once

#include "Platform.h"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

class TimerImpl final : public Timer
{
  public:
    TimerImpl();
    ~TimerImpl();

    uint32_t millis() override;
    uint32_t micros() override;
    void delay(int ms) override;
    // A free-running nanosecond counter (wraps every ~4.3 s): the firmware only takes differences.
    uint32_t clockCycles() override;
    uint32_t clockCyclesPerUs() override { return 1000; }
    void scheduleMidiClockUs(uint32_t delayUs, void (*callback)()) override;
    void cancelMidiClock() override;

    // Stops the MIDI clock thread (before exit).
    void shutdown();

  private:
    using Clock = std::chrono::steady_clock;

    void midiClockThread();

    const Clock::time_point start = Clock::now();

    std::mutex mutex;
    std::condition_variable wake;
    void (*pendingCallback)() = nullptr;
    Clock::time_point deadline{};
    int64_t pendingDueNs = 0; // when the pulse should leave the Pi (MidiTime: deadline + audio lead)
    bool stopping = false;
    std::thread thread;
};
