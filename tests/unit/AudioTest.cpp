// The real audio pipeline (AudioRenderer + a WAV file as the sound card, no SDL) with the
// firmware playing a project with samples, then Sample Rec from the codec input, then an export while the
// render thread runs.
//
//   polypi_audio_test <card dir> <out dir> [--seconds N] [--buffer N]
//   polypi_audio_test --analyze <file.wav>      (the dropout check alone, e.g. on polypi --audio-file)
//   polypi_audio_test --projects <card> <out> [--seconds N]
//       plays the song of every project in <card>/Projects for N s (default 30) the same way and prints a
//       table (underruns, dropouts, render load); e.g. the stock card's demo projects.
//
// 1. Generates four samples (kick, hat, bass, chord) into <card>/Samples, imports them into instruments
//    1-4 through the firmware's file manager, writes a 16-step pattern on four tracks, saves the project
//    as /Projects/PolyPI Audio Demo (open it in polypi to listen) and plays it for N s (default 60).
//    Pass: no underruns, the output (<out>/output.wav, what a card would have played) is not silent and
//    has no dropouts (a loud signal cut to digital silence and back).
// 2. Feeds <out>/input.wav (stereo pseudo-random noise) into the codec input and records 2 s with the
//    firmware's Recorder (the engine Sample Rec uses). Pass: the recording is the input, sample for
//    sample, in both channels.
// 3. Exports the pattern (the firmware renders it on the main thread with AudioStream::renderMode)
//    while the render thread keeps running. Pass: the export WAV exists and has sound; the card plays
//    silence meanwhile, never stale blocks.
#include "audio/AudioFiles.h"
#include "audio/AudioRenderer.h"
#include "platform/HardwareGlue.h"
#include "platform/Log.h"
#include "platform/PlatformImpl.h"
#include "Recorder.h"
#include "Tracker.h"
#include "fileManager.h"
#include "mtAudioExport.h"
#include "mtSequencer.h"
#include "mtStructs.h"
#include "polypi_irq.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <vector>

namespace
{
const char* kTag = "audiotest";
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
Tracker* gTracker = nullptr;
polypi::AudioRenderer* gRenderer = nullptr;

void step()
{
    gPlatform->update();
    gTracker->update();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

void runFor(double seconds, bool report = false)
{
    using Clock = std::chrono::steady_clock;
    const auto end = Clock::now() + std::chrono::duration<double>(seconds);
    auto lastReport = Clock::now();
    while (Clock::now() < end)
    {
        step();
        if (report && Clock::now() - lastReport >= std::chrono::seconds(10))
        {
            PLOG_I(kTag, "%s", gRenderer->statusLine().c_str());
            lastReport = Clock::now();
        }
    }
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

// ---- test material
uint32_t lcg = 12345;
int16_t noise()
{
    lcg = lcg * 1664525u + 1013904223u;
    return int16_t(lcg >> 16);
}

bool writeMono(const std::string& path, const std::vector<float>& x)
{
    std::vector<int16_t> s(x.size() * 2);
    for (size_t i = 0; i < x.size(); ++i)
        s[2 * i] = s[2 * i + 1] = int16_t(std::lround(std::clamp(x[i], -1.0f, 1.0f) * 32000.0f));
    polypi::WavWriter w;
    if (!w.open(path, 2))
        return false;
    w.write(s.data(), int(x.size()));
    w.close();
    return true;
}

bool makeSamples(const std::string& dir)
{
    const float sr = 44100.0f;
    std::vector<float> kick(int(0.4f * sr)), hat(int(0.08f * sr)), bass(int(0.5f * sr)), chord(int(1.5f * sr));
    double ph = 0;
    for (size_t i = 0; i < kick.size(); ++i)
    {
        const float t = i / sr;
        ph += 2 * M_PI * (45.0 + 75.0 * std::exp(-t * 25.0)) / sr;
        kick[i] = 0.9f * std::exp(-t * 8.0f) * float(std::sin(ph));
    }
    for (size_t i = 0; i < hat.size(); ++i)
        hat[i] = 0.5f * std::exp(-(i / sr) * 60.0f) * (noise() / 32768.0f);
    for (size_t i = 0; i < bass.size(); ++i)
    {
        const float t = i / sr;
        float v = 0;
        for (int h = 1; h <= 8; ++h)
            v += float(std::sin(2 * M_PI * 110.0 * h * t)) / h;
        bass[i] = 0.35f * std::exp(-t * 4.0f) * v;
    }
    for (size_t i = 0; i < chord.size(); ++i)
    {
        const float t = i / sr;
        const float env = std::min(1.0f, t * 8.0f) * std::exp(-t * 1.5f);
        chord[i] = 0.25f * env *
                   float(std::sin(2 * M_PI * 261.63 * t) + std::sin(2 * M_PI * 329.63 * t) + std::sin(2 * M_PI * 392.0 * t));
    }
    ::mkdir(dir.c_str(), 0777);
    return writeMono(dir + "/T7 Kick.wav", kick) && writeMono(dir + "/T7 Hat.wav", hat) &&
           writeMono(dir + "/T7 Bass.wav", bass) && writeMono(dir + "/T7 Chord.wav", chord);
}

// Codec input that is silent until enabled (so the input does not leak into the playback check).
class SwitchedInput final : public polypi::AudioInputSource
{
  public:
    polypi::WavFileInput file;
    std::atomic<bool> on{ false };
    int read(int16_t* out, int frames) override { return on.load() ? file.read(out, frames) : frames; }
};

// ---- output analysis
struct Analysis
{
    double rms = 0;
    int dropouts = 0;      // loud signal cut abruptly -> >= 32 frames of digital silence -> loud
    int gaps = 0;          // the same after a fade-out (the firmware's retrigger gaps)
    int bigJumps = 0;      // |x[n] - x[n-1]| > 24000 (report only)
    int peak = 0;
};

Analysis analyze(const std::vector<int16_t>& s, size_t fromFrame, size_t toFrame)
{
    Analysis a;
    toFrame = std::min(toFrame, s.size() / 2);
    double sum = 0;
    auto loudness = [&](size_t from, size_t to) { // RMS of [from, to)
        double acc = 0;
        for (size_t i = from; i < to; ++i)
            acc += double(s[2 * i]) * s[2 * i] + double(s[2 * i + 1]) * s[2 * i + 1];
        return std::sqrt(acc / std::max<size_t>(1, 2 * (to - from)));
    };
    size_t run = 0;
    for (size_t i = fromFrame; i < toFrame; ++i)
    {
        const int l = s[2 * i], r = s[2 * i + 1];
        sum += double(l) * l + double(r) * r;
        a.peak = std::max({ a.peak, std::abs(l), std::abs(r) });
        if (i > fromFrame && (std::abs(l - s[2 * i - 2]) > 24000 || std::abs(r - s[2 * i - 1]) > 24000))
            ++a.bigJumps;
        if (l == 0 && r == 0)
            ++run;
        else
        {
            if (run >= 32 && i - run >= fromFrame + 64 && i + 64 <= toFrame)
            {
                // Digital silence inside sound. The firmware itself leaves short gaps when it retriggers
                // voices (after a fade-out, the edge is near zero); padding of an underrun cuts the signal
                // wherever it is: count a gap only when the sound before it ends abruptly.
                const size_t start = i - run;
                const int edge = std::max(std::abs(int(s[2 * start - 2])), std::abs(int(s[2 * start - 1])));
                if (loudness(start - 64, start) > 600 && edge > 1500)
                {
                    ++a.dropouts;
                    if (a.dropouts <= 5)
                        PLOG_W(kTag, "dropout at %.3f s, %zu frames (edge %d)", start / 44100.0, run, edge);
                }
                else
                {
                    ++a.gaps;
                    if (a.gaps <= 2)
                        PLOG_I(kTag, "gap at %.3f s, %zu frames, edge %d (firmware retrigger)", start / 44100.0, run, edge);
                }
            }
            run = 0;
        }
    }
    a.rms = std::sqrt(sum / std::max<size_t>(1, 2 * (toFrame - fromFrame)));
    return a;
}

std::string findWav(const std::string& dir)
{
    DIR* d = ::opendir(dir.c_str());
    if (d == nullptr)
        return {};
    std::string found;
    while (dirent* e = ::readdir(d))
    {
        const std::string name = e->d_name;
        if (name == "." || name == "..")
            continue;
        const std::string path = dir + "/" + name;
        struct stat st;
        if (::stat(path.c_str(), &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode))
            found = findWav(path);
        else if (name.size() > 4 && (name.substr(name.size() - 4) == ".wav" || name.substr(name.size() - 4) == ".WAV"))
            found = path;
        if (!found.empty())
            break;
    }
    ::closedir(d);
    return found;
}
} // namespace

int main(int argc, char** argv)
{
    if (argc == 3 && std::strcmp(argv[1], "--analyze") == 0)
    {
        // polypi_audio_test --analyze f.wav: the dropout check on any recording (polypi --audio-file).
        std::vector<int16_t> w;
        if (!polypi::readWav(argv[2], w))
        {
            std::fprintf(stderr, "cannot read %s\n", argv[2]);
            return 2;
        }
        const Analysis a = analyze(w, 0, w.size() / 2);
        std::printf("%s: %.2f s, rms %.0f, peak %d, dropouts %d, retrigger gaps %d, jumps > 24000: %d\n", argv[2],
                    w.size() / 2 / 44100.0, a.rms, a.peak, a.dropouts, a.gaps, a.bigJumps);
        return a.dropouts == 0 ? 0 : 1;
    }
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: %s <card dir> <out dir> [--seconds N] [--buffer N]\n", argv[0]);
        return 2;
    }
    const bool projectsMode = std::strcmp(argv[1], "--projects") == 0;
    if (projectsMode)
    {
        ++argv;
        --argc;
        if (argc < 3)
            return 2;
    }
    const std::string card = argv[1];
    const std::string out = argv[2];
    double seconds = projectsMode ? 30 : 60;
    int buffer = 256;
    for (int i = 3; i + 1 < argc; i += 2)
    {
        if (std::strcmp(argv[i], "--seconds") == 0)
            seconds = std::atof(argv[i + 1]);
        else if (std::strcmp(argv[i], "--buffer") == 0)
            buffer = std::atoi(argv[i + 1]);
    }
    ::mkdir(out.c_str(), 0777);
    polypi::logSetLevel(polypi::LogLevel::kInfo);
    polypi::logOpenFile(out + "/audio-test.log");

    // Input material: 2 s of stereo noise, different in each channel.
    {
        std::vector<int16_t> n(44100 * 2 * 2);
        for (auto& v : n)
            v = int16_t(noise() / 3);
        polypi::WavWriter w;
        w.open(out + "/input.wav", 2);
        w.write(n.data(), int(n.size() / 2));
        w.close();
    }
    EXPECT(makeSamples(card + "/Samples"));
    {
        // The dropout detector catches what an underrun does: a sine cut to silence for one block.
        std::vector<int16_t> sine(44100 * 2);
        for (size_t i = 0; i < sine.size() / 2; ++i)
            sine[2 * i] = sine[2 * i + 1] = int16_t(10000 * std::sin(i * 2 * M_PI * 440 / 44100));
        std::fill(sine.begin() + 2 * 20000, sine.begin() + 2 * 20128, 0);
        EXPECT(analyze(sine, 0, sine.size() / 2).dropouts == 1);
    }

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
    gRenderer = &renderer;
    static SwitchedInput input;
    EXPECT(input.file.open(out + "/input.wav"));
    renderer.setInput(&input);
    polypi::AudioRenderer::Options ro;
    ro.bufferFrames = buffer;
    renderer.start(tracker, &platform, ro);
    static polypi::WavDevice device;
    EXPECT(device.start(renderer, out + "/output.wav", buffer));
    PLOG_I(kTag, "render thread: %s", renderer.schedulingInfo().c_str());

    runFor(3.0); // start screen -> pattern editor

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
        struct Row
        {
            std::string name;
            bool opened;
            uint64_t underruns;
            int dropouts, gaps;
            double rms, avgLoad, maxLoad, held;
        };
        std::vector<Row> rows;
        for (const std::string& name : names)
        {
            Row row{ name, false, 0, 0, 0, 0, 0, 0, 0 };
            char dir[] = "/Projects";
            std::vector<char> nm(name.begin(), name.end());
            nm.push_back(0);
            const polypi::AudioStats a0 = renderer.snapshot();
            if (newFileManager.openProject(dir, nm.data()))
            {
                const uint8_t st = waitFileManager(name.c_str(), 120);
                row.opened = st == fmLoadEnd || st == fmIdle;
            }
            runFor(1.0);
            const polypi::AudioStats a = renderer.snapshot();
            row.held = (a.heldFrames - a0.heldFrames) / 44100.0;
            const uint64_t from = device.frames();
            sequencer.playSong();
            runFor(seconds);
            const uint64_t to = device.frames();
            sequencer.stop();
            const polypi::AudioStats b = renderer.snapshot();
            row.underruns = b.underruns - a.underruns;
            const double budgetUs = 1e6 * 128 / 44100;
            row.avgLoad = b.blocks > a.blocks ? 100.0 * (b.renderUsTotal - a.renderUsTotal) / (b.blocks - a.blocks) / budgetUs : 0;
            row.maxLoad = 100.0 * b.maxRenderUs / budgetUs;
            device.flush();
            std::vector<int16_t> wav;
            polypi::readWav(out + "/output.wav", wav);
            const Analysis an = analyze(wav, size_t(from) + 4410, size_t(to));
            row.dropouts = an.dropouts;
            row.gaps = an.gaps;
            row.rms = an.rms;
            PLOG_I(kTag, "%s: opened %d, held on load %.2f s, underruns %llu, dropouts %d, rms %.0f, load avg %.1f%% max %.1f%%",
                   name.c_str(), row.opened, row.held, static_cast<unsigned long long>(row.underruns), row.dropouts,
                   row.rms, row.avgLoad, row.maxLoad);
            EXPECT(row.opened);
            EXPECT(row.underruns == 0);
            EXPECT(row.dropouts == 0);
            EXPECT(row.rms > 100);
            rows.push_back(row);
            runFor(0.5);
        }
        std::printf("| project | underruns | dropouts | rms | load avg / max | held on load, s |\n|---|---|---|---|---|---|\n");
        for (const Row& r : rows)
            std::printf("| %s | %llu | %d | %.0f | %.1f%% / %.1f%% | %.2f |\n", r.name.c_str(),
                        static_cast<unsigned long long>(r.underruns), r.dropouts, r.rms, r.avgLoad, r.maxLoad, r.held);
        device.stop();
        renderer.stop();
        PLOG_I(kTag, "%s (%d failure(s))", failures == 0 ? "PASS" : "FAILED", failures);
        polypi::logClose();
        std::fflush(nullptr);
        std::_Exit(failures == 0 ? 0 : 1);
    }

    // ---- 1. project with samples
    const char* names[4] = { "t7 kick", "t7 hat", "t7 bass", "t7 chord" };
    for (int i = 0; i < 4; ++i)
    {
        char dir[] = "/Samples";
        char name[32];
        std::snprintf(name, sizeof(name), "%s", names[i]);
        EXPECT(newFileManager.importSampleToProject(dir, name, uint8_t(i)));
        const uint8_t s = waitFileManager(names[i]);
        EXPECT(s == fmImportSamplesEnd || s == fmIdle);
        EXPECT(mtProject.instrument[i].isActive);
    }
    Sequencer::strPattern* pattern = sequencer.getActualPattern();
    for (int t = 0; t < 8; ++t)
    {
        pattern->track[t].length = 15;
        for (int s = 0; s < 16; ++s)
            pattern->track[t].step[s].note = Sequencer::STEP_NOTE_EMPTY;
    }
    const int bassNotes[16] = { 48, -1, 48, 60, -1, 48, 51, -1, 48, -1, 55, 48, -1, 53, 51, 46 };
    for (int s = 0; s < 16; ++s)
    {
        auto set = [&](int track, int note, int instr) {
            pattern->track[track].step[s].note = int8_t(note);
            pattern->track[track].step[s].instrument = uint8_t(instr);
        };
        if (s % 4 == 0)
            set(0, 60, 0);
        if (s % 2 == 1)
            set(1, 60, 1);
        if (bassNotes[s] >= 0)
            set(2, bassNotes[s], 2);
        if (s % 8 == 0)
            set(3, s == 0 ? 60 : 65, 3);
    }
    mtProject.values.globalTempo = 125.0f;
    newFileManager.setActualPatternStructChanged();
    newFileManager.setProjectStructChanged();
    {
        char dir[] = "/Projects";
        char name[] = "PolyPI Audio Demo";
        EXPECT(newFileManager.saveProject(dir, name));
        const uint8_t s = waitFileManager("save project");
        EXPECT(s == fmSaveEnd || s == fmIdle);
    }

    const polypi::AudioStats before = renderer.snapshot();
    const uint64_t playFrom = device.frames();
    sequencer.playPattern();
    PLOG_I(kTag, "playing for %.0f s", seconds);
    runFor(seconds, true);
    const uint64_t playTo = device.frames();
    sequencer.stop();
    const polypi::AudioStats played = renderer.snapshot();
    PLOG_I(kTag, "%s", renderer.statusLine().c_str());
    EXPECT(played.underruns == before.underruns);
    EXPECT(played.heldFrames == before.heldFrames);
    const double blocksPerSecond = double(played.blocks - before.blocks) / seconds;
    PLOG_I(kTag, "rendered %.1f blocks/s (44100/128 = 344.5)", blocksPerSecond);
    EXPECT(std::fabs(blocksPerSecond - 344.5) < 3.0);
    runFor(0.5);

    // A long critical section of the main loop (like AudioNoInterrupts() during a project load) is the
    // firmware holding audio off: counted as such, not as an underrun.
    {
        const polypi::AudioStats a = renderer.snapshot();
        polypiDisableGlobalInterrupts();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        polypiEnableGlobalInterrupts();
        runFor(0.3);
        const polypi::AudioStats b = renderer.snapshot();
        PLOG_I(kTag, "100 ms critical section: held %.3f s, underruns +%llu", (b.heldFrames - a.heldFrames) / 44100.0,
               static_cast<unsigned long long>(b.underruns - a.underruns));
        EXPECT(b.heldFrames > a.heldFrames);
        EXPECT(b.underruns == a.underruns);
    }

    // ---- 2. Sample Rec from the codec input
    {
        std::vector<int16_t> recBuffer(44100 * 4 * 2);
        input.on = true;
        runFor(0.3);
        Recorder::Config rc;
        rc.destinationBufferAddress = recBuffer.data();
        rc.destinationBufferSize = uint32_t(recBuffer.size() * sizeof(int16_t));
        rc.destinationChannels = 2;
        rc.sourceChannels = 2;
        recorder.setConfig(rc);
        recorder.record();
        runFor(2.0);
        recorder.stop();
        runFor(0.2);
        input.on = false;
        const uint32_t len = recorder.getLength();
        const int16_t* recL = recorder.getAddress(AudioInput::InputChannels::kLeft);
        const int16_t* recR = recorder.getAddress(AudioInput::InputChannels::kRight);
        PLOG_I(kTag, "recorded %u frames (%.2f s)", len, len / 44100.0);
        EXPECT(len > 44100 * 3 / 2);
        const std::vector<int16_t>& src = input.file.samples();
        const size_t srcFrames = src.size() / 2;
        // Find where the recording starts in the (looped) input, then compare everything.
        long lag = -1;
        const uint32_t skip = 256; // the first block may be a partial one of the gate/queue start
        for (size_t k = 0; k < srcFrames && lag < 0 && len > skip + 64; ++k)
        {
            bool match = true;
            for (int i = 0; i < 64 && match; ++i)
                match = recL[skip + i] == src[2 * ((k + i) % srcFrames)];
            if (match)
                lag = long(k);
        }
        size_t equalL = 0, equalR = 0, compared = 0;
        if (lag >= 0)
            for (uint32_t i = skip; i < len; ++i, ++compared)
            {
                const size_t j = (size_t(lag) + (i - skip)) % srcFrames;
                equalL += recL[i] == src[2 * j];
                equalR += recR[i] == src[2 * j + 1];
            }
        PLOG_I(kTag, "recording vs input: %s, left %zu/%zu equal, right %zu/%zu equal", lag >= 0 ? "aligned" : "NOT FOUND",
               equalL, compared, equalR, compared);
        EXPECT(lag >= 0);
        EXPECT(compared > 0 && equalL == compared && equalR == compared);
        polypi::WavWriter w;
        if (w.open(out + "/recorded.wav", 2))
        {
            std::vector<int16_t> st(size_t(len) * 2);
            for (uint32_t i = 0; i < len; ++i)
            {
                st[2 * i] = recL[i];
                st[2 * i + 1] = recR[i];
            }
            w.write(st.data(), int(len));
        }
    }

    // ---- 3. export while the render thread runs
    const uint64_t exportFrom = device.frames();
    EXPECT(newFileManager.exportSound(exportPattern));
    const uint8_t es = waitFileManager("export pattern", 120);
    const uint64_t exportTo = device.frames();
    EXPECT(es == fmExportSoundEnd || es == fmIdle);
    const std::string exported = findWav(card + "/Export");
    PLOG_I(kTag, "export: %s", exported.empty() ? "(no file)" : exported.c_str());
    EXPECT(!exported.empty());
    if (!exported.empty())
    {
        std::vector<int16_t> e;
        EXPECT(polypi::readWav(exported, e));
        const Analysis ea = analyze(e, 0, e.size() / 2);
        PLOG_I(kTag, "export: %.2f s, rms %.0f, peak %d, dropouts %d, retrigger gaps %d", e.size() / 2 / 44100.0,
               ea.rms, ea.peak, ea.dropouts, ea.gaps);
        EXPECT(ea.rms > 300);
    }
    runFor(1.0);

    const polypi::AudioStats end = renderer.snapshot();
    PLOG_I(kTag, "%s", renderer.statusLine().c_str());
    device.stop();
    renderer.stop();

    // ---- analysis of what the "card" got
    std::vector<int16_t> wav;
    EXPECT(polypi::readWav(out + "/output.wav", wav));
    const Analysis pa = analyze(wav, size_t(playFrom) + 44100 / 2, size_t(playTo));
    PLOG_I(kTag, "playback: rms %.0f, peak %d, dropouts %d, retrigger gaps %d, jumps > 24000: %d", pa.rms, pa.peak,
           pa.dropouts, pa.gaps, pa.bigJumps);
    EXPECT(pa.rms > 1000);
    EXPECT(pa.dropouts == 0);
    const Analysis xa = analyze(wav, size_t(exportFrom), size_t(exportTo));
    PLOG_I(kTag, "card during export: rms %.1f (muted by the firmware), peak %d", xa.rms, xa.peak);
    EXPECT(xa.peak < 64);
    PLOG_I(kTag, "totals: underruns %llu, held by firmware %.2f s, startup adapt %llu frames",
           static_cast<unsigned long long>(end.underruns), end.heldFrames / 44100.0,
           static_cast<unsigned long long>(end.adaptFrames));

    PLOG_I(kTag, "%s (%d failure(s))", failures == 0 ? "PASS" : "FAILED", failures);
    polypi::logClose();
    std::fflush(nullptr);
    std::_Exit(failures == 0 ? 0 : 1);
}
