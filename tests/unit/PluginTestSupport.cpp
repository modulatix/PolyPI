#include "PluginTestSupport.h"

#include "platform/HardwareGlue.h"
#include "TrackerImpl.h"
#include "fileManager.h"
#include "fileManagerDefs.h"
#include "mtSequencer.h"
#include "mtStructs.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <sys/stat.h>
#include <thread>

namespace plugintest
{
const char* kTag = "pluginstest";
int failures = 0;

namespace
{
PlatformImpl* gPlatform = nullptr;
Tracker* gTracker = nullptr;
polypi::AudioRenderer gRenderer;
polypi::WavDevice gDevice;
} // namespace

PlatformImpl& platform()
{
    return *gPlatform;
}

polypi::WavDevice& device()
{
    return gDevice;
}

Synth& boot(const std::string& card, const std::string& out, const char* logName, std::optional<std::string> pluginsDir)
{
    ::mkdir(out.c_str(), 0777);
    ::setenv("HOME", out.c_str(), 1); // macOS: PluginModule's copies go there, not into the user's cache
    polypi::logSetLevel(polypi::LogLevel::kInfo);
    polypi::logOpenFile(out + "/" + logName);
    PlatformImpl::Options options;
    options.display = PlatformImpl::DisplayKind::kNull;
    options.sdRoot = card;
    options.configBinPath = out + "/config.bin";
    options.pluginsDir = std::move(pluginsDir);
    static PlatformImpl platform(options);
    gPlatform = &platform;
    polypi::setGluePlatform(&platform);

    gTracker = Tracker::getInstance();
    if (auto startDisplay = gTracker->getStartDisplayFunc())
        startDisplay(&platform);
    platform.init();
    gTracker->init(&platform);
    gRenderer.start(gTracker, &platform, polypi::AudioRenderer::Options());
    EXPECT(gDevice.start(gRenderer, out + "/output.wav", 256));
    runFor(3.0); // start screen -> pattern editor
    return TrackerImpl::getInstance()->getSynth();
}

void finish()
{
    gDevice.stop();
    gRenderer.stop();
    PLOG_I(kTag, "%s (%d failure(s))", failures == 0 ? "PASS" : "FAILED", failures);
    polypi::logClose();
    std::fflush(nullptr);
    std::_Exit(failures == 0 ? 0 : 1);
}

void step()
{
    gPlatform->update();
    gTracker->update();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

void runFor(double seconds)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (std::chrono::steady_clock::now() < end)
        step();
}

uint8_t waitFileManager(const char* what, double timeoutSeconds)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    uint8_t last = newFileManager.getStatus();
    auto idleSince = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() < end)
    {
        if (last == fmIdle && std::chrono::steady_clock::now() - idleSince > std::chrono::milliseconds(500))
            return fmIdle;
        step();
        const uint8_t s = newFileManager.getStatus();
        if (s >= fmLoadEnd)
        {
            PLOG_I(kTag, "%s: status %d", what, s);
            newFileManager.clearStatus();
            runFor(0.2);
            return s;
        }
        if (s == fmIdle && last != fmIdle)
        {
            runFor(0.2);
            return fmIdle;
        }
        last = s;
    }
    PLOG_E(kTag, "%s: timeout (status %d)", what, newFileManager.getStatus());
    return fmError;
}

Level measure(const int16_t* s, size_t samples)
{
    Level m;
    double sum = 0, total = 0;
    for (size_t i = 0; i < samples; ++i)
    {
        const int v = s[i];
        sum += double(v) * v;
        total += v;
        m.peak = std::max(m.peak, std::abs(v));
        if (v >= 32767 || v <= -32767)
            ++m.clipped;
    }
    m.rms = samples > 0 ? std::sqrt(sum / samples) : 0;
    m.mean = samples > 0 ? total / samples : 0;
    return m;
}

std::vector<int16_t> cardOutput(const std::string& out, uint64_t from, uint64_t to)
{
    gDevice.flush();
    std::vector<int16_t> wav;
    polypi::readWav(out + "/output.wav", wav);
    to = std::min<uint64_t>(to, wav.size() / 2);
    if (from >= to)
        return {};
    return std::vector<int16_t>(wav.begin() + 2 * from, wav.begin() + 2 * to);
}

void writeWav(const std::string& path, const std::vector<int16_t>& stereo)
{
    polypi::WavWriter w;
    if (w.open(path, 2))
    {
        w.write(stereo.data(), int(stereo.size() / 2));
        w.close();
    }
}

bool writeStereo(const std::string& path, const std::vector<float>& l, const std::vector<float>& r)
{
    std::vector<int16_t> s(l.size() * 2);
    for (size_t i = 0; i < l.size(); ++i)
    {
        s[2 * i] = int16_t(std::lround(std::clamp(l[i], -1.0f, 1.0f) * 32000.0f));
        s[2 * i + 1] = int16_t(std::lround(std::clamp(r[i], -1.0f, 1.0f) * 32000.0f));
    }
    polypi::WavWriter w;
    if (!w.open(path, 2))
        return false;
    w.write(s.data(), int(l.size()));
    w.close();
    return true;
}

std::string engineList(Synth& synth)
{
    std::string list;
    for (size_t i = 0; i < synth.getSynthTypes().size(); ++i)
        list += (list.empty() ? "" : ", ") + synth.getInstrumentTypeName(int(i)) + " (" +
                std::to_string(*synth.getSynthTypes()[i]) + ")";
    return list;
}

int engineId(Synth& synth, const std::string& code)
{
    for (size_t i = 0; i < synth.getSynthTypes().size(); ++i)
        if (synth.getInstrumentTypeName(int(i)) == code)
            return int(*synth.getSynthTypes()[i]);
    return -1;
}

void writeSynthLine()
{
    Sequencer::strPattern* pattern = sequencer.getActualPattern();
    for (int t = 0; t < 8; ++t)
    {
        pattern->track[t].length = 15;
        for (int s = 0; s < 16; ++s)
            pattern->track[t].step[s].note = Sequencer::STEP_NOTE_EMPTY;
    }
    const int line[16] = { 48, -1, 55, -1, 60, -1, 55, 63, 48, -1, 58, -1, 60, 62, 63, -1 };
    for (int s = 0; s < 16; ++s)
    {
        if (line[s] < 0)
            continue;
        pattern->track[0].step[s].note = int8_t(line[s]);
        pattern->track[0].step[s].instrument = uint8_t(SYNTH_INSTRUMENTS_START_IDX + kPart);
    }
    newFileManager.setActualPatternStructChanged();
}

bool selectEngine(Synth& synth, int typeId)
{
    const auto& types = synth.getSynthTypes();
    if (std::find(types.begin(), types.end(), static_cast<polysynth::InstrumentTypeId>(typeId)) == types.end())
        return false;
    for (int p = 0; p < kSynthParts; ++p)
        if (p != kPart)
            synth.setVoiceCount(p, 0);
    synth.setInstrumentType(kPart, static_cast<polysynth::InstrumentTypeId>(typeId));
    synth.setVoiceCount(kPart, std::min(4, synth.getMaxVoiceCount(kPart)));
    mtProject.values.synthPart[kPart].synthType = synth.getInstrumentTypeIdx(kPart);
    mtProject.values.synthPart[kPart].voiceCount = synth.getMaxVoiceCount(kPart) > 0 ? 4 : 0;
    return true;
}

Level playEngine(const char* label, const std::string& out, double seconds, bool audible)
{
    runFor(0.3);
    const uint64_t from = gDevice.frames();
    sequencer.playPattern();
    runFor(seconds);
    sequencer.stop();
    runFor(0.5);
    const uint64_t to = gDevice.frames();
    const std::vector<int16_t> pcm = cardOutput(out, from, to);
    writeWav(out + "/" + label + ".wav", pcm);
    const Level lv = measure(pcm.data(), pcm.size());
    PLOG_I(kTag, "%s: %.2f s, rms %.0f, peak %d, clipped samples %zu", label, pcm.size() / 2 / 44100.0, lv.rms,
           lv.peak, lv.clipped);
    EXPECT(pcm.size() / 2 > size_t(seconds * 44100 * 0.9));
    if (audible)
        EXPECT(lv.rms > 100);  // not silence (-50 dBFS; OXIDE's init patch without a sample is a quiet pad)
    EXPECT(lv.peak < 32767); // not clipped
    EXPECT(lv.clipped == 0);
    return lv;
}
} // namespace plugintest
