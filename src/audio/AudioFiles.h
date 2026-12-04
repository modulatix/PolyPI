// WAV files for the audio pipeline: WavDevice plays the role of the sound card for tests (pulls from
// AudioRenderer at the device's pace, in device-sized buffers, and writes exactly what a card would
// get, silence of underruns included); WavFileInput feeds the codec input from a file (Sample Rec
// checks without a microphone). 16-bit PCM, 44100 Hz.
#pragma once

#include "audio/AudioRenderer.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace polypi
{

class WavWriter
{
  public:
    ~WavWriter() { close(); }
    bool open(const std::string& path, int channels = 2, int rate = AudioRenderer::kSampleRate);
    void write(const int16_t* interleaved, int frames);
    void close(); // patches the header sizes
    void flush(); // file data and current sizes in the header, stays open
    bool isOpen() const { return file != nullptr; }
    uint64_t frames() const { return framesWritten; }

  private:
    FILE* file = nullptr;
    int channels = 2;
    uint64_t framesWritten = 0;
};

// Reads a 16-bit PCM WAV (mono or stereo) into interleaved stereo. Other rates are accepted as is
// (no resampling: test material is 44100 Hz).
bool readWav(const std::string& path, std::vector<int16_t>& stereo, int* rate = nullptr);

// A sound card that is a file: a thread pulls bufferFrames every bufferFrames/44100 s.
class WavDevice
{
  public:
    ~WavDevice() { stop(); }
    bool start(AudioRenderer& renderer, const std::string& path, int bufferFrames);
    void stop();
    uint64_t frames() const { return writtenFrames.load(); }
    // Pushes what was written so far to the file (the header is fixed on stop()).
    void flush();

  private:
    void run();
    AudioRenderer* renderer = nullptr;
    WavWriter writer;
    int bufferFrames = 256;
    std::atomic<bool> running{ false };
    std::atomic<uint64_t> writtenFrames{ 0 };
    std::atomic<uint64_t> lateWakes{ 0 };
    std::mutex writeMutex;
    std::thread thread;
};

// Codec input from a WAV file, looped (or once, then silence).
class WavFileInput final : public AudioInputSource
{
  public:
    bool open(const std::string& path, bool loop = true);
    int read(int16_t* interleaved, int frames) override;
    // Interleaved stereo frames handed to the firmware so far.
    uint64_t position() const { return pos.load(); }
    const std::vector<int16_t>& samples() const { return data; }

  private:
    std::vector<int16_t> data;
    std::atomic<uint64_t> pos{ 0 };
    uint64_t cursor = 0; // frame in the file (render thread only)
    bool loop = true;
};

} // namespace polypi
