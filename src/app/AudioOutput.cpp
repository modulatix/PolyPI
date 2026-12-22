#include "app/AudioOutput.h"

#include "config/PortConfig.h"
#include "platform/Log.h"
#include "platform/PlatformImpl.h"

namespace polypi
{
namespace
{
const char* kTag = "main";
}

bool AudioOutput::start(Tracker* tracker, PlatformImpl* platform, Options o)
{
    kind_ = o.kind;
    if (kind_ == "sdl" || kind_ == "wav")
    {
        if (!o.inputFile.empty())
        {
            if (!fileInput.open(expandUser(o.inputFile)))
                return false;
            renderer.setInput(&fileInput);
            o.sdl.input = false;
        }
        if (kind_ == "sdl" && !sdlAudio.open(renderer, o.sdl))
        {
            PLOG_W(kTag, "no sound card: rendering audio without output (--audio null)");
            sdlAudio.shutdown();
            kind_ = "null";
        }
        if (kind_ == "sdl")
            o.render.bufferFrames = sdlAudio.playbackFrames(); // the card may need more than the setting
    }
    if (kind_ == "sdl" || kind_ == "wav")
    {
        bufferFrames_ = o.render.bufferFrames;
        renderer.start(tracker, platform, o.render);
        PLOG_I(kTag, "audio: 44100 Hz, buffer %d frames, %d frames queued (%.1f ms), render thread %s",
               o.render.bufferFrames, renderer.ringTargetFrames(),
               1000.0 * (o.render.bufferFrames + renderer.ringTargetFrames()) / 44100.0,
               renderer.schedulingInfo().c_str());
        if (kind_ == "sdl")
        {
            if (!o.file.empty())
            {
                if (tee.open(expandUser(o.file)))
                    sdlAudio.setTee(&tee);
                else
                    PLOG_E(kTag, "cannot write %s", o.file.c_str());
            }
            sdlAudio.resume();
        }
        else if (!wavDevice.start(renderer, expandUser(o.file), o.render.bufferFrames))
            return false;
    }
    else if (kind_ == "null")
        nullAudio.start(tracker);
    return true;
}

void AudioOutput::logStatus()
{
    if (renderer.running())
    {
        const uint64_t before = renderer.underrunCount();
        const std::string line = renderer.statusLine();
        if (renderer.underrunCount() != before)
            PLOG_W("audio", "%s", line.c_str());
        else
            PLOG_I("audio", "%s", line.c_str());
    }
    else if (kind_ == "null")
        PLOG_I("audio", "null: %llu blocks (max %u us, overruns %llu)",
               static_cast<unsigned long long>(nullAudio.blocks()), nullAudio.maxBlockUs(),
               static_cast<unsigned long long>(nullAudio.overruns()));
}

void AudioOutput::stop()
{
    nullAudio.stop();
    if (renderer.running())
        PLOG_I("audio", "%s", renderer.statusLine().c_str());
    sdlAudio.shutdown();
    wavDevice.stop();
    renderer.stop();
    tee.close();
}

void AudioOutput::closeFiles()
{
    sdlAudio.shutdown();
    wavDevice.stop();
    tee.close();
}
} // namespace polypi
