// Where the firmware's sound goes: the render thread (the device's I2S interrupt) feeding the sound
// card through SDL or a WAV file at the card's pace, or NullAudio (render and discard), or nothing.
#pragma once

#include "audio/AudioFiles.h"
#include "audio/AudioRenderer.h"
#include "audio/NullAudio.h"
#include "frontend/SdlAudio.h"

#include <string>

class PlatformImpl;
class Tracker;

namespace polypi
{
class AudioOutput
{
  public:
    struct Options
    {
        std::string kind;        // sdl, wav, null or none
        SdlAudio::Options sdl;
        AudioRenderer::Options render;
        std::string file;        // --audio-file: the WAV of "wav", or a copy of what the card plays
        std::string inputFile;   // --audio-in-file: WAV played into the codec input
    };

    // Starts the sound. A missing sound card falls back to "null" (kind() tells). False: cannot run.
    bool start(Tracker* tracker, PlatformImpl* platform, Options options);
    const std::string& kind() const { return kind_; }
    // The device buffer in use (0 without a device): the setting, or more where the card needs it.
    int bufferFrames() const { return bufferFrames_; }

    // Logs the periodic status line (render thread or NullAudio).
    void logStatus();

    // Normal end: stops every thread and finishes the files.
    void stop();
    // The firmware is ending the program from inside its own code: only finish the files.
    void closeFiles();

  private:
    std::string kind_ = "none";
    int bufferFrames_ = 0;
    NullAudio nullAudio;
    AudioRenderer renderer;
    SdlAudio sdlAudio;
    WavDevice wavDevice;
    WavFileInput fileInput;
    WavWriter tee;
};
} // namespace polypi
