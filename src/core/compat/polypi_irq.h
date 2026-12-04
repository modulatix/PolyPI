// PolyPI replacement for the firmware's "disable interrupts" critical sections.
// On the hardware, DISABLE_GLOBAL_INTERRUPTS() / DISABLE_AUDIO_INTERRUPTS() (AudioNoInterrupts(),
// AUDIO_CS_BEGIN()) keep the I2S audio interrupt from running while the main loop touches shared state.
// On Linux the "interrupt" is the audio render thread (src/audio/AudioRenderer), so every one of those
// critical sections takes this one lock, and the render thread holds it for a whole block
// (Tracker::updateInputAudioBuffers + updateAudioBuffers). Analysis: docs/audio.md.
#pragma once

#include <atomic>
#include <cstdint>
#include <pthread.h>

namespace polypi
{

// Recursive mutex with priority inheritance (Linux): when the real-time render thread waits for a
// critical section of the main loop, the main thread runs at the render thread's priority until it
// leaves it. Satisfies Lockable (std::lock_guard / std::unique_lock).
class IrqLock
{
  public:
    IrqLock();
    ~IrqLock();
    IrqLock(const IrqLock&) = delete;
    IrqLock& operator=(const IrqLock&) = delete;

    void lock();
    bool try_lock();
    void unlock();
    // Depth of this lock held by the calling thread (0: not held).
    int heldByThisThread() const;

  private:
    pthread_mutex_t mutex;
};

IrqLock& globalInterruptLock();

// ENABLE_GLOBAL_INTERRUPTS() without a matching DISABLE on the same thread. On the MCU, CPSIE is
// harmless; here it is ignored and counted (the exporter does one at the end of every export).
uint64_t unbalancedInterruptEnables();
} // namespace polypi

void polypiDisableGlobalInterrupts();
void polypiEnableGlobalInterrupts();
