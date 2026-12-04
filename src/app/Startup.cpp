#include "app/Startup.h"

#include "config/PortConfig.h"
#include "midi/MidiTime.h"
#include "midi/MidiVirtual.h"
#include "platform/Log.h"
#include "platform/PlatformImpl.h"

#include <cstdio>
#include <cstdlib>
#include <memory>

namespace polypi
{
namespace
{
const char* kTag = "main";
}

bool startMidi(PlatformImpl& platform, PortConfig& config, const std::string& cliBackend)
{
    midi::setAlignToAudio(config.getBool("midi", "align_to_audio", true));
    const std::string rt = config.getString("midi", "rt_priority", "auto");
    platform.midi().setRealtimePriority(rt == "auto" ? -1 : (rt == "off" ? 0 : std::atoi(rt.c_str())));
    std::string kind = cliBackend.empty() ? config.getString("midi", "backend", "auto") : cliBackend;
    if (kind == "auto")
        kind = midi::alsaAvailable() ? "alsa" : (midi::coreMidiAvailable() ? "coremidi" : "none");
    platform.midi().load(&config);
    std::unique_ptr<midi::Backend> backend;
    if (kind == "alsa")
    {
        backend = midi::createAlsaBackend(config.getBool("midi", "virtual_port", true));
        if (!backend)
            PLOG_W("midi", "this build has no ALSA: MIDI off (try --midi virtual)");
    }
    else if (kind == "coremidi")
    {
        backend = midi::createCoreMidiBackend(config.getBool("midi", "virtual_port", true));
        if (!backend)
            PLOG_W("midi", "this build has no CoreMIDI: MIDI off (try --midi virtual)");
    }
    else if (kind == "virtual")
    {
        // Made-up devices for trying the menu without hardware: virtual_devices = "KeyStep 32, Microfreak"
        auto v = std::make_unique<midi::VirtualMidiBackend>();
        std::string list = config.getString("midi", "virtual_devices", "Keyboard, Synth");
        size_t pos = 0;
        while (pos <= list.size())
        {
            size_t comma = list.find(',', pos);
            if (comma == std::string::npos)
                comma = list.size();
            std::string name = list.substr(pos, comma - pos);
            name.erase(0, name.find_first_not_of(' '));
            name.erase(name.find_last_not_of(' ') + 1);
            if (!name.empty())
                v->plug("virtual:" + name, name);
            pos = comma + 1;
        }
        backend = std::move(v);
    }
    else if (kind != "none" && kind != "off")
    {
        PLOG_E(kTag, "unknown MIDI backend '%s' (auto, alsa, coremidi, virtual or none)", kind.c_str());
        return false;
    }
    if (backend && !platform.midi().start(std::move(backend)))
        PLOG_W("midi", "MIDI backend '%s' did not start: MIDI off", kind.c_str());
    if (!platform.midi().running())
        PLOG_I("midi", "MIDI off");
    return true;
}

bool dumpFrame(PlatformImpl& platform, const std::string& path)
{
    ft81x::Emulator* chip = platform.displayChip();
    if (chip == nullptr)
    {
        PLOG_W(kTag, "--dump-frame needs --display ft81x");
        return false;
    }
    constexpr int kWidth = 800, kHeight = 480;
    FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr)
    {
        PLOG_E(kTag, "cannot write %s", path.c_str());
        return false;
    }
    std::fprintf(f, "P6\n%d %d\n255\n", kWidth, kHeight);
    const uint8_t* rgba = reinterpret_cast<const uint8_t*>(chip->framebuffer());
    for (int i = 0; i < kWidth * kHeight; ++i)
        std::fwrite(rgba + i * 4, 1, 3, f);
    std::fclose(f);
    PLOG_I(kTag, "screen (frame %u) saved to %s", chip->frameNumber(), path.c_str());
    return true;
}
} // namespace polypi
