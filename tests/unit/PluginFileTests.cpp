// The plugin file format (src/plugins/PluginFile, PluginModule) and the copies of PolyPI's own plugins on the card
// (BundledPlugins), without the firmware running.
//
//   polypi_plugin_file_tests <folder with this build's plugin files>
#include "platform/Log.h"
#include "plugins/BundledPlugins.h"
#include "plugins/PluginFile.h"
#include "plugins/PluginModule.h"
#include "storage/FileSystemImpl.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace polypi;

namespace
{
int failures = 0, checks = 0;

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        if (!(cond))                                                                               \
        {                                                                                          \
            ++failures;                                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                   \
        }                                                                                          \
    } while (0)

using Bytes = std::vector<uint8_t>;

Bytes readFile(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void writeFile(const fs::path& path, const Bytes& data)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
}

Bytes bytes(const std::string& s)
{
    return Bytes(s.begin(), s.end());
}

// Why the file is refused as a synth for this platform; empty when it is accepted.
std::string refusal(const Bytes& file)
{
    PluginHeader h;
    std::string why;
    if (parsePluginHeader(file, h, why) && isPluginUsable(h, PluginKind::kSynth, 1, why) && isPluginIntact(file, h, why))
        return {};
    return why;
}

bool has(const std::string& s, const char* part)
{
    return s.find(part) != std::string::npos;
}

// The file with a header line changed; the checksum is made right again.
Bytes withField(const Bytes& file, const std::string& key, const std::string& value)
{
    PluginHeader h;
    std::string why;
    parsePluginHeader(file, h, why);
    std::string text(file.begin(), file.begin() + long(h.payloadOffset));
    const Bytes module(file.begin() + long(h.payloadOffset), file.end());
    auto put = [&text](const std::string& k, const std::string& v)
    {
        const size_t at = text.find("\n" + k + " = ") + 1;
        text.replace(at, text.find('\n', at) - at, k + " = " + v);
    };
    auto whole = [&]
    {
        Bytes out = bytes(text);
        out.insert(out.end(), module.begin(), module.end());
        return out;
    };
    put(key, value);
    const Bytes out = whole();
    parsePluginHeader(out, h, why);
    put("CKSUM", std::to_string(pluginChecksum(out, h)));
    return whole();
}

void testFormat(const Bytes& good)
{
    CHECK(refusal(good).empty()); // sdk/build_plugin.sh and its cksum command agree with PluginFile.cpp
    PluginHeader h;
    std::string why;
    CHECK(parsePluginHeader(good, h, why));
    CHECK(h.text("CODE_NAME") == "CHIP");
    CHECK(h.number("TYPE_ID_PLAY_TRACKER", -1) == 8);
    CHECK(h.number("NO_SUCH_KEY", 7) == 7);
    // The first 4 KB are enough for the header.
    CHECK(parsePluginHeader(std::span(good).first(PluginHeader::kMaxSize), h, why) && h.payloadSize > 4096);

    CHECK(has(refusal({}), "not a PolyPI plugin"));
    CHECK(has(refusal(bytes("PSYN\1\0\2\0")), "not a PolyPI plugin"));
    CHECK(has(refusal(bytes("PolyPI plugin 2\nKIND = synth\n\n")), "not a PolyPI plugin"));
    CHECK(has(refusal(bytes("PolyPI plugin 1\nKIND = synth\n")), "no end"));
    CHECK(has(refusal(bytes("PolyPI plugin 1\nKIND = synth\n\nxyz")), "SIZE"));
    CHECK(has(refusal(bytes("PolyPI plugin 1\nSIZE = 99999999999\nCKSUM = 1\n\nxyz")), "SIZE"));
    CHECK(has(refusal(bytes("PolyPI plugin 1\n" + std::string(9000, 'x'))), "no end"));

    // Damage: a copy that stopped half way, one that was never written out (zeroes), a flipped bit anywhere.
    CHECK(has(refusal(Bytes(good.begin(), good.begin() + long(good.size() / 2))), "bytes instead of"));
    Bytes bad = good;
    std::fill(bad.begin() + long(bad.size() / 2), bad.end(), 0);
    CHECK(has(refusal(bad), "checksum"));
    for (size_t at : {size_t(40), h.payloadOffset + 1, good.size() / 3, good.size() - 1})
    {
        bad = good;
        bad[at] ^= 1;
        CHECK(!refusal(bad).empty());
    }
    bad = good;
    bad.push_back(0);
    CHECK(!refusal(bad).empty());

    const std::string other = std::string(pluginPlatform()) == "armhf" ? "arm64" : "armhf";
    CHECK(refusal(withField(good, "DISPLAY_NAME", "Another")).empty());
    CHECK(has(refusal(withField(good, "PLATFORM", other)), ("built for " + other).c_str()));
    CHECK(has(refusal(withField(good, "API", "2")), "interface 2"));
    CHECK(has(refusal(withField(good, "KIND", "effect")), "KIND"));
}

void testModule(const Bytes& good)
{
    PluginHeader h;
    std::string why;
    CHECK(parsePluginHeader(good, h, why));
    const auto module = std::span(good).subspan(h.payloadOffset);
    auto a = PluginModule::open(module, "a", why);
    auto b = PluginModule::open(module, "b", why);
    CHECK(a && b);
    if (a && b)
    {
        CHECK(a->symbol("polypi_synth") != nullptr);
        CHECK(a->symbol("psyn_plugin_entry") == nullptr);              // nothing else is exported
    }
    for (int i = 0; i < 50; ++i) // no descriptors or files left behind
        CHECK(PluginModule::open(module, "again", why) != nullptr);
    why.clear();
    CHECK(PluginModule::open(bytes("this is no module"), "bad", why) == nullptr);
    CHECK(!why.empty());
}

void testInstall(const fs::path& tmp, const Bytes& good, const std::string& name)
{
    const fs::path from = tmp / "plugins", card = tmp / "card", onCard = card / "System/Synths" / name;
    writeFile(from / name, good);
    writeFile(from / "OTHER.otherplatform.synth", bytes("not for this program"));
    const std::string effect = "haas" + pluginFileSuffix(PluginKind::kEffect);
    writeFile(from / effect, withField(good, "KIND", "effect"));
    // A real .ptfx of a Tracker's card (its functions are somewhere in the code) and one PolyPI 0.2.0 wrote.
    Bytes hardware(472 + 64, 0), codeless(476, 0);
    std::memcpy(hardware.data(), "PTFX\1", 5);
    std::memcpy(codeless.data(), "PTFX\1", 5);
    hardware[0x50] = 0x21;
    const fs::path effects = card / "System/Effects";
    writeFile(effects / "haas.ptfx", codeless);
    writeFile(effects / "delay.ptfx", hardware);
    fs::create_directories(card);
    FileSystemImpl sd;
    sd.init(card.string());

    CHECK(installBundledPlugins(sd, from.string()) == 2);
    CHECK(readFile(onCard) == good);
    CHECK(fs::exists(effects / effect));
    CHECK(!fs::exists(effects / "haas.ptfx"));
    CHECK(fs::exists(effects / "delay.ptfx"));
    writeFile(effects / "haas.ptfx", hardware);
    installBundledPlugins(sd, from.string());
    CHECK(fs::exists(effects / "haas.ptfx"));
    CHECK(!fs::exists(card / "System/Synths/OTHER.otherplatform.synth"));
    CHECK(installBundledPlugins(sd, from.string()) == 0);

    Bytes damaged = good;
    damaged[good.size() / 2] ^= 1;
    writeFile(onCard, damaged);
    CHECK(installBundledPlugins(sd, from.string()) == 1); // repaired
    CHECK(readFile(onCard) == good);

    writeFile(onCard, withField(good, "DISPLAY_NAME", "An older one"));
    CHECK(installBundledPlugins(sd, from.string()) == 1); // updated
    CHECK(readFile(onCard) == good);

    const Bytes own = withField(good, "BUNDLED", "0");
    writeFile(onCard, own);
    writeFile(card / "System/Synths/MINE.synth", bytes("the user's"));
    CHECK(installBundledPlugins(sd, from.string()) == 0); // the user's own build stays
    CHECK(readFile(onCard) == own);
    CHECK(fs::exists(card / "System/Synths/MINE.synth"));

    CHECK(installBundledPlugins(sd, "") == 0);
    CHECK(installBundledPlugins(sd, (tmp / "nowhere").string()) == 0);
    CHECK(sd.openFileCount() == 0);
}
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: %s <folder with plugin files>\n", argv[0]);
        return 2;
    }
    logSetLevel(LogLevel::kError);
    CHECK(bundledPluginsDir() == fs::canonical(argv[1]).string());
    const std::string name = "CHIP" + pluginFileSuffix(PluginKind::kSynth);
    const Bytes good = readFile(fs::path(argv[1]) / name);
    CHECK(good.size() > 10000);
    std::string tmp = (fs::temp_directory_path() / "polypi-plugins-XXXXXX").string();
    if (good.empty() || ::mkdtemp(tmp.data()) == nullptr)
        return 1;
    ::setenv("HOME", tmp.c_str(), 1); // macOS: PluginModule's copies go there, not into the user's cache
    testFormat(good);
    testModule(good);
    testInstall(tmp, good, name);
    fs::remove_all(tmp);
    std::printf("%d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
