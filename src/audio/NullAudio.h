// Audio "device" that discards the output ([audio] driver = null): a thread that asks the firmware
// for one 128-sample block every 128/44100 s, as the I2S interrupt does on the device. It keeps
// the sequencer and audio engine running in a headless build and is the model of the real audio
// thread: every call into the firmware is made under polypi::globalInterruptLock().
#pragma once

#include <atomic>
#include <cstdint>
#include <thread>

class Tracker;
class PlatformImpl;

namespace polypi
{

class NullAudio
{
  public:
    static constexpr int kBlockSamples = 128;
    static constexpr double kSampleRate = 44100.0;

    ~NullAudio() { stop(); }

    void start(Tracker* tracker);
    void stop();

    uint64_t blocks() const { return blockCount.load(); }
    // Largest time one updateAudioBuffers() took, in microseconds.
    uint32_t maxBlockUs() const { return maxUs.load(); }
    // Blocks that took longer than their real-time budget (~2.9 ms).
    uint64_t overruns() const { return overrunCount.load(); }

  private:
    void run();

    Tracker* tracker = nullptr;
    std::atomic<bool> running{ false };
    std::atomic<uint64_t> blockCount{ 0 };
    std::atomic<uint32_t> maxUs{ 0 };
    std::atomic<uint64_t> overrunCount{ 0 };
    std::thread thread;
};

} // namespace polypi
