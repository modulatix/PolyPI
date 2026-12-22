// A synth author's day: plugin files on the card come, change, break and go, with the firmware running.
//
//   polypi_synth_files_test <card dir> <out dir> <folder with SINE's plugin file> [--reopen]
//
// First run, on a card without a single engine (PolyPI's own are kept away):
//   1. only files that cannot be used - for another platform, another interface version, half copied, zeroes at the
//      end, a hardware .psyn, noise, a module without a synth in it: no engine, one log line for each, no crash;
//   2. SINE is copied to the card and the card looked through again: listed, plays;
//   3. its file is replaced while the part plays: the new one plays;
//   4. its file is damaged, then removed while in use: goes on playing;
//   5. a project with the part on SINE is saved.
// --reopen, a new start without SINE, with PolyPI's own engines: the project opens on the first engine there is.
#include "PluginTestSupport.h"

#include "plugins/PluginFile.h"
#include "fileManager.h"
#include "fileManagerDefs.h"
#include "mtSequencer.h"
#include "mtStructs.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace plugintest;
namespace fs = std::filesystem;

namespace
{
char kProjects[] = "/Projects";
char kProject[] = "Synth Files Test";

std::string readFile(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void writeFile(const fs::path& path, const std::string& data)
{
    std::ofstream(path, std::ios::binary).write(data.data(), std::streamsize(data.size()));
}

// The plugin file with another header line and (if given) another module, SIZE and CKSUM made right.
std::string changed(const std::string& file, const std::string& key, const std::string& value, const char* module = nullptr)
{
    const size_t body = file.find("\n\n") + 2;
    std::string head = file.substr(0, body), payload = module != nullptr ? module : file.substr(body);
    auto put = [&head](const std::string& k, const std::string& v)
    {
        const size_t at = head.find("\n" + k + " = ") + 1;
        head.replace(at, head.find('\n', at) - at, k + " = " + v);
    };
    put(key, value);
    put("SIZE", std::to_string(payload.size()));
    const std::string all = head + payload;
    const std::span<const uint8_t> data(reinterpret_cast<const uint8_t*>(all.data()), all.size());
    polypi::PluginHeader h;
    std::string why;
    EXPECT(polypi::parsePluginHeader(data, h, why));
    put("CKSUM", std::to_string(polypi::pluginChecksum(data, h)));
    return head + payload;
}

bool logged(const std::string& out, const char* file, const char* why)
{
    const std::string log = readFile(out + "/synth-files.log");
    size_t lines = 0;
    for (size_t at = 0; (at = log.find(file, at)) != std::string::npos; ++at)
    {
        const std::string line = log.substr(at, log.find('\n', at) - at);
        lines += line.find("skipped: ") != std::string::npos && line.find(why) != std::string::npos;
    }
    return lines == 1;
}

void firstRun(const std::string& card, const std::string& out, const std::string& sine)
{
    const fs::path synths = fs::path(card) / "System/Synths";
    const std::string suffix = polypi::pluginFileSuffix(polypi::PluginKind::kSynth);
    const std::string other = std::string(polypi::pluginPlatform()) == "armhf" ? "arm64" : "armhf";
    fs::create_directories(synths);
    writeFile(synths / ("SINE." + other + ".synth"), changed(sine, "PLATFORM", other));
    writeFile(synths / "OLDAPI.synth", changed(sine, "API", "99"));
    writeFile(synths / "HALF.synth", sine.substr(0, sine.size() / 2));
    writeFile(synths / "ZEROES.synth", sine.substr(0, sine.size() - 5000) + std::string(5000, '\0'));
    writeFile(synths / "NOISE.synth", "\x7f"
                                      "ELF and nothing else");
    writeFile(synths / "EMPTY.synth", "");
    writeFile(synths / "NOCODE.synth", changed(sine, "CODE_NAME", "NOCODE", "this is no module"));
    writeFile(synths / "._SINE.synth", "macOS metadata on a FAT card");
    writeFile(synths / "REAL.psyn", "PSYN" + std::string(200, '\x01')); // Cortex-M code of a Tracker's card

    Synth& synth = boot(card, out, "synth-files.log", ""); // "": no engines of PolyPI's own
    PLOG_I(kTag, "bad files only: %s", engineList(synth).c_str());
    EXPECT(engineList(synth) == "NONE (1)"); // the firmware's own silent stand-in
    EXPECT(logged(out, ("SINE." + other + ".synth").c_str(), ("built for " + other).c_str()));
    EXPECT(logged(out, "OLDAPI.synth", "interface 99"));
    EXPECT(logged(out, "HALF.synth", "damaged"));
    EXPECT(logged(out, "ZEROES.synth", "wrong checksum"));
    EXPECT(logged(out, "NOISE.synth", "not a PolyPI plugin file"));
    EXPECT(logged(out, "EMPTY.synth", "not a PolyPI plugin file"));
    EXPECT(logged(out, "NOCODE.synth", ""));
    EXPECT(logged(out, "*.psyn", "Polyend hardware"));
    writeSynthLine();
    playEngine("no-engines", out, 1.0, false);

    const fs::path file = synths / ("SINE" + suffix);
    writeFile(file, sine);
    synth.rescanPlugins(); // what the firmware does when a card is inserted
    PLOG_I(kTag, "SINE added: %s", engineList(synth).c_str());
    EXPECT(synth.getSynthTypes().size() == 1);
    const int id = engineId(synth, "SINE");
    EXPECT(id == 100); // the first dynamic id
    EXPECT(logged(out, "HALF.synth", "damaged")); // still one line, not one per look
    EXPECT(selectEngine(synth, id));
    playEngine("SINE", out, 2.0);

    // A new build over the old one, while notes sound.
    mtProject.values.globalTempo = 120.0f;
    sequencer.playPattern();
    runFor(0.5);
    writeFile(file, changed(sine, "DISPLAY_NAME", "Second Build"));
    synth.rescanPlugins();
    runFor(0.5);
    sequencer.stop();
    EXPECT(readFile(out + "/synth-files.log").find("SINE (Second Build) from") != std::string::npos);
    EXPECT(engineId(synth, "SINE") == id);
    playEngine("SINE-second", out, 2.0);

    writeFile(file, sine.substr(0, 9000));
    synth.rescanPlugins();
    EXPECT(logged(out, ("SINE" + suffix).c_str(), "damaged"));
    playEngine("SINE-file-damaged", out, 1.0);

    EXPECT(newFileManager.saveProject(kProjects, kProject));
    const uint8_t saved = waitFileManager("save project");
    EXPECT(saved == fmSaveEnd || saved == fmIdle);
    fs::remove(file);
    synth.rescanPlugins();
    playEngine("SINE-file-gone", out, 1.0);
}

void reopen(const std::string& card, const std::string& out)
{
    Synth& synth = boot(card, out, "synth-files-reopen.log");
    PLOG_I(kTag, "engines: %s", engineList(synth).c_str());
    EXPECT(engineId(synth, "SINE") == -1);
    EXPECT(engineId(synth, "CHIP") == 8);
    EXPECT(newFileManager.openProject(kProjects, kProject));
    const uint8_t opened = waitFileManager("open project", 60);
    EXPECT(opened == fmLoadEnd || opened == fmIdle);
    PLOG_I(kTag, "part 1 was SINE, is %s / %s", synth.getSynthName(kPart).c_str(), synth.getPatchName(kPart).c_str());
    EXPECT(synth.getSynthName(kPart).find("CHIP") != std::string::npos || synth.getSynthName(kPart).find("OXIDE") != std::string::npos);
    writeSynthLine();
    playEngine("reopened", out, 2.0);
}
} // namespace

int main(int argc, char** argv)
{
    if (argc < 4)
    {
        std::fprintf(stderr, "usage: %s <card dir> <out dir> <folder with SINE's plugin file> [--reopen]\n", argv[0]);
        return 2;
    }
    const std::string card = argv[1], out = argv[2];
    if (argc > 4 && std::strcmp(argv[4], "--reopen") == 0)
        reopen(card, out);
    else
        firstRun(card, out, readFile(argv[3] + ("/SINE" + polypi::pluginFileSuffix(polypi::PluginKind::kSynth))));
    finish();
}
