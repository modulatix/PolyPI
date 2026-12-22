// Sound card through SDL3 (ALSA on the Pi, CoreAudio on the Mac): an SDL_AudioStream whose callback
// pulls frames from AudioRenderer (never blocks, never calls the firmware), and optionally a capture
// stream that feeds the codec input (Sample Rec, line-in monitor). 44100 Hz, int16 stereo on our side;
// SDL converts if the card runs at another rate (e.g. 48 kHz HDMI).
#pragma once

#include "audio/AudioRenderer.h"

#include <atomic>
#include <string>

struct SDL_AudioStream;

namespace polypi
{

class WavWriter;

class SdlAudio
{
  public:
    struct Options
    {
        std::string sdlDriver;     // SDL audio driver (alsa, coreaudio...); empty: SDL's choice
        std::string device;        // playback device: empty/"default", index from --list-audio-devices, or name part
        std::string inputDevice;   // capture device, same forms
        std::string deviceKey = "device";            // the [audio] keys they came from (desktop_device in a
        std::string inputDeviceKey = "input_device"; // desktop session: Options.h desktopSession())
        bool input = true;         // open the capture device
        int bufferFrames = 256;    // device buffer (SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES); see playbackFrames()
        int rtPriority = -1;       // Linux: SCHED_FIFO for SDL's device thread: -1 auto (71), 0 off
    };

    ~SdlAudio() { shutdown(); }

    // Before AudioRenderer::start(): opens the devices (paused) and installs the capture input.
    bool open(AudioRenderer& renderer, const Options& options);
    // The playback buffer after open(): bufferFrames, or more for a card that cannot play with so little
    // (alsa::minBufferFrames(): the Pi's 3.5 mm output).
    int playbackFrames() const { return deviceFrames; }
    // After the ring is primed: starts pulling.
    void resume();
    void shutdown();
    // Also write everything sent to the card into a WAV (live check; optional).
    void setTee(WavWriter* writer) { tee = writer; }

    // Prints playback and capture devices to stdout (--list-audio-devices).
    static void listDevices(const Options& options);

  private:
    class CaptureInput;
    static void playbackCallback(void* self, SDL_AudioStream* stream, int additional, int total);

    AudioRenderer* renderer = nullptr;
    SDL_AudioStream* playback = nullptr;
    SDL_AudioStream* capture = nullptr;
    CaptureInput* captureInput = nullptr;
    WavWriter* tee = nullptr;
    bool initialized = false;
    int deviceFrames = 0;
    bool asksWhenFree = false;             // ALSA: a request comes as soon as a period is free
    int deviceRtPriority = 0;              // 0: leave SDL's device thread alone
    std::atomic<bool> deviceThreadTuned{ false };
};

} // namespace polypi
