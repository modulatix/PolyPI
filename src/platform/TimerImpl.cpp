#include "platform/TimerImpl.h"

#include "midi/MidiTime.h"
#include "polypi_irq.h"

TimerImpl::TimerImpl() : thread([this] { midiClockThread(); }) {}

TimerImpl::~TimerImpl()
{
    shutdown();
}

void TimerImpl::shutdown()
{
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (stopping)
            return;
        stopping = true;
        pendingCallback = nullptr;
    }
    wake.notify_all();
    if (thread.joinable())
        thread.join();
}

uint32_t TimerImpl::millis()
{
    return static_cast<uint32_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
}

uint32_t TimerImpl::micros()
{
    return static_cast<uint32_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
}

void TimerImpl::delay(int ms)
{
    if (ms > 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

uint32_t TimerImpl::clockCycles()
{
    return static_cast<uint32_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
}

// Same contract as the i.MX QTMR version: a pending callback that gets replaced fires at once (in
// the caller's context), very short delays fire immediately, and only one callback is pending.
void TimerImpl::scheduleMidiClockUs(uint32_t delayUs, void (*callback)())
{
    void (*previous)() = nullptr;
    int64_t previousDue = 0;
    {
        std::lock_guard<std::mutex> lock(mutex);
        previous = pendingCallback;
        previousDue = pendingDueNs;
        pendingCallback = nullptr;
    }
    if (previous != nullptr)
    {
        polypi::midi::ScopedEventTime at(previousDue);
        previous();
    }

    if (delayUs <= 2)
    {
        if (callback != nullptr)
            callback();
        return;
    }

    {
        std::lock_guard<std::mutex> lock(mutex);
        if (stopping)
            return;
        pendingCallback = callback;
        deadline = Clock::now() + std::chrono::microseconds(delayUs);
        pendingDueNs = polypi::midi::eventDueNs() + static_cast<int64_t>(delayUs) * 1000;
    }
    wake.notify_all();
}

void TimerImpl::cancelMidiClock()
{
    std::lock_guard<std::mutex> lock(mutex);
    pendingCallback = nullptr;
}

void TimerImpl::midiClockThread()
{
    std::unique_lock<std::mutex> lock(mutex);
    while (!stopping)
    {
        if (pendingCallback == nullptr)
        {
            wake.wait(lock);
            continue;
        }
        if (Clock::now() < deadline)
        {
            wake.wait_until(lock, deadline);
            continue; // re-check: the callback may have been replaced or cancelled
        }
        void (*callback)() = pendingCallback;
        const int64_t due = pendingDueNs;
        pendingCallback = nullptr;
        lock.unlock();
        {
            polypi::midi::ScopedEventTime at(due);
            // On the device this is a timer interrupt: keep it out of the main loop's and the
            // audio thread's critical sections.
            std::lock_guard<polypi::IrqLock> irq(polypi::globalInterruptLock());
            callback();
        }
        lock.lock();
    }
}
