// End-to-end check of the SD card directory with the real firmware: boots the tracker on a card
// directory (like polypi), then, through the firmware's own file manager, imports a sample, saves
// the project under /Projects, starts a new project and opens the saved one again.
//
//   polypi_project_test <card dir>     (fill it first: scripts/fill_sd.sh <card dir>)
#include "platform/HardwareGlue.h"
#include "platform/Log.h"
#include "audio/NullAudio.h"
#include "platform/PlatformImpl.h"
#include "Tracker.h"
#include "fileManager.h"
#include "mtStructs.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <sys/stat.h>

namespace
{
const char* kTag = "projtest";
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
        {                                                                                          \
            PLOG_I(kTag, "ok: %s", #cond);                                                         \
        }                                                                                          \
    } while (0)

PlatformImpl* gPlatform = nullptr;
Tracker* gTracker = nullptr;

void step()
{
    gPlatform->update();
    gTracker->update();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

void runFor(double seconds)
{
    auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (std::chrono::steady_clock::now() < end)
        step();
}

// Runs the firmware until the file manager finishes the operation just started. Returns the final
// status it reported (an ...End or ...Error value), or fmIdle if the UI cleared it first.
uint8_t waitFileManager(const char* what, double timeoutSeconds = 30)
{
    auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    uint8_t last = newFileManager.getStatus();
    auto idleSince = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() < end)
    {
        // Some operations (a new project) finish inside the call and never leave fmIdle.
        if (last == fmIdle && std::chrono::steady_clock::now() - idleSince > std::chrono::milliseconds(500))
        {
            PLOG_I(kTag, "%s: done (synchronous)", what);
            return fmIdle;
        }
        step();
        uint8_t s = newFileManager.getStatus();
        if (s >= fmLoadEnd)
        {
            PLOG_I(kTag, "%s: status %d", what, s);
            newFileManager.clearStatus();
            runFor(0.2);
            return s;
        }
        if (s == fmIdle && last != fmIdle)
        {
            PLOG_I(kTag, "%s: done (status cleared by the UI)", what);
            runFor(0.2);
            return fmIdle;
        }
        last = s;
    }
    PLOG_E(kTag, "%s: timeout (status %d)", what, newFileManager.getStatus());
    return fmError;
}

bool writeToneWav(const std::string& path, int frames)
{
    std::ofstream out(path, std::ios::binary);
    if (!out)
        return false;
    auto u32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    uint32_t dataBytes = uint32_t(frames) * 2;
    out.write("RIFF", 4);
    u32(36 + dataBytes);
    out.write("WAVEfmt ", 8);
    u32(16);
    u16(1);      // PCM
    u16(1);      // mono
    u32(44100);
    u32(44100 * 2);
    u16(2);
    u16(16);
    out.write("data", 4);
    u32(dataBytes);
    for (int i = 0; i < frames; ++i)
        u16(static_cast<uint16_t>(static_cast<int16_t>(12000 * std::sin(i * 2 * M_PI * 440 / 44100))));
    return bool(out);
}

bool hostExists(const std::string& path)
{
    struct stat st;
    return ::stat(path.c_str(), &st) == 0;
}
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: %s <card dir>\n", argv[0]);
        return 2;
    }
    const std::string card = argv[1];
    polypi::logSetLevel(polypi::LogLevel::kInfo);

    PlatformImpl::Options options;
    options.display = PlatformImpl::DisplayKind::kNull;
    options.sdRoot = card;
    options.configBinPath = card + "/../polypi-project-test-config.bin";
    static PlatformImpl platform(options);
    gPlatform = &platform;
    polypi::setGluePlatform(&platform);

    Tracker* tracker = Tracker::getInstance();
    gTracker = tracker;
    if (auto startDisplay = tracker->getStartDisplayFunc())
        startDisplay(&platform);
    platform.init();
    tracker->init(&platform);
    polypi::NullAudio audio;
    audio.start(tracker);

    EXPECT(platform.getFileSystem()->isSdCardInserted());
    runFor(3.0); // start screen -> pattern editor (workspace project loaded)
    EXPECT(hostExists(card + "/Workspace"));

    // 1. Import a sample into instrument 1.
    ::mkdir((card + "/Samples").c_str(), 0777);
    const int kFrames = 22050;
    EXPECT(writeToneWav(card + "/Samples/PolyPI Tone.wav", kFrames));
    char samplesDir[] = "/samples"; // other case on purpose: FAT names are case-insensitive
    char sampleName[] = "polypi tone";
    EXPECT(newFileManager.importSampleToProject(samplesDir, sampleName, 0));
    uint8_t s = waitFileManager("import sample");
    EXPECT(s == fmImportSamplesEnd || s == fmIdle);
    EXPECT(mtProject.instrument[0].isActive);
    EXPECT(mtProject.instrument[0].sample.length == uint32_t(kFrames));

    // 2. Change a project value and save the project as /Projects/PolyPI Test.
    mtProject.values.globalTempo = 133.0f;
    newFileManager.setProjectStructChanged();
    char projectsDir[] = "/Projects";
    char projectName[] = "PolyPI Test";
    EXPECT(newFileManager.saveProject(projectsDir, projectName));
    s = waitFileManager("save project");
    EXPECT(s == fmSaveEnd || s == fmIdle);
    const std::string projectDir = card + "/Projects/PolyPI Test";
    EXPECT(hostExists(projectDir + "/project.mt"));
    EXPECT(hostExists(projectDir + "/instruments"));
    EXPECT(hostExists(projectDir + "/patterns"));
    PLOG_I(kTag, "saved: %s", projectDir.c_str());
    (void)std::system(("ls -R '" + projectDir + "' | head -40").c_str());

    // 3. New project: the values go back to defaults.
    EXPECT(newFileManager.createNewProjectInWorkspace());
    s = waitFileManager("new project");
    EXPECT(s != fmError && s != fmLoadError);
    PLOG_I(kTag, "after new project: tempo %.1f, instrument 1 active %d", mtProject.values.globalTempo,
           mtProject.instrument[0].isActive);
    EXPECT(mtProject.values.globalTempo != 133.0f);
    EXPECT(!mtProject.instrument[0].isActive);

    // 4. Open the saved project (other case again).
    char openDir[] = "/PROJECTS";
    char openName[] = "PolyPI Test";
    EXPECT(newFileManager.openProject(openDir, openName));
    s = waitFileManager("open project");
    EXPECT(s == fmLoadEnd || s == fmIdle);
    PLOG_I(kTag, "after open: tempo %.1f, instrument 1 active %d, length %u, project '%s'",
           mtProject.values.globalTempo, mtProject.instrument[0].isActive, mtProject.instrument[0].sample.length,
           newFileManager.getCurrentProjectName());
    EXPECT(mtProject.values.globalTempo == 133.0f);
    EXPECT(mtProject.instrument[0].isActive);
    EXPECT(mtProject.instrument[0].sample.length == uint32_t(kFrames));

    // 5. Another card on the fly (setRoot), a bad path (refused), then the first card again.
    FileSystemImpl& fs = platform.fileSystemImpl();
    const std::string card2 = card + "-second";
    ::mkdir(card2.c_str(), 0777);
    EXPECT(fs.setRoot(card2));
    runFor(1.5);
    EXPECT(fs.isSdCardInserted());
    EXPECT(!fs.exists("/Projects/PolyPI Test/project.mt"));
    EXPECT(!fs.setRoot(card + "-missing"));
    EXPECT(fs.root() == card2);
    EXPECT(fs.setRoot(card));
    runFor(1.5);
    EXPECT(fs.exists("/Projects/PolyPI Test/project.mt"));

    // 6. The card directory disappears (USB stick pulled) and comes back.
    const std::string away = card + "-away";
    EXPECT(std::rename(card.c_str(), away.c_str()) == 0);
    runFor(1.5);
    EXPECT(!fs.isSdCardInserted());
    EXPECT(std::rename(away.c_str(), card.c_str()) == 0);
    runFor(1.5);
    EXPECT(fs.isSdCardInserted());
    char reopenDir[] = "/Projects";
    char reopenName[] = "PolyPI Test";
    EXPECT(newFileManager.openProject(reopenDir, reopenName));
    s = waitFileManager("open project again");
    EXPECT(s == fmLoadEnd || s == fmIdle);
    EXPECT(mtProject.values.globalTempo == 133.0f);

    runFor(1.0);
    audio.stop();
    PLOG_I(kTag, "%s (%d failure(s))", failures == 0 ? "PASS" : "FAILED", failures);
    polypi::logClose();
    std::_Exit(failures == 0 ? 0 : 1);
}
