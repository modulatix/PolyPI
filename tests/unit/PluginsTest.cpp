// Synth engines and Sample Editor effects compiled into the binary (src/native),
// with the firmware and the audio pipeline (AudioRenderer + a WAV file as the sound card, no SDL).
//
//   polypi_plugins_test <card dir> <out dir>
//   polypi_plugins_test --projects <card dir> <out dir> [--seconds N]
//
// 1. Engines: the firmware's synth type list is exactly the linked-in engines (CHIP, OXIDE and the
//    external ones of POLYPI_EXTRA_SYNTHS), none of the Cortex-M-only factory ones; CHIP has its hardware
//    type id 8.
// 2. Notes: synth part 1 is set to CHIP, then to OXIDE (without a sample: its built-in pad; then with a
//    generated WAV in its "Tape Sample" slot), the sequencer plays a 16-step line on it, and what the card
//    got (<out>/output.wav) is checked per engine: not silent, not clipped (no sample at full scale).
//    Each pass is also written to <out>/<engine>.wav. External engines get the same pass each.
// 3. Effects: every .ptfx stub the platform put into /System/Effects is loaded the way "Load Effect..."
//    does (PtfxManager::loadPluginFromPath), its parameters set to their defaults (file parameters get a
//    generated WAV, text parameters their default text), and run over a test sample with the Sample
//    Editor's engine (mtEffect::processSelection). Pass: loads, finishes, the result has sound and (for
//    effects that transform audio) differs from the input. Each result is written to <out>/fx-<name>.wav.
// --projects: opens every project in <card>/Projects (e.g. the stock demo card) and plays its song a few
//    seconds; reports, per project, the synth parts whose engine is not available (saved type id not linked
//    in). Pass: every project opens, plays, and the program does not crash.
#include "audio/AudioFiles.h"
#include "audio/AudioRenderer.h"
#include "platform/HardwareGlue.h"
#include "platform/Log.h"
#include "platform/PlatformImpl.h"
#include "SdPaths.h"
#include "Synth.h"
#include "TrackerImpl.h"
#include "fileManager.h"
#include "fileManagerDefs.h"
#include "mtEffectModular.h"
#include "mtSampleEditorEngine.h"
#include "mtSequencer.h"
#include "mtStructs.h"
#include "ptfx_loader.h"
#include "ptfx_manager.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstddef>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <thread>
#include <vector>

namespace polypi
{
std::vector<std::string> nativeSynthCodeNames(); // src/native/NativeSynths.cpp
}

namespace
{
const char* kTag = "pluginstest";
int failures = 0;

#define EXPECT(cond)                                                                               \
    do                                                                                             \
    {                                                                                              \
        if (!(cond))                                                                               \
        {                                                                                          \
            ++failures;                                                                            \
            PLOG_E(kTag, "FAIL %s:%d: %s", __FILE__, __LINE__, #cond);                             \
        }                                                                                          \
        else                                                                                       \
            PLOG_I(kTag, "ok: %s", #cond);                                                         \
    } while (0)

PlatformImpl* gPlatform = nullptr;
std::vector<int16_t> gInput; // the effects' test sample (stereo frames)
Tracker* gTracker = nullptr;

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

uint8_t waitFileManager(const char* what, double timeoutSeconds = 60)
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

// Test material: a 1.5 s stereo phrase (decaying saw notes, different in each channel), and a short
// percussive "IR"/modulator for the file parameters.
bool makeSamples(const std::string& dir)
{
    const float sr = 44100.0f;
    std::vector<float> l(int(1.5f * sr)), r(l.size());
    const float notes[4] = { 110.0f, 164.8f, 130.8f, 98.0f };
    for (size_t i = 0; i < l.size(); ++i)
    {
        const float t = i / sr;
        const int n = std::min(3, int(t / 0.375f));
        const float tn = t - n * 0.375f;
        const float env = std::min(1.0f, tn * 200.0f) * std::exp(-tn * 6.0f);
        const float f = notes[n];
        const float saw = 2.0f * (f * t - std::floor(f * t + 0.5f));
        l[i] = 0.45f * env * saw;
        r[i] = 0.45f * env * float(std::sin(2 * M_PI * f * 1.5 * t));
    }
    std::vector<float> ir(int(0.4f * sr)), irR(ir.size());
    uint32_t lcg = 777;
    for (size_t i = 0; i < ir.size(); ++i)
    {
        lcg = lcg * 1664525u + 1013904223u;
        ir[i] = 0.6f * std::exp(-(i / sr) * 12.0f) * (int16_t(lcg >> 16) / 32768.0f);
        irR[i] = ir[i];
    }
    ::mkdir(dir.c_str(), 0777);
    return writeStereo(dir + "/T8 Phrase.wav", l, r) && writeStereo(dir + "/T8 Impulse.wav", ir, irR);
}

struct Level
{
    double rms = 0;
    int peak = 0;
    size_t clipped = 0; // samples at full scale
};

Level measure(const int16_t* s, size_t samples)
{
    Level m;
    double sum = 0;
    for (size_t i = 0; i < samples; ++i)
    {
        const int v = s[i];
        sum += double(v) * v;
        m.peak = std::max(m.peak, std::abs(v));
        if (v >= 32767 || v <= -32767)
            ++m.clipped;
    }
    m.rms = samples > 0 ? std::sqrt(sum / samples) : 0;
    return m;
}

std::vector<int16_t> cardOutput(polypi::WavDevice& device, const std::string& out, uint64_t from, uint64_t to)
{
    device.flush();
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

// synthType of each synth part as saved in <project>/project.mt (the loader resets out-of-range settings
// to defaults, so mtProject cannot tell any more). Empty if the file is too short to have synth parts: an
// older project structure, from before the synths (the stock demo projects).
std::vector<int> savedSynthTypes(const std::string& projectDir)
{
    std::vector<int> out(kSynthInstrumentsCount, -1);
    FILE* f = std::fopen((projectDir + "/project.mt").c_str(), "rb");
    if (f == nullptr)
        return {};
    std::fseek(f, 0, SEEK_END);
    if (std::ftell(f) < long(sizeof(strProjectFile)))
    {
        std::fclose(f);
        return {};
    }
    for (int p = 0; p < kSynthInstrumentsCount; ++p)
    {
        const size_t off = offsetof(strProjectFile, projectDataAndHeader.project.values.synthPart) +
                           p * sizeof(SynthPartSettings) + offsetof(SynthPartSettings, synthType);
        int32_t v = -1;
        if (std::fseek(f, long(off), SEEK_SET) == 0 && std::fread(&v, sizeof(v), 1, f) == 1)
            out[p] = v;
    }
    std::fclose(f);
    return out;
}

// Instrument type id at the start of a saved synth patch (protobuf field 1, varint), 0 if none.
int patchTypeId(const std::string& path)
{
    uint8_t b[3] = {};
    FILE* f = std::fopen(path.c_str(), "rb");
    if (f == nullptr)
        return 0;
    const size_t got = std::fread(b, 1, sizeof(b), f);
    std::fclose(f);
    if (got < 2 || b[0] != 0x08)
        return 0;
    return (b[1] & 0x80) ? ((b[1] & 0x7F) | (got > 2 ? b[2] << 7 : 0)) : b[1];
}

// Engines of a stock Tracker+ card by type id (.psyn headers; OXIDE gets the first dynamic id).
const char* engineByTypeId(int id)
{
    switch (id)
    {
        case 1: return "ACD";
        case 2: return "FAT";
        case 4: return "VAP";
        case 5: return "WTFM";
        case 6: return "PERC";
        case 7: return "DIRT";
        case 8: return "CHIP";
        case 100: return "OXIDE";
        default: return "?";
    }
}

// Synth parts (0-based) with notes in any pattern file of a project folder. Files of the current pattern
// version only (older ones have another step layout and no synth instruments).
std::vector<int> synthPartsInPatterns(const std::string& dir)
{
    bool used[kSynthInstrumentsCount] = {};
    if (DIR* d = ::opendir(dir.c_str()))
    {
        static Sequencer::strPattern pat;
        while (dirent* e = ::readdir(d))
        {
            const std::string n = e->d_name;
            if (n.size() < 5 || n.substr(n.size() - 4) != ".mtp")
                continue;
            std::memset(&pat, 0, sizeof(pat));
            if (FILE* f = std::fopen((dir + "/" + n).c_str(), "rb"))
            {
                const size_t got = std::fread(&pat, 1, sizeof(pat), f);
                std::fclose(f);
                (void)got;
            }
            if (pat.header.fileStructureVersion[0] != PATTERN_FILE_VERSION)
                continue;
            for (const auto& track : pat.track)
                for (const auto& st : track.step)
                    if (st.note >= 0 && st.instrument >= SYNTH_INSTRUMENTS_START_IDX &&
                        st.instrument < SYNTH_INSTRUMENTS_START_IDX + kSynthInstrumentsCount)
                        used[st.instrument - SYNTH_INSTRUMENTS_START_IDX] = true;
        }
        ::closedir(d);
    }
    std::vector<int> out;
    for (int p = 0; p < kSynthInstrumentsCount; ++p)
        if (used[p])
            out.push_back(p);
    return out;
}

// Rewrites the instrument type id of saved synth patches (*.patch, protobuf: field 1 varint = 0x08 <id>
// first) under dir. Returns how many files were changed.
int retypePatches(const std::string& dir, int from, int to)
{
    int changed = 0;
    if (DIR* d = ::opendir(dir.c_str()))
    {
        while (dirent* e = ::readdir(d))
        {
            const std::string n = e->d_name;
            if (n == "." || n == "..")
                continue;
            const std::string path = dir + "/" + n;
            struct stat st;
            if (::stat(path.c_str(), &st) != 0)
                continue;
            if (S_ISDIR(st.st_mode))
            {
                changed += retypePatches(path, from, to);
                continue;
            }
            if (n.size() < 7 || n.substr(n.size() - 6) != ".patch")
                continue;
            std::vector<uint8_t> data(size_t(st.st_size));
            FILE* f = std::fopen(path.c_str(), "rb");
            if (f == nullptr)
                continue;
            const size_t got = std::fread(data.data(), 1, data.size(), f);
            std::fclose(f);
            PLOG_I(kTag, "patch file %s: %zu bytes, starts %02x %02x", path.c_str(), got, got > 0 ? data[0] : 0,
                   got > 1 ? data[1] : 0);
            if (got < 2 || data[0] != 0x08 || data[1] != from)
                continue;
            data[1] = uint8_t(to);
            if ((f = std::fopen(path.c_str(), "wb")) != nullptr)
            {
                std::fwrite(data.data(), 1, data.size(), f);
                std::fclose(f);
                ++changed;
            }
        }
        ::closedir(d);
    }
    return changed;
}

// ---- 2. synth notes
constexpr int kPart = 0;

void writeSynthLine(Sequencer::strPattern* pattern)
{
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

void playEngine(const char* label, polypi::WavDevice& device, const std::string& out, double seconds)
{
    runFor(0.3);
    const uint64_t from = device.frames();
    sequencer.playPattern();
    runFor(seconds);
    sequencer.stop();
    runFor(0.5);
    const uint64_t to = device.frames();
    const std::vector<int16_t> pcm = cardOutput(device, out, from, to);
    writeWav(out + "/" + label + ".wav", pcm);
    const Level lv = measure(pcm.data(), pcm.size());
    PLOG_I(kTag, "%s: %.2f s, rms %.0f, peak %d, clipped samples %zu", label, pcm.size() / 2 / 44100.0, lv.rms,
           lv.peak, lv.clipped);
    EXPECT(pcm.size() / 2 > size_t(seconds * 44100 * 0.9));
    EXPECT(lv.rms > 100);    // not silence (-50 dBFS; OXIDE's init patch without a sample is a quiet pad)
    EXPECT(lv.peak < 32767); // not clipped
    EXPECT(lv.clipped == 0);
}

// ---- 3. effects
std::vector<std::string> listPtfx(FileSystem* fs, const std::string& cardDir)
{
    std::vector<std::string> out;
    const std::string dir = SdPaths::effectsDir(fs);
    if (DIR* d = ::opendir((cardDir + dir).c_str()))
    {
        while (dirent* e = ::readdir(d))
        {
            const std::string n = e->d_name;
            if (n.size() > 5 && n.substr(n.size() - 5) == ".ptfx")
                out.push_back(dir + "/" + n);
        }
        ::closedir(d);
    }
    std::sort(out.begin(), out.end());
    return out;
}

const char* textDefault(const PtfxHeader& h, int idx)
{
    const PtfxParamDef& p = h.params[idx];
    const uint16_t off = uint16_t(uint8_t(p.unit[0]) | (uint16_t(uint8_t(p.unit[1])) << 8));
    if (off >= h.code_size)
        return "";
    return reinterpret_cast<const char*>(PtfxLoader::getCodeBuffer() + off);
}

bool waitEffect(mtEffect* e, bool loading, double timeoutSeconds)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    // processSelection() of data not loaded yet loads it first and starts processing when that finishes
    while (loading ? e->getLoadingState() : (e->getLoadingState() || e->getProcessingSelectionState()))
    {
        if (std::chrono::steady_clock::now() > end)
            return false;
        e->update();
        step();
    }
    return true;
}

struct FxResult
{
    bool finished = false;
    bool processed = false;
    uint32_t frames = 0;
    double ms = 0;
    std::vector<int16_t> pcm; // stereo frames
    size_t differ = 0;        // samples that differ from the input by more than 64
};

// One pass of the Sample Editor's engine over instrument `instr`. tweak: numeric parameters at 75 % of
// their range instead of the default (for effects whose defaults are neutral).
FxResult processEffect(const PtfxHeader& h, int instr, bool tweak)
{
    FxResult res;
    mtEffect* e = sampleEditorEffect[editorEffectModular];
    e->clearLoadedData();
    e->clearProcessedData();
    e->setBaseSampleLength(mtProject.instrument[instr].sample.length);
    if (mtProject.sampleMemory[instr].isStreamed && e->startLoad(uint8_t(instr)) == mtEffect::loadingSuccessful)
        EXPECT(waitEffect(e, true, 20));

    for (int i = 0; i < h.num_params; ++i)
    {
        const PtfxParamDef& p = h.params[i];
        float v = p.default_val;
        if (p.display_type == PARAM_FILE)
        {
            const std::string ir = "/Samples/T8 Impulse.wav";
            PtfxLoader::setSelectedFilePath(uint8_t(i), ir.c_str());
            v = PtfxLoader::loadSecondaryWavFile(ir.c_str()) ? 1.0f : 0.0f;
            EXPECT(v == 1.0f);
        }
        else if (p.display_type == PARAM_TEXT)
        {
            PtfxLoader::setSelectedFilePath(uint8_t(i), textDefault(h, i));
            v = 1.0f;
        }
        else if (tweak && (p.display_type == PARAM_FLOAT || p.display_type == PARAM_INT))
        {
            v = p.min_val + 0.75f * (p.max_val - p.min_val);
            if (p.step > 0)
                v = p.min_val + std::round((v - p.min_val) / p.step) * p.step;
        }
        e->setParameter(v, i);
    }
    e->changeSelectionRange(0, MAX_16BIT);
    const auto t0 = std::chrono::steady_clock::now();
    e->processSelection();
    res.finished = waitEffect(e, false, 60);
    res.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    res.processed = e->isDataProcessed();

    res.frames = e->getSampleLengthToPreview();
    const int16_t* l = e->getSampleAddresToPreview(mtEffect::kLeft);
    const int16_t* r = e->getSampleAddresToPreview(mtEffect::kRight);
    res.pcm.resize(size_t(res.frames) * 2);
    for (uint32_t i = 0; i < res.frames && l != nullptr && r != nullptr; ++i)
    {
        res.pcm[2 * i] = l[i];
        res.pcm[2 * i + 1] = r[i];
    }
    const size_t n = std::min(res.pcm.size(), gInput.size());
    for (size_t i = 0; i < n; ++i)
        res.differ += std::abs(int(res.pcm[i]) - int(gInput[i])) > 64;
    res.differ += res.pcm.size() - n;
    return res;
}

void runEffect(const std::string& path, int instr, const std::string& out)
{
    PtfxLoader::clearSelectedFiles();
    const bool loaded = PtfxManager::loadPluginFromPath(path.c_str(), sampleEditorModular);
    const std::string name = PtfxManager::getActivePluginDisplayName();
    PLOG_I(kTag, "effect %s: %s", path.c_str(), loaded ? name.c_str() : "NOT LOADED");
    EXPECT(loaded);
    if (!loaded)
        return;
    const PtfxHeader& h = PtfxManager::getActiveHeader();
    const bool generator = (h.flags & PTFX_FLAG_GENERATOR) != 0;

    FxResult res = processEffect(h, instr, false);
    bool tweaked = false;
    if (!generator && res.finished && res.differ == 0)
    {
        tweaked = true; // neutral defaults: the output is the input
        res = processEffect(h, instr, true);
    }
    std::string file = path.substr(path.rfind('/') + 1);
    file = file.substr(0, file.size() - 5);
    writeWav(out + "/fx-" + file + ".wav", res.pcm);
    const Level lv = measure(res.pcm.data(), res.pcm.size());
    PLOG_I(kTag, "  %s: %u frames (input %u), %.0f ms, rms %.0f, peak %d, differs in %zu samples%s%s", name.c_str(),
           res.frames, mtProject.instrument[instr].sample.length, res.ms, lv.rms, lv.peak, res.differ,
           generator ? " (generator)" : "", tweaked ? " (defaults are neutral: parameters at 75 %)" : "");
    EXPECT(res.finished);
    EXPECT(res.processed);
    EXPECT(res.frames > 0);
    EXPECT(lv.rms > 100);
    if (!generator)
        EXPECT(res.differ > 1000);
}
} // namespace

int main(int argc, char** argv)
{
    const bool projectsMode = argc > 1 && std::strcmp(argv[1], "--projects") == 0;
    if (projectsMode)
    {
        ++argv;
        --argc;
    }
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: %s [--projects] <card dir> <out dir> [--seconds N]\n", argv[0]);
        return 2;
    }
    const std::string card = argv[1];
    const std::string out = argv[2];
    double seconds = 5;
    for (int i = 3; i + 1 < argc; i += 2)
        if (std::strcmp(argv[i], "--seconds") == 0)
            seconds = std::atof(argv[i + 1]);
    ::mkdir(out.c_str(), 0777);
    polypi::logSetLevel(polypi::LogLevel::kInfo);
    polypi::logOpenFile(out + "/plugins-test.log");
    if (!projectsMode)
        EXPECT(makeSamples(card + "/Samples"));

    PlatformImpl::Options options;
    options.display = PlatformImpl::DisplayKind::kNull;
    options.sdRoot = card;
    options.configBinPath = out + "/config.bin";
    static PlatformImpl platform(options);
    gPlatform = &platform;
    polypi::setGluePlatform(&platform);

    Tracker* tracker = Tracker::getInstance();
    gTracker = tracker;
    if (auto startDisplay = tracker->getStartDisplayFunc())
        startDisplay(&platform);
    platform.init();
    tracker->init(&platform);

    static polypi::AudioRenderer renderer;
    polypi::AudioRenderer::Options ro;
    renderer.start(tracker, &platform, ro);
    static polypi::WavDevice device;
    EXPECT(device.start(renderer, out + "/output.wav", 256));
    runFor(3.0); // start screen -> pattern editor

    Synth& synth = TrackerImpl::getInstance()->getSynth();

    // ---- 1. engines
    std::string list;
    bool hasChip = false, hasOxide = false, hasFactory = false;
    for (size_t i = 0; i < synth.getSynthTypes().size(); ++i)
    {
        const std::string n = synth.getInstrumentTypeName(int(i));
        const int id = int(*synth.getSynthTypes()[i]);
        list += (list.empty() ? "" : ", ") + n + " (" + std::to_string(id) + ")";
        hasChip |= n == "CHIP" && id == 8;
        hasOxide |= n == "OXIDE";
        for (const char* f : { "ACD", "DIRT", "FAT", "PERC", "VAP", "WTFM", "NONE" })
            hasFactory |= n == f;
    }
    PLOG_I(kTag, "synth engines: %s", list.c_str());

    if (projectsMode)
    {
        std::vector<std::string> names;
        if (DIR* d = ::opendir((card + "/Projects").c_str()))
        {
            while (dirent* e = ::readdir(d))
            {
                struct stat st;
                const std::string base = card + "/Projects/" + e->d_name;
                if (e->d_name[0] != '.' && (::stat((base + "/project.mt").c_str(), &st) == 0 ||
                                            ::stat((base + "/PROJECT.MT").c_str(), &st) == 0))
                    names.push_back(e->d_name);
            }
            ::closedir(d);
        }
        std::sort(names.begin(), names.end());
        int usingUnavailable = 0;
        std::printf("| project | opened | synth parts used in patterns: saved engine -> engine now | rms |\n|---|---|---|---|\n");
        for (const std::string& name : names)
        {
            char dir[] = "/Projects";
            std::vector<char> nm(name.begin(), name.end());
            nm.push_back(0);
            bool opened = false;
            if (newFileManager.openProject(dir, nm.data()))
            {
                const uint8_t st = waitFileManager(name.c_str(), 120);
                opened = st == fmLoadEnd || st == fmIdle;
            }
            runFor(0.5);
            // Which synth parts the patterns play (notes on instruments 65-67), and what each part was set
            // to when saved. synthType is an index into the device's alphabetical engine list; a stock
            // Tracker+ card has the eight engines below (patch folders of the stock card).
            static const char* const kStockEngines[] = { "ACD", "CHIP", "DIRT", "FAT", "OXIDE", "PERC", "VAP", "WTFM" };
            const std::vector<int> savedTypes = savedSynthTypes(card + "/Projects/" + name);
            const std::vector<int> used =
              savedTypes.empty() ? std::vector<int>{} : synthPartsInPatterns(card + "/Projects/" + name + "/patterns");
            std::string parts = savedTypes.empty() ? "- (older project format, before synths)" : "";
            bool unavailable = false;
            for (int p : used)
            {
                const int idx = savedTypes[p];
                // the type id in the part's patch file is exact; without one, the index in the stock list
                const int typeId = patchTypeId(card + "/Projects/" + name + "/" + std::to_string(p) + ".patch");
                const char* saved = typeId > 0 ? engineByTypeId(typeId) : idx >= 0 && idx < 8 ? kStockEngines[idx] : "?";
                const bool missing = std::strcmp(saved, "CHIP") != 0 && std::strcmp(saved, "OXIDE") != 0;
                unavailable |= missing;
                parts += (parts.empty() ? "" : ", ") + std::to_string(p + 1) + ": " + saved + (missing ? " (n/a)" : "") +
                         " -> " + synth.getInstrumentTypeName(synth.getInstrumentTypeIdx(p)) + "/" + synth.getPatchName(p);
            }
            if (parts.empty())
                parts = "-";
            usingUnavailable += unavailable;
            const uint64_t from = device.frames();
            sequencer.playSong();
            runFor(seconds);
            sequencer.stop();
            const std::vector<int16_t> pcm = cardOutput(device, out, from, device.frames());
            const Level lv = measure(pcm.data(), pcm.size());
            PLOG_I(kTag, "%s: opened %d, synth parts: %s, rms %.0f", name.c_str(), opened, parts.c_str(), lv.rms);
            std::printf("| %s | %s | %s | %.0f |\n", name.c_str(), opened ? "yes" : "NO", parts.c_str(), lv.rms);
            EXPECT(opened);
            runFor(0.3);
        }
        device.stop();
        renderer.stop();
        PLOG_I(kTag, "%zu projects, %d play synth parts set to an engine that is not available here", names.size(),
               usingUnavailable);
        std::printf("%zu projects, %d with synth parts on an unavailable engine\n", names.size(), usingUnavailable);
        PLOG_I(kTag, "%s (%d failure(s))", failures == 0 ? "PASS" : "FAILED", failures);
        polypi::logClose();
        std::fflush(nullptr);
        std::_Exit(failures == 0 ? 0 : 1);
    }

    EXPECT(hasChip);
    EXPECT(hasOxide);
    EXPECT(!hasFactory);
    const std::vector<std::string> linked = polypi::nativeSynthCodeNames();
    EXPECT(synth.getSynthTypes().size() == linked.size());

    // ---- 2. notes
    mtProject.values.globalTempo = 120.0f;
    writeSynthLine(sequencer.getActualPattern());
    EXPECT(selectEngine(synth, 8));
    PLOG_I(kTag, "part %d: %s / %s", kPart + 1, synth.getSynthName(kPart).c_str(), synth.getPatchName(kPart).c_str());
    playEngine("CHIP", device, out, 4.0);

    int oxideId = -1; // dynamic id (100+), as PsynLoader assigns it on the device
    for (size_t i = 0; i < synth.getSynthTypes().size(); ++i)
        if (synth.getInstrumentTypeName(int(i)) == "OXIDE")
            oxideId = int(*synth.getSynthTypes()[i]);
    EXPECT(oxideId >= 100);
    EXPECT(selectEngine(synth, oxideId));
    PLOG_I(kTag, "part %d: %s / %s", kPart + 1, synth.getSynthName(kPart).c_str(), synth.getPatchName(kPart).c_str());
    playEngine("OXIDE", device, out, 4.0);

    // OXIDE with a sample in its slot (read by PsynLoader's host WAV loader).
    {
        const std::string sample = "/Samples/T8 Phrase.wav";
        const bool ok = synth.loadSampleByPath(kPart, 0, sample);
        PLOG_I(kTag, "OXIDE slot 0 <- %s: %s (%s)", sample.c_str(), ok ? "loaded" : "FAILED",
               synth.getSampleName(kPart, 0).c_str());
        EXPECT(ok);
        playEngine("OXIDE-sample", device, out, 4.0);
    }

    // External engines (POLYPI_EXTRA_SYNTHS): the same line on each one's init patch.
    for (const std::string& code : linked)
    {
        if (code == "CHIP" || code == "OXIDE")
            continue;
        int id = -1;
        for (size_t i = 0; i < synth.getSynthTypes().size(); ++i)
            if (synth.getInstrumentTypeName(int(i)) == code)
                id = int(*synth.getSynthTypes()[i]);
        EXPECT(id >= 100);
        EXPECT(selectEngine(synth, id));
        PLOG_I(kTag, "part %d: %s / %s", kPart + 1, synth.getSynthName(kPart).c_str(), synth.getPatchName(kPart).c_str());
        playEngine(code.c_str(), device, out, 4.0);
    }

    // ---- 2b. a project saved with a synth part on an engine that is not here (as from a Tracker+ with the
    // factory .psyn files): save one with CHIP on part 1, then turn its saved patches into ACD ones
    // (instrumentTypeId, protobuf field 1, 8 -> 1) and open it again.
    {
        EXPECT(selectEngine(synth, 8));
        char dir[] = "/Projects";
        char name[] = "PolyPI T8 Factory Synth";
        EXPECT(newFileManager.saveProject(dir, name));
        const uint8_t st = waitFileManager("save project");
        EXPECT(st == fmSaveEnd || st == fmIdle);
        const int changed = retypePatches(card + "/Projects/PolyPI T8 Factory Synth", 8, 1);
        PLOG_I(kTag, "saved project: %d patch file(s) changed from CHIP (8) to ACD (1)", changed);
        EXPECT(changed > 0);
        EXPECT(newFileManager.openProject(dir, name));
        const uint8_t so = waitFileManager("open project", 120);
        EXPECT(so == fmLoadEnd || so == fmIdle);
        PLOG_I(kTag, "opened: part 1 is %s / %s", synth.getSynthName(kPart).c_str(), synth.getPatchName(kPart).c_str());
        writeSynthLine(sequencer.getActualPattern());
        playEngine("ACD-project", device, out, 3.0);
    }

    // ---- 3. effects
    {
        // the test sample into instrument 1, as the Sample Editor would edit it
        char dir[] = "/Samples";
        char name[] = "t8 phrase";
        EXPECT(newFileManager.importSampleToProject(dir, name, 0));
        const uint8_t s = waitFileManager("import");
        EXPECT(s == fmImportSamplesEnd || s == fmIdle);
        EXPECT(mtProject.instrument[0].isActive);
        mtProject.values.lastUsedInstrument = 0;
        EXPECT(polypi::readWav(card + "/Samples/T8 Phrase.wav", gInput));
    }
    PtfxManager::initEffectList();
    const std::vector<std::string> effects = listPtfx(platform.getFileSystem(), card);
    PLOG_I(kTag, "%zu effect files in %s", effects.size(), SdPaths::effectsDir(platform.getFileSystem()).c_str());
    EXPECT(effects.size() >= 11);
    for (const std::string& path : effects)
        runEffect(path, 0, out);

    device.stop();
    renderer.stop();
    PLOG_I(kTag, "%s (%d failure(s))", failures == 0 ? "PASS" : "FAILED", failures);
    polypi::logClose();
    std::fflush(nullptr);
    std::_Exit(failures == 0 ? 0 : 1);
}
