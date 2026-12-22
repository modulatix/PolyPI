#include "audio/AudioFiles.h"

#include "platform/Log.h"

#include <chrono>
#include <mutex>
#include <pthread.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread/qos.h>
#endif
#include <cstring>

namespace polypi
{
namespace
{
const char* kTag = "audio";

void put32(FILE* f, uint32_t v)
{
    const uint8_t b[4] = { uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24) };
    std::fwrite(b, 1, 4, f);
}
void put16(FILE* f, uint16_t v)
{
    const uint8_t b[2] = { uint8_t(v), uint8_t(v >> 8) };
    std::fwrite(b, 1, 2, f);
}
uint32_t get32(const uint8_t* p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24);
}
uint16_t get16(const uint8_t* p)
{
    return uint16_t(p[0] | (p[1] << 8));
}

// A card's clock is even, and the MIDI clock follows it (midi/MidiTime.h): this thread has to wake up on time. macOS
// wakes a sleeping thread of any QoS class late (timer slack, ~1.2 ms on macOS 27, more on some days), except the
// real-time ones, which is what CoreAudio's own I/O threads are.
void setupCardThread([[maybe_unused]] double periodNs)
{
#if defined(__APPLE__)
    pthread_setname_np("polypi-wav-card");
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    auto toAbs = [&](double ns) { return static_cast<uint32_t>(ns * tb.denom / tb.numer); };
    thread_time_constraint_policy_data_t policy;
    policy.period = toAbs(periodNs);
    policy.computation = toAbs(200'000.0); // a copy from the ring and a write to the file
    policy.constraint = toAbs(500'000.0);
    policy.preemptible = 1;
    if (thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                          reinterpret_cast<thread_policy_t>(&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT) != KERN_SUCCESS)
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
}
} // namespace

// ---------------------------------------------------------------- WavWriter
bool WavWriter::open(const std::string& path, int ch, int rate)
{
    close();
    file = std::fopen(path.c_str(), "wb");
    if (file == nullptr)
        return false;
    channels = ch;
    framesWritten = 0;
    std::fwrite("RIFF", 1, 4, file);
    put32(file, 36);
    std::fwrite("WAVEfmt ", 1, 8, file);
    put32(file, 16);
    put16(file, 1);
    put16(file, uint16_t(channels));
    put32(file, uint32_t(rate));
    put32(file, uint32_t(rate * channels * 2));
    put16(file, uint16_t(channels * 2));
    put16(file, 16);
    std::fwrite("data", 1, 4, file);
    put32(file, 0);
    return true;
}

void WavWriter::write(const int16_t* interleaved, int frames)
{
    if (file == nullptr || frames <= 0)
        return;
    std::fwrite(interleaved, sizeof(int16_t) * channels, size_t(frames), file); // little-endian hosts
    framesWritten += uint64_t(frames);
}

void WavWriter::flush()
{
    if (file == nullptr)
        return;
    const long end = std::ftell(file);
    const uint32_t dataBytes = uint32_t(framesWritten * channels * 2);
    std::fseek(file, 4, SEEK_SET);
    put32(file, 36 + dataBytes);
    std::fseek(file, 40, SEEK_SET);
    put32(file, dataBytes);
    std::fseek(file, end, SEEK_SET);
    std::fflush(file);
}

void WavWriter::close()
{
    if (file == nullptr)
        return;
    const uint32_t dataBytes = uint32_t(framesWritten * channels * 2);
    std::fseek(file, 4, SEEK_SET);
    put32(file, 36 + dataBytes);
    std::fseek(file, 40, SEEK_SET);
    put32(file, dataBytes);
    std::fclose(file);
    file = nullptr;
}

// ---------------------------------------------------------------- readWav
bool readWav(const std::string& path, std::vector<int16_t>& stereo, int* rateOut)
{
    FILE* f = std::fopen(path.c_str(), "rb");
    if (f == nullptr)
        return false;
    std::vector<uint8_t> bytes;
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
        bytes.insert(bytes.end(), buf, buf + n);
    std::fclose(f);
    if (bytes.size() < 12 || std::memcmp(bytes.data(), "RIFF", 4) != 0 || std::memcmp(bytes.data() + 8, "WAVE", 4) != 0)
        return false;
    int channels = 0, bits = 0, format = 0, rate = 0;
    size_t p = 12;
    while (p + 8 <= bytes.size())
    {
        const uint32_t size = get32(&bytes[p + 4]);
        const uint8_t* body = &bytes[p + 8];
        if (std::memcmp(&bytes[p], "fmt ", 4) == 0 && size >= 16)
        {
            format = get16(body);
            channels = get16(body + 2);
            rate = int(get32(body + 4));
            bits = get16(body + 14);
        }
        else if (std::memcmp(&bytes[p], "data", 4) == 0)
        {
            if (format != 1 || bits != 16 || (channels != 1 && channels != 2))
                return false;
            const size_t avail = std::min<size_t>(size, bytes.size() - (p + 8));
            const size_t frames = avail / (2 * channels);
            stereo.resize(frames * 2);
            for (size_t i = 0; i < frames; ++i)
            {
                const int16_t l = int16_t(get16(body + i * 2 * channels));
                const int16_t r = channels == 2 ? int16_t(get16(body + i * 4 + 2)) : l;
                stereo[2 * i] = l;
                stereo[2 * i + 1] = r;
            }
            if (rateOut != nullptr)
                *rateOut = rate;
            return true;
        }
        p += 8 + size + (size & 1);
    }
    return false;
}

// ---------------------------------------------------------------- WavDevice
bool WavDevice::start(AudioRenderer& r, const std::string& path, int frames)
{
    if (!writer.open(path))
    {
        PLOG_E(kTag, "cannot write %s", path.c_str());
        return false;
    }
    renderer = &r;
    bufferFrames = frames;
    running = true;
    thread = std::thread([this] { run(); });
    PLOG_I(kTag, "output: WAV file %s (device buffer %d frames, real-time pace)", path.c_str(), bufferFrames);
    return true;
}

void WavDevice::stop()
{
    if (!running.exchange(false))
        return;
    if (thread.joinable())
        thread.join();
    writer.close();
    if (lateWakes.load() > 0)
        PLOG_I(kTag, "WAV device: %llu late wake-ups of its own thread (not underruns)",
               static_cast<unsigned long long>(lateWakes.load()));
}

void WavDevice::flush()
{
    std::lock_guard<std::mutex> lock(writeMutex);
    writer.flush();
}

void WavDevice::run()
{
    using Clock = std::chrono::steady_clock;
    const auto period = std::chrono::duration_cast<Clock::duration>(
      std::chrono::duration<double>(double(bufferFrames) / AudioRenderer::kSampleRate));
    std::vector<int16_t> buf(size_t(bufferFrames) * 2);
    setupCardThread(1e9 * bufferFrames / AudioRenderer::kSampleRate);
    auto next = Clock::now();
    while (running.load(std::memory_order_relaxed))
    {
        next += period;
        std::this_thread::sleep_until(next);
        // A card consumes at a steady rate: a wake-up a little late keeps the schedule, so the next one comes
        // sooner and the rate stays exact. Only a wake-up more than half a period late gives up the missed time and
        // carries on from now, so two requests never come back to back (the renderer would take them for a burst).
        // The file stays continuous.
        const auto now = Clock::now();
        if (now > next + period / 2)
        {
            next = now;
            lateWakes.fetch_add(1, std::memory_order_relaxed);
        }
        renderer->pull(buf.data(), bufferFrames);
        {
            std::lock_guard<std::mutex> lock(writeMutex); // only against flush() from a test
            writer.write(buf.data(), bufferFrames);
        }
        writtenFrames.fetch_add(uint64_t(bufferFrames), std::memory_order_relaxed);
    }
}

// ---------------------------------------------------------------- WavFileInput
bool WavFileInput::open(const std::string& path, bool l)
{
    loop = l;
    int rate = 0;
    if (!readWav(path, data, &rate) || data.empty())
    {
        PLOG_E(kTag, "cannot read input WAV %s (16-bit PCM, mono/stereo)", path.c_str());
        return false;
    }
    if (rate != AudioRenderer::kSampleRate)
        PLOG_W(kTag, "%s is %d Hz, played as 44100 Hz", path.c_str(), rate);
    PLOG_I(kTag, "input: WAV file %s (%.2f s%s)", path.c_str(), data.size() / 2.0 / AudioRenderer::kSampleRate,
           loop ? ", looped" : "");
    return true;
}

int WavFileInput::read(int16_t* out, int frames)
{
    const uint64_t total = data.size() / 2;
    uint64_t p = cursor;
    int done = 0;
    while (done < frames)
    {
        if (p >= total)
        {
            if (!loop)
                break;
            p = 0;
        }
        const int n = int(std::min<uint64_t>(uint64_t(frames - done), total - p));
        std::memcpy(out + done * 2, &data[p * 2], size_t(n) * 2 * sizeof(int16_t));
        done += n;
        p += uint64_t(n);
    }
    cursor = p;
    pos.fetch_add(uint64_t(done), std::memory_order_relaxed);
    return done;
}

} // namespace polypi
