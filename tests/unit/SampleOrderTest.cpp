// End-to-end check of which sample lands in which instrument slot, with the real firmware on a card
// directory. On the device the card is FAT and a directory lists in its own (creation) order; here a
// directory lists sorted by name. The firmware must not depend on that difference:
//   1. Sample Loader, several files at once: the files are imported in the order the browser shows
//      (the firmware's FileBrowser sorts by name, case-insensitive), whatever order they were created
//      in and whatever their dates; macOS "._" files and other files are left out.
//   2. The project saved, then copied "by a computer" into another project with its files created in
//      reverse order, some instruments renamed to the "01 name.pti" form the firmware also reads and
//      a macOS "._" file next to them: opened, every slot has its own sample again.
//   3. The same with streamed samples (longer than the pre-cache, read from the card by LBA), the
//      project opened again after another one: every slot streams its own file, and the Workspace
//      holds nothing of the project opened before (scripts/fat_card_check.sh runs this on a FAT card,
//      where macOS "._" files used to stop the Workspace from being cleared).
//   4. Optionally every project of a stock Tracker card (made on the hardware, the old
//      instrument_NN.mti + samples/instrNN.wav layout): each slot holds the length and the first
//      frames of its own instrNN.wav.
//
//   polypi_sample_order_test <card dir> [stock card dir]     (fill the card first: scripts/fill_sd.sh)
#include "platform/HardwareGlue.h"
#include "platform/Log.h"
#include "audio/NullAudio.h"
#include "platform/PlatformImpl.h"
#include "FileBrowser.h"
#include "Tracker.h"
#include "VoiceStreamManager.h"
#include "fileManager.h"
#include "mtStructs.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>
#include <sys/stat.h>

namespace
{
namespace stdfs = std::filesystem;

const char* kTag = "ordertest";
int failures = 0;

#define EXPECT(cond)                                                                               \
    do                                                                                             \
    {                                                                                              \
        if (!(cond))                                                                               \
        {                                                                                          \
            ++failures;                                                                            \
            PLOG_E(kTag, "FAIL %s:%d: %s", __FILE__, __LINE__, #cond);                             \
        }                                                                                          \
    } while (0)

PlatformImpl* gPlatform = nullptr;
std::string gCard;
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

// As in ProjectTest.cpp: runs the firmware until the file manager finishes what was just started.
uint8_t waitFileManager(const char* what, double timeoutSeconds = 60)
{
    auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    uint8_t last = newFileManager.getStatus();
    auto idleSince = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() < end)
    {
        if (last == fmIdle && std::chrono::steady_clock::now() - idleSince > std::chrono::milliseconds(500))
            return fmIdle;
        step();
        uint8_t s = newFileManager.getStatus();
        if (s >= fmLoadEnd)
        {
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

bool writeHostFile(const std::string& path, const std::string& data)
{
    std::ofstream out(path, std::ios::binary);
    out.write(data.data(), std::streamsize(data.size()));
    return bool(out);
}

// Mono 16-bit 44.1 kHz, every frame = value: the length and the value tell the files apart.
bool writeConstWav(const std::string& path, int frames, int16_t value)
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
    u16(1);
    u16(1);
    u32(44100);
    u32(44100 * 2);
    u16(2);
    u16(16);
    out.write("data", 4);
    u32(dataBytes);
    for (int i = 0; i < frames; ++i)
        u16(static_cast<uint16_t>(value));
    return bool(out);
}

// macOS keeps the extended attributes of "x" in "._x" on a FAT card and copies them along with "x".
bool isAppleDouble(const stdfs::path& p)
{
    return p.filename().string().rfind("._", 0) == 0;
}

struct WavInfo
{
    bool ok = false;
    uint16_t format = 0, channels = 0, bits = 0;
    uint32_t frames = 0;
    std::vector<int16_t> head; // first frames, 16-bit PCM only (left channel)
};

WavInfo readWav(const std::string& path)
{
    WavInfo w;
    std::ifstream in(path, std::ios::binary);
    char id[4];
    uint32_t size = 0;
    if (!in.read(id, 4) || std::memcmp(id, "RIFF", 4) != 0 || !in.read(reinterpret_cast<char*>(&size), 4) ||
        !in.read(id, 4) || std::memcmp(id, "WAVE", 4) != 0)
        return w;
    while (in.read(id, 4) && in.read(reinterpret_cast<char*>(&size), 4))
    {
        if (std::memcmp(id, "fmt ", 4) == 0)
        {
            std::vector<char> fmt(size);
            in.read(fmt.data(), size);
            std::memcpy(&w.format, fmt.data(), 2);
            std::memcpy(&w.channels, fmt.data() + 2, 2);
            std::memcpy(&w.bits, fmt.data() + 14, 2);
        }
        else if (std::memcmp(id, "data", 4) == 0)
        {
            if (w.channels == 0 || w.bits == 0)
                return w;
            w.frames = size / (w.channels * (w.bits / 8));
            if (w.format == 1 && w.bits == 16)
            {
                for (uint32_t i = 0; i < std::min<uint32_t>(w.frames, 64); ++i)
                {
                    int16_t frame[8]{};
                    in.read(reinterpret_cast<char*>(frame), w.channels * 2);
                    w.head.push_back(frame[0]);
                }
            }
            w.ok = true;
            return w;
        }
        else
        {
            in.seekg(size + (size & 1), std::ios::cur);
        }
    }
    return w;
}

std::string slotName(int slot)
{
    return mtProject.instrument[slot].isActive ? std::string(mtProject.instrument[slot].sample.file_name) : "(empty)";
}

const int16_t* slotData(int slot)
{
    return static_cast<const int16_t*>(mtProject.instrument[slot].sample.address);
}

struct OrderSample
{
    const char* name; // file name without .wav
    int frames;
    int16_t value;
};
// In the order the device's browser shows them (strcasecmp): upper/lower case mixed, "s10" before
// "s2" (no natural number order in the Sample Loader).
const OrderSample kOrder[] = {
    { "alpha", 4100, 1000 }, { "Beta", 4200, 2000 }, { "S1", 4300, 3000 },
    { "s10", 4400, 4000 },   { "s2", 4500, 5000 },   { "zeta", 4600, 6000 },
};
constexpr int kOrderCount = int(sizeof(kOrder) / sizeof(kOrder[0]));

// Slots 0..kOrderCount-1 hold kOrder in order.
void expectOrderSlots(const char* when)
{
    std::string slots;
    for (int i = 0; i <= kOrderCount; ++i)
        slots += (i ? ", " : "") + std::to_string(i + 1) + " " + slotName(i);
    PLOG_I(kTag, "%s: %s", when, slots.c_str());
    for (int i = 0; i < kOrderCount; ++i)
    {
        const OrderSample& o = kOrder[i];
        bool ok = mtProject.instrument[i].isActive && slotName(i) == o.name &&
                  mtProject.instrument[i].sample.length == uint32_t(o.frames) && slotData(i) != nullptr &&
                  slotData(i)[0] == o.value && slotData(i)[o.frames - 1] == o.value;
        if (!ok)
            PLOG_E(kTag, "%s: slot %d holds '%s' (%u frames, first %d), expected '%s' (%d frames, %d)", when, i + 1,
                   slotName(i).c_str(), mtProject.instrument[i].sample.length, slotData(i) ? slotData(i)[0] : -1,
                   o.name, o.frames, o.value);
        EXPECT(ok);
    }
    EXPECT(!mtProject.instrument[kOrderCount].isActive);
}

bool openProject(const char* dir, const char* name)
{
    EXPECT(newFileManager.createNewProjectInWorkspace());
    waitFileManager("new project");
    char d[256], n[256];
    std::snprintf(d, sizeof(d), "%s", dir);
    std::snprintf(n, sizeof(n), "%s", name);
    if (!newFileManager.openProject(d, n))
        return false;
    uint8_t s = waitFileManager(name);
    return s == fmLoadEnd || s == fmIdle;
}

// 1. Sample Loader: several files at once from a folder whose files were created out of order.
void testMultiImport(const std::string& card)
{
    const std::string dir = card + "/0-order";
    ::mkdir(dir.c_str(), 0777);
    // Created in an order that is neither the browser's nor its reverse.
    for (int i : { 5, 4, 1, 3, 0, 2 })
        EXPECT(writeConstWav(dir + "/" + kOrder[i].name + ".wav", kOrder[i].frames, kOrder[i].value));
    EXPECT(writeHostFile(dir + "/._s2.wav", "AppleDouble metadata, not a wave"));
    EXPECT(writeHostFile(dir + "/notes.txt", "not a sample"));
    ::mkdir((dir + "/sub").c_str(), 0777);
    // Dates in yet another order, a day apart: neither names nor dates may matter.
    std::error_code ec;
    const auto now = stdfs::file_time_type::clock::now();
    int age = 0;
    for (int i : { 1, 4, 0, 5, 2, 3 })
        stdfs::last_write_time(dir + "/" + kOrder[i].name + ".wav", now - std::chrono::hours(24 * ++age), ec);
    EXPECT(!ec);
    // The host's own order: creation order on FAT, name or hash order elsewhere.
    std::string raw;
    for (auto it = stdfs::directory_iterator(dir, ec); !ec && it != stdfs::directory_iterator(); it.increment(ec))
        raw += (raw.empty() ? "" : ", ") + it->path().filename().string();
    PLOG_I(kTag, "host directory order: %s", raw.c_str());

    // The Sample Loader's own browser (cSampleImporter::bindExplorerScratch) on our FileSystem.
    static char names[kMaxFilesListLength * (kMaxFileNameLen + 2)];
    static char* list[kMaxFilesListLength];
    FileBrowserData bd{};
    bd.mode = kSamplesBrowser;
    bd.maxFileNameLen = kMaxFileNameLen;
    bd.maxBrowserListLen = kMaxFilesListLength;
    bd.fileNamesBuffer = names;
    bd.fileNamesBufferSize = int(sizeof(names));
    bd.defaultPath = "";
    bd.customExtension = "wav;pti";
    bd.browserList = list;
    std::snprintf(bd.currentPath, sizeof(bd.currentPath), "%s", "0-order");
    FileBrowser browser;
    browser.start(gPlatform->getFileSystem(), &bd);

    std::string shown;
    for (int i = 0; i < bd.browserListLength; ++i)
        shown += std::string(i ? ", " : "") + list[i];
    PLOG_I(kTag, "Sample Loader list: %s", shown.c_str());
    std::string expected = "/.., /sub";
    for (const OrderSample& o : kOrder)
        expected += std::string(", ") + o.name + ".wav";
    EXPECT(shown == expected);

    // Select every file (rows 2..7) and add them from slot 1, as cSampleImporter::importSamples.
    EXPECT(newFileManager.importSamplesToProject(bd.currentPath, list, 2, uint16_t(bd.browserListLength - 1), 0, 0,
                                                 MAX_16BIT, false, FileManagerOperation::SampleLoadMode::kRam));
    uint8_t s = waitFileManager("import samples");
    EXPECT(s == fmImportSamplesEnd || s == fmIdle);
    expectOrderSlots("after import");
}

// 2. Saved, copied out of order, reopened.
void testCopiedProject(const std::string& card)
{
    char projectsDir[] = "/Projects";
    char projectName[] = "Order";
    EXPECT(newFileManager.saveProject(projectsDir, projectName));
    uint8_t s = waitFileManager("save project");
    EXPECT(s == fmSaveEnd || s == fmIdle);

    const std::string src = card + "/Projects/Order";
    for (int i = 0; i < kOrderCount; ++i)
    {
        std::string pti = src + "/instruments/" + std::to_string(i + 1) + " " + kOrder[i].name + ".pti";
        struct stat st;
        if (::stat(pti.c_str(), &st) != 0)
            PLOG_E(kTag, "missing %s", pti.c_str());
        EXPECT(::stat(pti.c_str(), &st) == 0);
    }

    // A computer copies the project: every file created in reverse name order, slots 1 and 3 in the
    // "%02d name.pti" form, a macOS metadata file that looks like an instrument of slot 2.
    const stdfs::path dst = card + "/Projects/Order Copy";
    std::error_code ec;
    std::vector<stdfs::path> files;
    for (auto it = stdfs::recursive_directory_iterator(src, ec); !ec && it != stdfs::recursive_directory_iterator();
         it.increment(ec))
        files.push_back(it->path());
    EXPECT(!ec);
    std::sort(files.begin(), files.end()); // directories before their files
    for (const stdfs::path& p : files)
        if (stdfs::is_directory(p, ec))
            stdfs::create_directories(dst / stdfs::relative(p, src, ec), ec);
    stdfs::create_directories(dst, ec);
    std::sort(files.rbegin(), files.rend());
    for (const stdfs::path& p : files)
    {
        if (stdfs::is_directory(p, ec) || isAppleDouble(p))
            continue;
        std::string rel = stdfs::relative(p, src, ec).string();
        if (rel == "instruments/1 alpha.pti")
            rel = "instruments/01 alpha.pti";
        else if (rel == "instruments/3 S1.pti")
            rel = "instruments/03 S1.pti";
        EXPECT(stdfs::copy_file(p, dst / rel, ec));
    }
    EXPECT(writeHostFile(dst.string() + "/instruments/._2 Beta.pti", "AppleDouble metadata"));

    EXPECT(openProject("/Projects", "Order Copy"));
    expectOrderSlots("Order Copy opened");
    EXPECT(openProject("/Projects", "Order"));
    expectOrderSlots("Order reopened");
}

// Streamed samples: longer than the pre-cache, read from the card by LBA (FileSystem::enableFastSeek,
// readSectorsAsync), not from memory.
const OrderSample kStream[] = {
    { "long a", 40000, 1100 }, { "Long b", 41000, 2200 }, { "long c", 42000, 3300 },
};
constexpr int kStreamCount = int(sizeof(kStream) / sizeof(kStream[0]));

// The frame `frame` of slot `slot` as the stream reads it: the instrument's cluster table -> LBA -> sector.
bool readStreamedFrame(int slot, uint32_t frame, int16_t& out)
{
    const auto& mem = mtProject.sampleMemory[slot];
    uint32_t lba = 0, contiguous = 0;
    if (!mem.isStreamed ||
        !voiceStreamManager.translateOffsetToLba(slot, mem.fileDataOffset + frame * 2, lba, contiguous))
        return false;
    FileSystem* fs = gPlatform->getFileSystem();
    alignas(4) static uint8_t sector[512];
    bool started = false;
    for (int i = 0; i < 2000 && !(started = fs->readSectorsAsync(sector, lba, 1)); ++i)
    {
        fs->waitAsyncRead(); // the engine's own read, if any
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!started || !fs->waitAsyncRead())
        return false;
    std::memcpy(&out, sector + (mem.fileDataOffset + frame * 2) % 512, 2);
    return true;
}

void expectStreamSlots(const char* when, int firstSlot)
{
    std::string slots;
    for (int i = 0; i < kStreamCount; ++i)
    {
        const int slot = firstSlot + i;
        const OrderSample& o = kStream[i];
        int16_t late = -1;
        bool read = readStreamedFrame(slot, uint32_t(o.frames - 10), late);
        slots += (i ? ", " : "") + std::to_string(slot + 1) + " " + slotName(slot) + " = " + std::to_string(late);
        bool ok = slotName(slot) == o.name && mtProject.instrument[slot].sample.length == uint32_t(o.frames) &&
                  mtProject.sampleMemory[slot].isStreamed && slotData(slot) != nullptr && slotData(slot)[0] == o.value &&
                  read && late == o.value;
        if (!ok)
            PLOG_E(kTag, "%s: slot %d '%s' streamed %d, frame %d = %d (read %d), expected '%s' = %d", when, slot + 1,
                   slotName(slot).c_str(), int(mtProject.sampleMemory[slot].isStreamed), o.frames - 10, late,
                   int(read), o.name, o.value);
        EXPECT(ok);
    }
    PLOG_I(kTag, "%s (streamed, value near the end): %s", when, slots.c_str());
    // Nothing left over from the project opened before (a half-cleared Workspace keeps its instruments).
    for (int slot = 0; slot < kSampleInstrumentsCount; ++slot)
    {
        if (slot >= firstSlot && slot < firstSlot + kStreamCount)
            continue;
        if (mtProject.instrument[slot].isActive)
            PLOG_E(kTag, "%s: slot %d holds '%s', expected empty", when, slot + 1, slotName(slot).c_str());
        EXPECT(!mtProject.instrument[slot].isActive);
    }
    // ...and no instrument files of other slots in the Workspace: they would be loaded into a project of the
    // old layout (instrument_NN.mti), as the stock card's projects showed on a FAT card.
    std::error_code ec;
    for (auto it = stdfs::directory_iterator(gCard + "/Workspace/instruments", ec);
         !ec && it != stdfs::directory_iterator(); it.increment(ec))
    {
        const std::string name = it->path().filename().string();
        int number = 0;
        if (isAppleDouble(it->path()) || std::sscanf(name.c_str(), "instrument_%d", &number) != 1)
            continue;
        bool own = number - 1 >= firstSlot && number - 1 < firstSlot + kStreamCount;
        if (!own)
            PLOG_E(kTag, "%s: Workspace/instruments/%s is left over", when, name.c_str());
        EXPECT(own);
    }
}

// 3. Streamed samples, imported out of creation order, then the project saved, copied out of order
//    and opened after another project (the workspace files are made anew each time).
void testStreamed(const std::string& card)
{
    EXPECT(newFileManager.createNewProjectInWorkspace());
    waitFileManager("new project");
    const std::string dir = card + "/1-stream";
    ::mkdir(dir.c_str(), 0777);
    for (int i : { 2, 0, 1 })
        EXPECT(writeConstWav(dir + "/" + kStream[i].name + ".wav", kStream[i].frames, kStream[i].value));

    static char names[kMaxFilesListLength * (kMaxFileNameLen + 2)];
    static char* list[kMaxFilesListLength];
    FileBrowserData bd{};
    bd.mode = kSamplesBrowser;
    bd.maxFileNameLen = kMaxFileNameLen;
    bd.maxBrowserListLen = kMaxFilesListLength;
    bd.fileNamesBuffer = names;
    bd.fileNamesBufferSize = int(sizeof(names));
    bd.defaultPath = "";
    bd.customExtension = "wav;pti";
    bd.browserList = list;
    std::snprintf(bd.currentPath, sizeof(bd.currentPath), "%s", "1-stream");
    FileBrowser browser;
    browser.start(gPlatform->getFileSystem(), &bd);
    EXPECT(bd.browserListLength == kStreamCount + 1);

    // Slots 3.. on purpose: the stream ranges of slots 1-2 from before must not get in the way.
    EXPECT(newFileManager.importSamplesToProject(bd.currentPath, list, 1, uint16_t(kStreamCount), 2, 0, MAX_16BIT,
                                                 false, FileManagerOperation::SampleLoadMode::kStream));
    uint8_t s = waitFileManager("import streamed samples");
    EXPECT(s == fmImportSamplesEnd || s == fmIdle);
    expectStreamSlots("streamed import", 2);

    char projectsDir[] = "/Projects";
    char projectName[] = "Stream";
    EXPECT(newFileManager.saveProject(projectsDir, projectName));
    s = waitFileManager("save streamed project");
    EXPECT(s == fmSaveEnd || s == fmIdle);

    // Copied with the instruments in reverse order of creation.
    const stdfs::path src = card + "/Projects/Stream", dst = card + "/Projects/Stream Copy";
    std::error_code ec;
    std::vector<stdfs::path> files;
    for (auto it = stdfs::recursive_directory_iterator(src, ec); !ec && it != stdfs::recursive_directory_iterator();
         it.increment(ec))
        files.push_back(it->path());
    std::sort(files.begin(), files.end());
    stdfs::create_directories(dst, ec);
    for (const stdfs::path& p : files)
        if (stdfs::is_directory(p, ec))
            stdfs::create_directories(dst / stdfs::relative(p, src, ec), ec);
    std::sort(files.rbegin(), files.rend());
    for (const stdfs::path& p : files)
        if (!stdfs::is_directory(p, ec) && !isAppleDouble(p))
            EXPECT(stdfs::copy_file(p, dst / stdfs::relative(p, src, ec), ec));

    EXPECT(openProject("/Projects", "Order"));
    expectOrderSlots("Order between streamed projects");
    EXPECT(openProject("/Projects", "Stream Copy"));
    expectStreamSlots("Stream Copy opened", 2);
    EXPECT(openProject("/Projects", "Order"));
    EXPECT(openProject("/Projects", "Stream"));
    expectStreamSlots("Stream reopened", 2);
}

// 4. The projects of a stock Tracker card, one at a time.
void testStockProjects(const std::string& card, const std::string& stock)
{
    std::error_code ec;
    std::vector<std::string> names;
    for (auto it = stdfs::directory_iterator(stock + "/Projects", ec); !ec && it != stdfs::directory_iterator();
         it.increment(ec))
        if (it->is_directory(ec) && it->path().filename().string()[0] != '.')
            names.push_back(it->path().filename().string());
    std::sort(names.begin(), names.end());
    EXPECT(!names.empty());

    for (const std::string& name : names)
    {
        const std::string dst = card + "/Projects/" + name;
        stdfs::copy(stock + "/Projects/" + name, dst, stdfs::copy_options::recursive, ec);
        EXPECT(!ec);
        if (!openProject("/Projects", name.c_str()))
        {
            PLOG_E(kTag, "%s: not opened", name.c_str());
            EXPECT(false);
            continue;
        }
        int checked = 0, bad = 0;
        for (int i = 0; i < kSampleInstrumentsCount; ++i)
        {
            char wavName[32];
            std::snprintf(wavName, sizeof(wavName), "instr%02d.wav", i + 1);
            std::string wavPath;
            for (auto it = stdfs::directory_iterator(dst, ec); !ec && it != stdfs::directory_iterator();
                 it.increment(ec))
                if (strcasecmp(it->path().filename().c_str(), "samples") == 0)
                    for (auto jt = stdfs::directory_iterator(it->path(), ec);
                         !ec && jt != stdfs::directory_iterator(); jt.increment(ec))
                        if (strcasecmp(jt->path().filename().c_str(), wavName) == 0)
                            wavPath = jt->path().string();
            if (wavPath.empty())
                continue;
            WavInfo w = readWav(wavPath);
            if (!w.ok || !mtProject.instrument[i].isActive)
                continue;
            ++checked;
            bool ok = mtProject.instrument[i].sample.length == w.frames;
            const int16_t* data = slotData(i);
            for (size_t k = 0; ok && k < w.head.size(); ++k)
                ok = data != nullptr && data[k] == w.head[k];
            if (!ok)
            {
                ++bad;
                PLOG_E(kTag, "%s: slot %d '%s' (%u frames) is not %s (%u frames, %u ch, %u bit)", name.c_str(), i + 1,
                       slotName(i).c_str(), mtProject.instrument[i].sample.length, wavName, w.frames, w.channels,
                       w.bits);
            }
        }
        PLOG_I(kTag, "%s: %d slot(s) checked against samples/instrNN.wav, %d wrong", name.c_str(), checked, bad);
        EXPECT(bad == 0);
        stdfs::remove_all(dst, ec);
    }
}
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: %s <card dir> [stock card dir]\n", argv[0]);
        return 2;
    }
    const std::string card = argv[1];
    gCard = card;
    polypi::logSetLevel(polypi::LogLevel::kInfo);

    PlatformImpl::Options options;
    options.display = PlatformImpl::DisplayKind::kNull;
    options.sdRoot = card;
    options.configBinPath = card + "/../polypi-sample-order-test-config.bin";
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
    runFor(3.0);
    EXPECT(newFileManager.createNewProjectInWorkspace());
    waitFileManager("new project");

    testMultiImport(card);
    testCopiedProject(card);
    testStreamed(card);
    if (argc >= 3)
        testStockProjects(card, argv[2]);

    runFor(0.5);
    audio.stop();
    PLOG_I(kTag, "%s (%d failure(s))", failures == 0 ? "PASS" : "FAILED", failures);
    polypi::logClose();
    std::_Exit(failures == 0 ? 0 : 1);
}
