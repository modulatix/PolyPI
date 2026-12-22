// The audio "I2S interrupt" of the port: a render thread that asks the firmware for 128-frame blocks
// (Tracker::updateInputAudioBuffers + updateAudioBuffers, under polypi::globalInterruptLock() like the
// interrupt on the device) and puts them into a lock-free ring, and pull() for the audio device, which
// takes frames from the ring and never blocks or calls the firmware. So a critical section of the main
// loop delays only the render thread, and the ring (a few blocks) absorbs it; the device callback
// never waits for a lock. Design and the concurrency analysis: docs/audio.md.
//
// SDL-free: the device is SdlAudio (polypi), WavDevice (a file at the device's pace) or a test.
#pragma once

#include "audio/CardClock.h"
#include "audio/QueueTarget.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

class Tracker;
class PlatformImpl;

namespace polypi
{

// Where the render thread takes the codec input from (SDL capture, a WAV file). Called on the render
// thread once per block; returns how many interleaved stereo frames it wrote (the rest is silence).
class AudioInputSource
{
  public:
    virtual ~AudioInputSource() = default;
    virtual int read(int16_t* interleaved, int frames) = 0;
};

struct AudioStats
{
    uint64_t blocks = 0;          // blocks rendered by the firmware
    uint32_t maxRenderUs = 0;     // longest updateAudioBuffers() (incl. input) since the last snapshot
    uint64_t renderUsTotal = 0;   // sum, for the average
    uint32_t maxLockWaitUs = 0;   // longest wait for the firmware's critical section since the last snapshot
    uint64_t pulledFrames = 0;    // frames the device took
    uint64_t underruns = 0;       // device callbacks that found the ring short (not counting the ones below)
    uint64_t underrunFrames = 0;
    uint64_t adaptFrames = 0;     // silence while the queue grew to the device's request bursts (first 2 s;
                                  // later growth counts as an underrun)
    uint64_t heldFrames = 0;      // silence while the firmware held audio off (AudioNoInterrupts on load)
    uint64_t inputShortBlocks = 0; // input blocks the source could not fill
    int ringFrames = 0;           // fill level now
    int minSpareFrames = 0;       // least left in the ring after a request since the last snapshot (0: it ran dry)
};

class AudioRenderer
{
  public:
    static constexpr int kBlockFrames = 128;
    static constexpr int kSampleRate = 44100;

    struct Options
    {
        int bufferFrames = 256; // device buffer; the ring keeps this plus one block ready
        int rtPriority = -1;    // render thread SCHED_FIFO priority: -1 auto (70), 0 off
        int pinCore = -1;       // >= 0: run the render thread and the caller (main loop) on this CPU
    };

    AudioRenderer();
    ~AudioRenderer() { stop(); }

    void setInput(AudioInputSource* source) { input = source; } // before start()
    // Starts the render thread and waits (up to 0.5 s) until the ring is primed.
    bool start(Tracker* tracker, PlatformImpl* platform, const Options& options);
    // Stops the render thread. Does not wait for it if this thread holds the firmware's critical
    // section (the program is about to exit anyway).
    void stop();
    bool running() const { return isRunning.load(); }

    // A device that asks for a buffer as soon as it has room for one, and holds `frames` (of 44100 Hz) more at that
    // moment (SDL on ALSA): with cardAsks() before each of its requests, MIDI goes out when the sound is heard
    // (CardClock.h). Without them the device is taken to play a request at once. Before start().
    void setCardHolds(int frames)
    {
        cardHolds = frames;
        card.reset(frames);
    }
    void cardAsks(); // on the thread that calls pull()
    // Device side, any one thread: fills `frames` interleaved stereo frames, never blocks.
    void pull(int16_t* out, int frames);

    // Frames queued between the firmware and the device (ring target), for latency reports.
    int ringTargetFrames() const { return target.frames(); }
    uint64_t underrunCount() const { return underruns.load(); }
    // Counters; the "max" values restart from zero after each call.
    AudioStats snapshot();
    // Human-readable status line: load, underruns, waits.
    std::string statusLine();
    // Real-time scheduling result ("SCHED_FIFO 70", "QoS user-interactive", or why not).
    const std::string& schedulingInfo() const { return scheduling; }

  private:
    void run();
    void renderBlock();
    void outputStage(const int16_t* left, const int16_t* right, const int16_t* in, int16_t* out);
    void setupThread();

    static constexpr int kRingFrames = 8192; // power of two
    std::array<int16_t, kRingFrames * 2> ring{};
    std::atomic<uint32_t> writePos{ 0 }; // frames, wraps
    std::atomic<uint32_t> readPos{ 0 };
    std::atomic<uint32_t> wake{ 0 };     // bumped by pull(): the render thread waits on it

    Tracker* tracker = nullptr;
    PlatformImpl* platform = nullptr;
    AudioInputSource* input = nullptr;
    Options options;
    int64_t midiLeadNs() const; // from now until the next block is heard
    CardClock card;
    int cardHolds = 0;
    QueueTarget target; // fill level the render thread keeps: the device's bursts of requests + one block
    static_assert(QueueTarget::kBlockFrames == kBlockFrames && QueueTarget::kMost + kBlockFrames <= kRingFrames);
    std::atomic<uint64_t> adaptFrames{ 0 }; // silence while the queue grew to the device's burst size (first 2 s)
    int64_t startNs = 0;
    float currentGain = 1.0f;
    std::string scheduling;

    std::atomic<bool> isRunning{ false };
    std::atomic<bool> waitingForLock{ false };
    std::atomic<int64_t> lastLongWaitEndNs{ -1000000000 };
    std::thread thread;

    // counters
    std::atomic<uint64_t> blocks{ 0 };
    std::atomic<uint32_t> maxRenderUs{ 0 };
    std::atomic<uint64_t> renderUsTotal{ 0 };
    std::atomic<uint32_t> maxLockWaitUs{ 0 };
    std::atomic<uint64_t> pulledFrames{ 0 };
    std::atomic<uint64_t> underruns{ 0 };
    std::atomic<uint64_t> underrunFrames{ 0 };
    std::atomic<uint64_t> heldFrames{ 0 };
    std::atomic<uint64_t> inputShortBlocks{ 0 };
    std::atomic<int> minSpare{ kRingFrames };
    // for statusLine(): previous totals
    uint64_t lastBlocks = 0, lastRenderUs = 0, lastUnderruns = 0, lastHeld = 0;
};

// Monotonic time in ns (steady clock), shared by the audio pieces.
int64_t audioNowNs();

} // namespace polypi
