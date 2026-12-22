#include "frontend/SdlAudio.h"

#include "audio/AlsaCards.h"
#include "audio/AudioFiles.h"
#include "platform/Log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#ifdef __linux__
#include <pthread.h>
#include <sched.h>
#endif
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace polypi
{
namespace
{
const char* kTag = "audio";

SDL_AudioSpec ourSpec()
{
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16;
    spec.channels = 2;
    spec.freq = AudioRenderer::kSampleRate;
    return spec;
}

std::string lower(std::string s)
{
    for (char& c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// "" / "default" -> the default device; a number -> that index of the list; else the first device whose
// name contains the text (case-insensitive). 0 if nothing matches.
SDL_AudioDeviceID findDevice(bool recording, const std::string& want)
{
    const SDL_AudioDeviceID def =
      recording ? SDL_AUDIO_DEVICE_DEFAULT_RECORDING : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    if (want.empty() || lower(want) == "default")
        return def;
    int count = 0;
    SDL_AudioDeviceID* ids = recording ? SDL_GetAudioRecordingDevices(&count) : SDL_GetAudioPlaybackDevices(&count);
    SDL_AudioDeviceID found = 0;
    char* end = nullptr;
    const long index = std::strtol(want.c_str(), &end, 10);
    if (end != want.c_str() && *end == '\0')
    {
        if (index >= 0 && index < count)
            found = ids[index];
    }
    else
    {
        const std::string w = lower(want);
        for (int i = 0; i < count && found == 0; ++i)
        {
            const char* name = SDL_GetAudioDeviceName(ids[i]);
            if (name != nullptr && lower(name).find(w) != std::string::npos)
                found = ids[i];
        }
    }
    SDL_free(ids);
    return found;
}

bool alsaDriver(const std::string& sdlDriver)
{
#ifdef __linux__
    return sdlDriver.empty() || lower(sdlDriver) == "alsa";
#else
    (void)sdlDriver;
    return false;
#endif
}

// [audio] device = hdmi / jack / usb / card:<id> / alsa:<pcm> (AlsaCards.h): SDL opens its "default" device,
// which the ALSA hint points at that PCM. Other values go to findDevice() unchanged. A missing card
// (HDMI without a monitor, USB card unplugged) falls back to the default device: sound beats silence.
// A card by name is an ALSA device: with no [audio] sdl_driver, SDL is told to use ALSA, or it would take
// PipeWire / PulseAudio wherever they run (a desktop image booted to the console has them too).
std::string routeAlias(bool recording, const std::string& want, const std::string& sdlDriver, std::string& pcm)
{
    pcm.clear();
    if (!alsaDriver(sdlDriver) || !alsa::isAlias(want))
        return want;
    if (sdlDriver.empty())
        SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "alsa");
    std::string why;
    pcm = alsa::resolvePcm(want, alsa::listCards(), &why);
    if (pcm.empty())
    {
        PLOG_W(kTag, "%s device '%s': %s - using the default device", recording ? "capture" : "playback",
               want.c_str(), why.c_str());
        return "default";
    }
    SDL_SetHint(recording ? SDL_HINT_AUDIO_ALSA_DEFAULT_RECORDING_DEVICE : SDL_HINT_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE,
                pcm.c_str());
    return "default";
}

std::string describe(SDL_AudioStream* stream)
{
    const SDL_AudioDeviceID dev = SDL_GetAudioStreamDevice(stream);
    SDL_AudioSpec spec{};
    int frames = 0;
    const char* name = SDL_GetAudioDeviceName(dev);
    char buf[256];
    if (SDL_GetAudioDeviceFormat(dev, &spec, &frames))
        std::snprintf(buf, sizeof(buf), "'%s', device %d Hz %d ch, buffer %d frames%s", name ? name : "?", spec.freq,
                      spec.channels, frames, spec.freq != AudioRenderer::kSampleRate ? " (SDL resamples 44100)" : "");
    else
        std::snprintf(buf, sizeof(buf), "'%s'", name ? name : "?");
    return buf;
}
} // namespace

// Capture -> codec input, on the render thread. Keeps the input latency bounded: waits for two blocks
// before starting, drops the excess when the capture clock runs ahead of the playback clock.
class SdlAudio::CaptureInput final : public AudioInputSource
{
  public:
    CaptureInput(SDL_AudioStream* s, int bufferFrames) : stream(s) { fitPlayback(bufferFrames); }
    // The playback device's buffer: the render thread reads the input in bursts of that size.
    void fitPlayback(int bufferFrames) { slack = bufferFrames * 2 + 512; }
    int read(int16_t* out, int frames) override
    {
        const int bytesPerFrame = 4;
        int avail = SDL_GetAudioStreamAvailable(stream) / bytesPerFrame;
        if (!primed)
        {
            if (avail < threshold)
                return 0;
            primed = true;
        }
        if (avail > threshold + slack)
        {
            // Capture clock ahead of playback: drop the excess in fixed chunks (no allocation here).
            int16_t drop[AudioRenderer::kBlockFrames * 2];
            int excess = avail - threshold;
            while (excess > 0)
            {
                const int n = std::min(excess, AudioRenderer::kBlockFrames);
                if (SDL_GetAudioStreamData(stream, drop, n * bytesPerFrame) <= 0)
                    break;
                excess -= n;
            }
            avail = threshold;
        }
        const int want = std::min(avail, frames);
        const int got = std::max(0, SDL_GetAudioStreamData(stream, out, want * bytesPerFrame) / bytesPerFrame);
        if (got < frames)
        {
            // The device delivers in bursts bigger than our margin: wait for more before reading again.
            primed = false;
            threshold = std::min(threshold + AudioRenderer::kBlockFrames, 4096);
        }
        return got;
    }

  private:
    SDL_AudioStream* stream;
    int slack = 0;
    int threshold = 2 * AudioRenderer::kBlockFrames; // grows to the capture device's burst size
    bool primed = false;
};

void SdlAudio::playbackCallback(void* userdata, SDL_AudioStream* stream, int additional, int)
{
    auto* self = static_cast<SdlAudio*>(userdata);
#ifdef __linux__
    // SDL raises its device thread only through rtkit (D-Bus), which a console Pi does not have: the
    // thread stays at normal priority, polls ALSA with sleeps of up to 5 ms and misses the deadline when
    // the screen emulation keeps the CPUs busy (ALSA xruns on a Pi 2, docs/raspberry-pi.md). This callback
    // runs on that thread: make it real-time like our render thread, once.
    if (self->deviceRtPriority > 0 && !self->deviceThreadTuned.exchange(true))
    {
        // Where rtkit runs (desktop images, also booted to the console), SDL has already asked it for a
        // higher priority: rtkit marks the thread SCHED_RESET_ON_FORK, which an unprivileged process may
        // not clear, so the flag is kept (asked of the kernel: glibc's pthread_getschedparam caches the
        // policy and misses rtkit's change). A thread rtkit already made real-time stays as it is.
        const int policy = sched_getscheduler(0);
        const int resetOnFork = policy > 0 ? (policy & SCHED_RESET_ON_FORK) : 0;
        const int base = policy > 0 ? (policy & ~SCHED_RESET_ON_FORK) : SCHED_OTHER;
        sched_param sp{};
        sp.sched_priority = std::clamp(self->deviceRtPriority, sched_get_priority_min(SCHED_FIFO),
                                       sched_get_priority_max(SCHED_FIFO));
        if (base == SCHED_FIFO || base == SCHED_RR)
            PLOG_I(kTag, "SDL device thread: already real-time (rtkit)");
        else if (sched_setscheduler(0, SCHED_FIFO | resetOnFork, &sp) == 0)
            PLOG_I(kTag, "SDL device thread: SCHED_FIFO %d", sp.sched_priority);
        else
            PLOG_W(kTag, "SDL device thread stays at normal priority (SCHED_FIFO refused: %s)", std::strerror(errno));
    }
#endif
    if (self->asksWhenFree)
        self->renderer->cardAsks();
    constexpr int kChunk = 1024;
    int16_t buf[kChunk * 2];
    int frames = additional / 4;
    while (frames > 0)
    {
        const int n = std::min(frames, kChunk);
        self->renderer->pull(buf, n);
        if (self->tee != nullptr)
            self->tee->write(buf, n);
        SDL_PutAudioStreamData(stream, buf, n * 4);
        frames -= n;
    }
}

bool SdlAudio::open(AudioRenderer& r, const Options& o)
{
    renderer = &r;
    // Just above the render thread (70 by default): it only copies the ring to ALSA.
    deviceRtPriority = o.rtPriority < 0 ? 71 : (o.rtPriority == 0 ? 0 : std::min(o.rtPriority + 1, 99));
    if (!o.sdlDriver.empty())
        SDL_SetHint(SDL_HINT_AUDIO_DRIVER, o.sdlDriver.c_str());
    std::string outPcm, inPcm;
    const std::string outWant = routeAlias(false, o.device, o.sdlDriver, outPcm);
    const std::string inWant = routeAlias(true, o.inputDevice, o.sdlDriver, inPcm);
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, std::to_string(o.bufferFrames).c_str());
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
    {
        PLOG_E(kTag, "SDL audio: %s", SDL_GetError());
        return false;
    }
    initialized = true;
    // PipeWire / PulseAudio call back on the sound client's own thread, which the server schedules
    // (rtkit): leave its priority alone; only SDL's own ALSA device thread is raised.
    const char* current = SDL_GetCurrentAudioDriver();
    if (current == nullptr || std::strcmp(current, "alsa") != 0)
        deviceRtPriority = 0;

    const SDL_AudioSpec spec = ourSpec();
    // Capture first: on macOS a capture device that failed to start (no microphone permission yet) left a
    // playback stream opened before it without callbacks.
    if (o.input)
    {
        const SDL_AudioDeviceID in = findDevice(true, inWant);
        if (in == 0)
            PLOG_W(kTag, "no capture device matches '%s': input is silent", o.inputDevice.c_str());
        else if ((capture = SDL_OpenAudioDeviceStream(in, &spec, nullptr, nullptr)) == nullptr)
            PLOG_W(kTag, "cannot open the capture device (%s): input is silent", SDL_GetError());
        else
        {
            captureInput = new CaptureInput(capture, o.bufferFrames);
            renderer->setInput(captureInput);
            PLOG_I(kTag, "input: SDL %s%s%s", describe(capture).c_str(), inPcm.empty() ? "" : ", ALSA PCM ",
                   inPcm.c_str());
        }
    }
    else
        PLOG_I(kTag, "input: off ([audio] input = on to record from the sound card)");
    const SDL_AudioDeviceID out = findDevice(false, outWant);
    if (out == 0)
    {
        PLOG_E(kTag, "no playback device matches '%s' (polypi --list-audio-devices)", o.device.c_str());
        return false;
    }
    // The buffer for the output about to be opened (SDL reads the hint at every open).
    const auto setPlaybackFrames = [&](const std::string& output) {
        const int least = current != nullptr && std::strcmp(current, "alsa") == 0
                            ? alsa::minBufferFrames(output, alsa::listCards())
                            : 0;
        deviceFrames = std::max(o.bufferFrames, least);
        SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, std::to_string(deviceFrames).c_str());
        if (deviceFrames != o.bufferFrames)
            PLOG_I(kTag, "the 3.5 mm output needs a bigger buffer: %d frames instead of %d", deviceFrames, o.bufferFrames);
    };
    const char* outName = out == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK ? nullptr : SDL_GetAudioDeviceName(out);
    setPlaybackFrames(outName != nullptr ? outName : outPcm);
    // A card by name may still be held for a moment by the desktop's sound server (PipeWire closes an idle
    // card after ~5 s): switching from the desktop to the console found HDMI "Device or resource busy".
    const uint64_t busySince = SDL_GetTicks();
    bool busyLogged = false;
    while ((playback = SDL_OpenAudioDeviceStream(out, &spec, playbackCallback, this)) == nullptr && !outPcm.empty() &&
           std::strstr(SDL_GetError(), "busy") != nullptr && SDL_GetTicks() - busySince < 6000)
    {
        if (!busyLogged)
            PLOG_W(kTag, "%s is busy (%s): waiting for it", outPcm.c_str(), SDL_GetError());
        busyLogged = true;
        SDL_Delay(250);
    }
    if (busyLogged && playback != nullptr)
        PLOG_I(kTag, "%s free after %.1f s", outPcm.c_str(), (SDL_GetTicks() - busySince) / 1000.0);
    if (playback == nullptr && !outPcm.empty())
    {
        // A card by name that is there but refuses to play (an HDMI port without a screen: vc4-hdmi says
        // "Unknown error 524"): the HDMI port with a screen, else ALSA's own default device (on a Pi 4 that
        // is HDMI 1 again) - sound beats silence.
        const std::string screenPort = alsa::resolvePcm("hdmi", alsa::listCards());
        for (const std::string& next : { screenPort, std::string() })
        {
            if (playback != nullptr || next == outPcm)
                continue;
            PLOG_W(kTag, "cannot open %s (%s): trying %s", outPcm.c_str(), SDL_GetError(),
                   next.empty() ? "the default device" : next.c_str());
            if (next.empty())
                SDL_ResetHint(SDL_HINT_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE);
            else
                SDL_SetHint(SDL_HINT_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE, next.c_str());
            outPcm = next;
            setPlaybackFrames(outPcm);
            playback = SDL_OpenAudioDeviceStream(out, &spec, playbackCallback, this);
        }
    }
    if (playback == nullptr)
    {
        PLOG_E(kTag, "cannot open the playback device: %s", SDL_GetError());
        return false;
    }
    if (captureInput != nullptr)
        captureInput->fitPlayback(deviceFrames);
    // SDL's ALSA buffer is two periods: when one is free the card still holds the other.
    SDL_AudioSpec card{};
    int period = 0;
    asksWhenFree = current != nullptr && std::strcmp(current, "alsa") == 0 &&
                   SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(playback), &card, &period) && card.freq > 0;
    if (asksWhenFree)
        renderer->setCardHolds(static_cast<int>(int64_t(period) * AudioRenderer::kSampleRate / card.freq));
    PLOG_I(kTag, "output: SDL %s, %s%s%s", SDL_GetCurrentAudioDriver(), describe(playback).c_str(),
           outPcm.empty() ? "" : ", ALSA PCM ", outPcm.c_str());

    return true;
}

void SdlAudio::resume()
{
    if (capture != nullptr)
        SDL_ResumeAudioStreamDevice(capture);
    if (playback != nullptr)
        SDL_ResumeAudioStreamDevice(playback);
}

void SdlAudio::shutdown()
{
    // Destroying the stream waits for a running callback; the callback never blocks.
    if (playback != nullptr)
        SDL_DestroyAudioStream(playback);
    playback = nullptr;
    if (capture != nullptr)
        SDL_DestroyAudioStream(capture);
    capture = nullptr;
    // captureInput stays allocated: the render thread may be detached and still hold the pointer.
    if (initialized)
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    initialized = false;
}

void SdlAudio::listDevices(const Options& o)
{
    const std::string& sdlDriver = o.sdlDriver;
    if (!sdlDriver.empty())
        SDL_SetHint(SDL_HINT_AUDIO_DRIVER, sdlDriver.c_str());
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
    {
        std::printf("SDL audio: %s\n", SDL_GetError());
        return;
    }
    std::printf("SDL audio driver: %s\n", SDL_GetCurrentAudioDriver());
    for (int rec = 0; rec < 2; ++rec)
    {
        int count = 0;
        SDL_AudioDeviceID* ids = rec ? SDL_GetAudioRecordingDevices(&count) : SDL_GetAudioPlaybackDevices(&count);
        std::printf("%s devices ([audio] %s = index or part of the name):\n", rec ? "Capture" : "Playback",
                    rec ? o.inputDeviceKey.c_str() : o.deviceKey.c_str());
        for (int i = 0; i < count; ++i)
        {
            SDL_AudioSpec spec{};
            int frames = 0;
            SDL_GetAudioDeviceFormat(ids[i], &spec, &frames);
            std::printf("  %d: %s (%d Hz, %d ch)\n", i, SDL_GetAudioDeviceName(ids[i]), spec.freq, spec.channels);
        }
        if (count == 0)
            std::printf("  (none)\n");
        SDL_free(ids);
    }
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    if (alsaDriver(sdlDriver))
    {
        const auto cards = alsa::listCards();
        std::printf("ALSA outputs by name (recommended on the Pi; SDL's list above opens raw hw: devices):\n");
        for (const char* alias : { "hdmi", "hdmi1", "hdmi2", "jack", "usb" })
        {
            std::string why;
            const std::string pcm = alsa::resolvePcm(alias, cards, &why);
            std::printf("  %-6s %s\n", alias, pcm.empty() ? ("- " + why).c_str() : pcm.c_str());
        }
        for (const auto& c : cards)
            std::printf("  card:%s  %s (%s)\n", c.id.c_str(), alsa::resolvePcm("card:" + c.id, cards).c_str(),
                        c.name.c_str());
        std::printf("  alsa:<pcm>  any ALSA PCM (aplay -L)\n");
    }
}

} // namespace polypi
