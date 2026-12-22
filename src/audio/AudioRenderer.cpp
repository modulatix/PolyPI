#include "audio/AudioRenderer.h"

#include "platform/Log.h"
#include "midi/MidiTime.h"
#include "platform/PlatformImpl.h"
#include "Profiler.h"
#include "Tracker.h"
#include "polypi_irq.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <pthread.h>
#include <sched.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread/qos.h>
#endif

namespace polypi
{
namespace
{
const char* kTag = "audio";
constexpr int64_t kBlockNs = int64_t(1e9 * AudioRenderer::kBlockFrames / AudioRenderer::kSampleRate); // 2.9 ms
// A device shortfall this soon after a long wait for the firmware's critical section is the firmware
// holding audio off (AudioNoInterrupts during a project load), not an underrun of ours.
constexpr int64_t kHeldGraceNs = 50'000'000;

inline int16_t saturate(int32_t v)
{
    return static_cast<int16_t>(std::clamp<int32_t>(v, INT16_MIN, INT16_MAX));
}

void storeMax(std::atomic<uint32_t>& a, uint32_t v)
{
    uint32_t old = a.load(std::memory_order_relaxed);
    while (v > old && !a.compare_exchange_weak(old, v, std::memory_order_relaxed))
    {
    }
}

#if defined(__linux__)
bool pinThread(pthread_t t, int core)
{
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core, &set);
    return pthread_setaffinity_np(t, sizeof(set), &set) == 0;
}
#endif
} // namespace

int64_t audioNowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

AudioRenderer::AudioRenderer() = default;

bool AudioRenderer::start(Tracker* t, PlatformImpl* p, const Options& o)
{
    if (isRunning.load())
        return true;
    tracker = t;
    platform = p;
    options = o;
    options.bufferFrames = std::clamp(options.bufferFrames, 32, 4096);
    // Keep the device buffer plus one block ready: after the device takes a buffer, the render thread
    // has a whole block period of slack before the ring runs dry.
    target.reset(options.bufferFrames);
    currentGain = platform->isAudioOutEnabled() ? platform->codecImpl().outputGain() : 0.0f;
#if defined(__linux__)
    if (options.pinCore >= 0 && !pinThread(pthread_self(), options.pinCore))
        PLOG_W(kTag, "cannot pin the main loop to CPU %d", options.pinCore);
#endif
    startNs = audioNowNs();
    isRunning = true;
    thread = std::thread([this] { run(); });

    // Prime the ring before the device starts pulling (the firmware may hold audio off: don't wait long).
    const int64_t deadline = audioNowNs() + 500'000'000;
    while (static_cast<int>(writePos.load() - readPos.load()) < target.frames() && audioNowNs() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return true;
}

void AudioRenderer::stop()
{
    if (!isRunning.exchange(false))
        return;
    wake.fetch_add(1, std::memory_order_release);
    wake.notify_all();
    if (!thread.joinable())
        return;
    if (globalInterruptLock().heldByThisThread() > 0)
        thread.detach(); // it waits for our critical section; we are exiting
    else
        thread.join();
    midi::setAudioLeadNs(0);
}

void AudioRenderer::setupThread()
{
#if defined(__linux__)
    pthread_setname_np(pthread_self(), "polypi-audio");
    if (options.pinCore >= 0 && !pinThread(pthread_self(), options.pinCore))
        PLOG_W(kTag, "cannot pin the audio thread to CPU %d", options.pinCore);
    const int prio = options.rtPriority < 0 ? 70 : options.rtPriority;
    if (prio == 0)
    {
        scheduling = "normal priority ([audio] rt_priority = 0)";
        return;
    }
    sched_param sp{};
    sp.sched_priority = std::clamp(prio, sched_get_priority_min(SCHED_FIFO), sched_get_priority_max(SCHED_FIFO));
    const int err = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (err == 0)
    {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "SCHED_FIFO %d", sp.sched_priority);
        scheduling = buf;
    }
    else
    {
        scheduling = std::string("normal priority (SCHED_FIFO refused: ") + std::strerror(err) + ")";
        PLOG_W(kTag,
               "no real-time priority for the audio thread (%s): clicks are likely under load. Allow it: "
               "'@audio - rtprio 95' in /etc/security/limits.d/audio.conf and the user in group audio, or "
               "LimitRTPRIO=95 in the systemd unit, or setcap cap_sys_nice+ep polypi",
               std::strerror(err));
    }
#elif defined(__APPLE__)
    pthread_setname_np("polypi-audio");
    // The real-time class CoreAudio's own I/O threads use: every block period (2.9 ms) the thread needs
    // up to ~1 ms of CPU, finished within the period.
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    auto toAbs = [&](double ns) { return static_cast<uint32_t>(ns * tb.denom / tb.numer); };
    thread_time_constraint_policy_data_t policy;
    policy.period = toAbs(double(kBlockNs));
    policy.computation = toAbs(1'000'000.0);
    policy.constraint = toAbs(double(kBlockNs));
    policy.preemptible = 1;
    if (thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                          reinterpret_cast<thread_policy_t>(&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT) == KERN_SUCCESS)
        scheduling = "Mach time-constraint (real-time)";
    else if (pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) == 0)
        scheduling = "QoS user-interactive";
    else
        scheduling = "default QoS";
    if (options.pinCore >= 0)
        PLOG_W(kTag, "[audio] pin_core is Linux-only, ignored");
#endif
}

void AudioRenderer::run()
{
    setupThread();
    while (isRunning.load(std::memory_order_relaxed))
    {
        const uint32_t seen = wake.load(std::memory_order_acquire);
        while (isRunning.load(std::memory_order_relaxed) &&
               static_cast<int>(writePos.load(std::memory_order_relaxed) - readPos.load(std::memory_order_acquire)) <
                 target.frames())
            renderBlock();
        if (!isRunning.load(std::memory_order_relaxed))
            break;
        wake.wait(seen, std::memory_order_acquire); // until the device takes frames
    }
}

void AudioRenderer::renderBlock()
{
    alignas(16) static int16_t left[kBlockFrames];
    alignas(16) static int16_t right[kBlockFrames];
    // Interleaved stereo int16, like the I2S RX DMA buffer; the firmware keeps the pointer until the
    // next block, so it stays valid (static).
    alignas(16) static int16_t in[kBlockFrames * 2];
    alignas(16) static int16_t out[kBlockFrames * 2];

    std::memset(in, 0, sizeof(in));
    if (input != nullptr)
    {
        const int got = input->read(in, kBlockFrames);
        if (got < kBlockFrames)
            inputShortBlocks.fetch_add(1, std::memory_order_relaxed);
        const float g = platform->codecImpl().inputGain();
        if (g != 1.0f)
            for (int i = 0; i < kBlockFrames * 2; ++i)
                in[i] = saturate(static_cast<int32_t>(in[i] * g));
    }

    IrqLock& irq = globalInterruptLock();
    const int64_t t0 = audioNowNs();
    if (!irq.try_lock())
    {
        waitingForLock.store(true, std::memory_order_relaxed);
        irq.lock();
        waitingForLock.store(false, std::memory_order_relaxed);
    }
    const int64_t t1 = audioNowNs();
    // MIDI the firmware sends with this block is due when the block is heard (MidiTime.h). Only now: the wait for the
    // lock may have been long (a project load), and the queue has run down meanwhile.
    midi::setAudioLeadNs(midiLeadNs());
    // Export renders on the main thread with AudioStream::renderMode set: updateAudioBuffers() returns
    // without touching the buffers then, so they must not hold the previous block.
    std::memset(left, 0, sizeof(left));
    std::memset(right, 0, sizeof(right));
    tracker->updateInputAudioBuffers(in, nullptr, kBlockFrames);
    tracker->updateAudioBuffers(left, right, kBlockFrames);
    irq.unlock();
    const int64_t t2 = audioNowNs();

    if (t1 - t0 > kBlockNs)
        lastLongWaitEndNs.store(t1, std::memory_order_relaxed);
    storeMax(maxLockWaitUs, static_cast<uint32_t>((t1 - t0) / 1000));
    const uint32_t us = static_cast<uint32_t>((t2 - t1) / 1000);
    storeMax(maxRenderUs, us);
    renderUsTotal.fetch_add(us, std::memory_order_relaxed);
    blocks.fetch_add(1, std::memory_order_relaxed);

    outputStage(left, right, in, out);

    const uint32_t w = writePos.load(std::memory_order_relaxed);
    const uint32_t idx = w & (kRingFrames - 1);
    const int first = std::min(kBlockFrames, static_cast<int>(kRingFrames - idx));
    std::memcpy(&ring[idx * 2], out, first * 2 * sizeof(int16_t));
    if (first < kBlockFrames)
        std::memcpy(&ring[0], out + first * 2, (kBlockFrames - first) * 2 * sizeof(int16_t));
    writePos.store(w + kBlockFrames, std::memory_order_release);
}

// The block is heard after the frames queued before it and what the device holds.
int64_t AudioRenderer::midiLeadNs() const
{
    const int queued = static_cast<int>(writePos.load(std::memory_order_relaxed) - readPos.load(std::memory_order_acquire));
    if (!card.known())
        return CardClock::framesToNs(queued + options.bufferFrames);
    // Never outside what the card can hold: nothing to two buffers.
    const int64_t heard = card.heardNs(static_cast<int64_t>(blocks.load(std::memory_order_relaxed)) * kBlockFrames);
    return std::clamp(heard - audioNowNs(), CardClock::framesToNs(queued), CardClock::framesToNs(queued + 2 * cardHolds));
}

// The codec stage: headphone volume and mute, or the input monitor; gain changes ramp over the block.
void AudioRenderer::outputStage(const int16_t* l, const int16_t* r, const int16_t* in, int16_t* out)
{
    const Sgtl5000Impl& codec = platform->codecImpl();
    const bool audible = platform->isAudioOutEnabled() && !codec.isHeadphoneMuted();
    const float targetGain = audible ? codec.outputGain() : 0.0f;
    const bool monitor = codec.isMonitoringInput();

    if (targetGain == currentGain && currentGain == 1.0f)
    {
        for (int i = 0; i < kBlockFrames; ++i)
        {
            out[2 * i] = monitor ? in[2 * i] : l[i];
            out[2 * i + 1] = monitor ? in[2 * i + 1] : r[i];
        }
        return;
    }
    if (targetGain == currentGain && currentGain == 0.0f)
    {
        std::memset(out, 0, kBlockFrames * 2 * sizeof(int16_t));
        return;
    }
    const float step = (targetGain - currentGain) / kBlockFrames;
    float g = currentGain;
    for (int i = 0; i < kBlockFrames; ++i)
    {
        g += step;
        const int32_t sl = monitor ? in[2 * i] : l[i];
        const int32_t sr = monitor ? in[2 * i + 1] : r[i];
        out[2 * i] = saturate(static_cast<int32_t>(sl * g));
        out[2 * i + 1] = saturate(static_cast<int32_t>(sr * g));
    }
    currentGain = targetGain;
}

void AudioRenderer::cardAsks()
{
    card.request(audioNowNs());
}

void AudioRenderer::pull(int16_t* out, int frames)
{
    const int64_t now = audioNowNs();
    const bool adapting = target.request(frames, now);
    const uint32_t r = readPos.load(std::memory_order_relaxed);
    const uint32_t w = writePos.load(std::memory_order_acquire);
    const int n = std::min(frames, static_cast<int>(w - r));
    const uint32_t idx = r & (kRingFrames - 1);
    const int first = std::min(n, static_cast<int>(kRingFrames - idx));
    std::memcpy(out, &ring[idx * 2], first * 2 * sizeof(int16_t));
    if (first < n)
        std::memcpy(out + first * 2, &ring[0], (n - first) * 2 * sizeof(int16_t));
    readPos.store(r + n, std::memory_order_release);
    if (const int spare = static_cast<int>(w - r) - n; spare < minSpare.load(std::memory_order_relaxed))
        minSpare.store(spare, std::memory_order_relaxed);
    card.took(frames, frames - n);

    if (n < frames)
    {
        std::memset(out + n * 2, 0, (frames - n) * 2 * sizeof(int16_t));
        const uint64_t missing = static_cast<uint64_t>(frames - n);
        if (adapting && now - startNs < 2'000'000'000)
            adaptFrames.fetch_add(missing, std::memory_order_relaxed);
        else if (waitingForLock.load(std::memory_order_relaxed) ||
            now - lastLongWaitEndNs.load(std::memory_order_relaxed) < kHeldGraceNs || !isRunning.load())
            heldFrames.fetch_add(missing, std::memory_order_relaxed);
        else
        {
            underruns.fetch_add(1, std::memory_order_relaxed);
            underrunFrames.fetch_add(missing, std::memory_order_relaxed);
        }
    }
    pulledFrames.fetch_add(static_cast<uint64_t>(frames), std::memory_order_relaxed);
    wake.fetch_add(1, std::memory_order_release);
    wake.notify_one();
}

AudioStats AudioRenderer::snapshot()
{
    AudioStats s;
    s.blocks = blocks.load();
    s.maxRenderUs = maxRenderUs.exchange(0);
    s.renderUsTotal = renderUsTotal.load();
    s.maxLockWaitUs = maxLockWaitUs.exchange(0);
    s.pulledFrames = pulledFrames.load();
    s.underruns = underruns.load();
    s.underrunFrames = underrunFrames.load();
    s.heldFrames = heldFrames.load();
    s.adaptFrames = adaptFrames.load();
    s.inputShortBlocks = inputShortBlocks.load();
    s.ringFrames = static_cast<int>(writePos.load() - readPos.load());
    s.minSpareFrames = std::min(minSpare.exchange(kRingFrames), s.ringFrames);
    return s;
}

std::string AudioRenderer::statusLine()
{
    const AudioStats s = snapshot();
    const uint64_t dBlocks = s.blocks - lastBlocks;
    const uint64_t dUs = s.renderUsTotal - lastRenderUs;
    const double budgetUs = 1e6 * kBlockFrames / kSampleRate;
    const double avgLoad = dBlocks > 0 ? 100.0 * dUs / dBlocks / budgetUs : 0.0;
    const double maxLoad = 100.0 * s.maxRenderUs / budgetUs;
    // The firmware's own meter (AUDIO_PERFORMANCE_INFO_ENABLED, shown in Config > diagnostics): it
    // measures updateAudioBuffers() with the platform timer. Read without a lock: plain counters.
    Profiler::AudioProcessorUsage fw{};
    if (s.blocks > 0)
        Profiler::getInstance()->getAudioProcessingUsagePercent(fw, true);
    char buf[400];
    std::snprintf(buf, sizeof(buf),
                  "audio: %llu blocks, load avg %.1f%% max %.1f%% (firmware meter avg %d%% peak %d%%), "
                  "underruns %llu (+%llu), held by firmware %.2f s (+%.2f), max lock wait %.2f ms, ring %d/%d spare %d, "
                  "device burst %d frames, input short blocks %llu",
                  static_cast<unsigned long long>(s.blocks), avgLoad, maxLoad, fw.average, fw.tempMaximum,
                  static_cast<unsigned long long>(s.underruns),
                  static_cast<unsigned long long>(s.underruns - lastUnderruns),
                  double(s.heldFrames) / kSampleRate, double(s.heldFrames - lastHeld) / kSampleRate,
                  s.maxLockWaitUs / 1000.0, s.ringFrames, target.frames(), s.minSpareFrames, target.burst(),
                  static_cast<unsigned long long>(s.inputShortBlocks));
    lastBlocks = s.blocks;
    lastRenderUs = s.renderUsTotal;
    lastUnderruns = s.underruns;
    lastHeld = s.heldFrames;
    return buf;
}

} // namespace polypi
