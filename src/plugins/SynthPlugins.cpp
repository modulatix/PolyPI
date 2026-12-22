// On the hardware synth/source/synths/PsynLoader scans /System/Synths/*.psyn, copies an image into SDRAM,
// relocates it and calls its entry point. A .psyn is Cortex-M7 machine code; here an engine is a module of this
// platform in a plugin file (<CODE>.<platform>.synth, PluginFile.h) in the same folder of the card, built from
// the same SDK sources by sdk/build_plugin.sh.
//
// The rest of PsynLoader stays as on the device: type ids given in the order of the file names, metadata, voice
// sleep, sample slots, randomize, eviction, the rescan after the card was changed. It works on the made-up
// .psyn files of the folder below and calls loadSynthPlugin() instead of jumping into the image (patch 0007).
#include "plugins/SynthPlugins.h"

#include "platform/Log.h"
#include "plugins/PluginFile.h"
#include "plugins/PluginModule.h"

#include "polypi_plugin.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace polypi
{
namespace
{
const char* kTag = "synths";

// The interface as the first plugin files were built with it. A newer SDK may add functions at the end of the
// tables; if one of these fails after moving to another firmware release, the old files would call the wrong
// function: give the new interface a number of its own (PSYN_API_VERSION, API in the files).
constexpr size_t kPointer = sizeof(void*);
static_assert(PSYN_API_VERSION == 1);
static_assert(offsetof(PsynHostApi, slot_alloc) == (kPointer == 8 ? 16 : 12));
static_assert(offsetof(PsynHostApi, free_wav_file) == offsetof(PsynHostApi, slot_alloc) + 17 * kPointer);
static_assert(offsetof(PsynPluginApi, randomize_patch) == 18 * kPointer);
static_assert(sizeof(PsynMidiEvent) == 8 && sizeof(PsynVoiceContext) == 8 && sizeof(PsynLayoutElement) == 4);
static_assert(sizeof(PsynSampleData) == kPointer + (kPointer == 8 ? 16 : 12));
static_assert(sizeof(PsynParamDesc) == (kPointer == 8 ? 32 : 24) && sizeof(PsynMacroModDesc) == 8);
static_assert(sizeof(PsynMacroDesc) == (kPointer == 8 ? 80 : 72) && sizeof(PsynSampleSlotDesc) == 2 * kPointer + (kPointer == 8 ? 8 : 4));
static_assert(sizeof(PolypiSynth) == 8 + kPointer);

struct SynthPlugin
{
    std::string code;
    std::string file;                     // on the card, "CHIP.armhf.synth"
    uint32_t checksum = 0;
    size_t size = 0;
    std::vector<uint8_t> psyn;            // what PsynLoader sees: PsynHeader + size and checksum
    std::unique_ptr<PluginModule> loaded; // opened by the scan, taken by the first loadSynthPlugin()
};

bool sameIgnoringCase(char x, char y)
{
    return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
}

bool sameName(const std::string& a, const std::string& b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), sameIgnoringCase);
}

bool endsWithIgnoreCase(const std::string& s, const std::string& end)
{
    return s.size() > end.size() && std::equal(end.rbegin(), end.rend(), s.rbegin(), sameIgnoringCase);
}

void copyText(char* dst, size_t dstSize, const std::string& s)
{
    std::memset(dst, 0, dstSize);
    std::memcpy(dst, s.data(), std::min(s.size(), dstSize - 1));
}

// The header psyn_builder.py would write for the same engine (psyn.conf has its arguments), and 8 bytes that
// change with the file. PsynLoader wants a non-empty image; it is never executed.
std::vector<uint8_t> psynImage(const PluginHeader& h, size_t fileSize)
{
    PsynHeader p{};
    p.magic = PSYN_MAGIC;
    p.api_version = PSYN_API_VERSION;
    p.flags = uint16_t((h.number("HAS_SAMPLE_SLOTS", 0) ? PSYN_FLAG_HAS_SAMPLE_SLOTS : 0) |
                       (h.number("SUPPORTS_IDLE_SLEEP", 0) ? PSYN_FLAG_SUPPORTS_IDLE_SLEEP : 0) |
                       (h.number("HAS_VOICE_TICK_IDLE", 0) ? PSYN_FLAG_HAS_VOICE_TICK_IDLE : 0) |
                       (h.number("HAS_RANDOMIZE_PATCH", 0) ? PSYN_FLAG_HAS_RANDOMIZE_PATCH : 0));
    p.type_id_wave = uint16_t(h.number("TYPE_ID_WAVE", 0));
    p.type_id_play_tracker = uint16_t(h.number("TYPE_ID_PLAY_TRACKER", 0));
    copyText(p.code_name, sizeof(p.code_name), h.text("CODE_NAME"));
    copyText(p.display_name, sizeof(p.display_name), h.text("DISPLAY_NAME"));
    copyText(p.patch_folder, sizeof(p.patch_folder), h.text("PATCH_FOLDER"));
    p.max_voices = uint8_t(std::clamp(h.number("MAX_VOICES", 8), 1, 8));
    p.default_voices = uint8_t(std::clamp(h.number("DEFAULT_VOICES", 4), 1, int(p.max_voices)));
    p.output_channels = uint8_t(std::clamp(h.number("OUTPUT_CHANNELS", 2), 0, 2));
    p.renders_aux_sends = h.number("RENDERS_AUX", 0) ? 1 : 0;
    const uint32_t mark[2] = {uint32_t(fileSize), h.checksum};
    p.code_size = sizeof(mark);
    std::vector<uint8_t> image(sizeof(p) + sizeof(mark));
    std::memcpy(image.data(), &p, sizeof(p));
    std::memcpy(image.data() + sizeof(p), mark, sizeof(mark));
    return image;
}

const PolypiSynth* exportedSynth(const PluginModule& module, std::string& why)
{
    const auto* synth = static_cast<const PolypiSynth*>(module.symbol("polypi_synth"));
    if (synth == nullptr || synth->entry == nullptr)
        why = "it is not a synth module (no polypi_synth in it)";
    else if (synth->hostApiSize > sizeof(PsynHostApi))
        why = "built with a newer SDK than this PolyPI has: update PolyPI";
    else
        return synth;
    return nullptr;
}

class SynthPluginsFileSystem final : public polysynth::FileSystem
{
  public:
    explicit SynthPluginsFileSystem(std::unique_ptr<polysynth::FileSystem> cardFolder) : card(std::move(cardFolder)) {}

    std::vector<std::string_view> listFiles(const std::string& path,
                                            std::function<bool(const std::string& name)> matcher,
                                            tiny_optional<int> maxFiles) override
    {
        names.clear();
        if (path.empty() || path == "/")
        {
            scan();
            for (const auto& p : plugins)
                names.push_back(p.code + ".psyn");
        }
        std::vector<std::string_view> out;
        for (const auto& n : names)
            if ((!matcher || matcher(n)) && !(maxFiles.has_value() && int(out.size()) >= *maxFiles))
                out.emplace_back(n);
        return out;
    }

    std::optional<FileHandle> open(const std::string& path, OpenOptions options) override
    {
        const std::string name = !path.empty() && path[0] == '/' ? path.substr(1) : path;
        if (options == OpenOptions::kNone)
            for (const auto& p : plugins)
                if (name == p.code + ".psyn")
                    return new OpenFile{p.psyn, 0};
        return std::nullopt;
    }

    void close(FileHandle file) override { delete static_cast<OpenFile*>(file); }

    bool write(FileHandle, std::span<const uint8_t>) override { return false; }

    int32_t read(FileHandle file, std::span<uint8_t> buf) override
    {
        auto* f = static_cast<OpenFile*>(file);
        const size_t n = std::min(buf.size(), f->data.size() - f->pos);
        std::memcpy(buf.data(), f->data.data() + f->pos, n);
        f->pos += n;
        return int32_t(n);
    }

    bool seek(FileHandle file, int offset) override // relative, as FileSystemAdapter's
    {
        auto* f = static_cast<OpenFile*>(file);
        if (offset < 0 || size_t(offset) > f->data.size() - f->pos)
            return false;
        f->pos += size_t(offset);
        return true;
    }

    void createFolder(const std::string& path) override { card->createFolder(path); }

    const PsynPluginApi* load(const std::string& code, const PsynHostApi* host)
    {
        for (auto& p : plugins)
        {
            if (p.code != code)
                continue;
            std::string why;
            running.erase(code);
            std::unique_ptr<PluginModule> module = std::move(p.loaded);
            PluginHeader header;
            if (!module)
                module = openPlugin(p.file, header, why);
            const PolypiSynth* synth = module ? exportedSynth(*module, why) : nullptr;
            const PsynPluginApi* api = synth != nullptr ? synth->entry(host) : nullptr;
            if (api == nullptr)
            {
                skip(p.file, why.empty() ? "its psyn_plugin_entry() returned nothing" : why, LogLevel::kWarn);
                return nullptr;
            }
            // An engine built with an older SDK has a shorter table: the functions it does not know are null.
            Running& r = running[code];
            r.module = std::move(module);
            r.api = {};
            std::memcpy(&r.api, api, std::min(sizeof(r.api), size_t(synth->pluginApiSize)));
            return &r.api;
        }
        return nullptr;
    }

    void unload(const std::string& code) { running.erase(code); }

  private:
    struct Running
    {
        std::unique_ptr<PluginModule> module;
        PsynPluginApi api;
    };
    struct OpenFile
    {
        std::vector<uint8_t> data; // a copy: a rescan may replace the plugin while it is open
        size_t pos;
    };

    // Reads up to `max` bytes of a file of the card folder; empty if it cannot be read.
    std::vector<uint8_t> readFile(const std::string& name, size_t max)
    {
        std::vector<uint8_t> data;
        auto file = card->open("/" + name, OpenOptions::kNone);
        if (!file)
            return data;
        constexpr size_t kChunk = 64 * 1024;
        while (data.size() < max)
        {
            const size_t at = data.size();
            const size_t want = std::min(kChunk, max - at);
            data.resize(at + want);
            const int32_t n = card->read(*file, std::span<uint8_t>(data.data() + at, want));
            data.resize(at + size_t(std::max(n, 0)));
            if (n < int32_t(want))
                break;
        }
        card->close(*file);
        return data;
    }

    std::unique_ptr<PluginModule> openPlugin(const std::string& name, PluginHeader& header, std::string& why)
    {
        const std::vector<uint8_t> file = readFile(name, PluginHeader::kMaxFileSize);
        if (!parsePluginHeader(file, header, why) || !isPluginUsable(header, PluginKind::kSynth, PSYN_API_VERSION, why) ||
            !isPluginIntact(file, header, why))
            return nullptr;
        return PluginModule::open(std::span(file).subspan(header.payloadOffset), header.text("CODE_NAME"), why);
    }

    void scan()
    {
        std::vector<std::string> files;
        size_t hardwareFiles = 0;
        for (auto n : card->listFiles("", [](const std::string& name)
                                      { return endsWithIgnoreCase(name, ".synth") || endsWithIgnoreCase(name, ".psyn"); },
                                      std::nullopt))
        {
            if (endsWithIgnoreCase(std::string(n), ".synth"))
                files.emplace_back(n);
            else
                ++hardwareFiles;
        }
        std::sort(files.begin(), files.end());
        if (hardwareFiles > 0)
            skip("*.psyn", std::to_string(hardwareFiles) + " file(s) for Polyend hardware (Cortex-M code); PolyPI plays "
                 "engines built for it (*" + pluginFileSuffix(PluginKind::kSynth) + ")", LogLevel::kInfo);

        std::vector<SynthPlugin> found;
        for (const auto& file : files)
        {
            PluginHeader header;
            std::string why;
            const std::vector<uint8_t> start = readFile(file, PluginHeader::kMaxSize);
            if (!parsePluginHeader(start, header, why))
            {
                skip(file, why, LogLevel::kWarn);
                continue;
            }
            if (!isPluginUsable(header, PluginKind::kSynth, PSYN_API_VERSION, why))
            {
                // Files for several platforms side by side are fine: only a remark.
                skip(file, why, header.text("PLATFORM") != pluginPlatform() ? LogLevel::kInfo : LogLevel::kWarn);
                continue;
            }
            SynthPlugin p;
            p.code = header.text("CODE_NAME");
            p.file = file;
            p.checksum = header.checksum;
            if (p.code.empty() || p.code.size() >= sizeof(PsynHeader::code_name))
            {
                skip(file, "damaged (CODE_NAME must have 1 to 7 characters)", LogLevel::kWarn);
                continue;
            }
            const auto same = std::find_if(found.begin(), found.end(), [&](const auto& f) { return sameName(f.code, p.code); });
            if (same != found.end())
            {
                skip(file, p.code + " is already there from " + same->file, LogLevel::kWarn);
                continue;
            }
            // Loaded here, before the firmware lists it: an engine that cannot run is not offered.
            p.loaded = openPlugin(file, header, why);
            if (!p.loaded || exportedSynth(*p.loaded, why) == nullptr)
            {
                skip(file, why, LogLevel::kWarn);
                continue;
            }
            p.size = header.payloadOffset + header.payloadSize;
            p.psyn = psynImage(header, p.size);
            const bool known = std::any_of(plugins.begin(), plugins.end(), [&](const auto& o)
                                           { return o.code == p.code && o.checksum == p.checksum && o.size == p.size; });
            if (known && running.count(p.code) != 0)
                p.loaded.reset(); // the copy in use stays
            if (!known)
                PLOG_I(kTag, "%s (%s) from %s", p.code.c_str(), header.text("DISPLAY_NAME").c_str(), file.c_str());
            found.push_back(std::move(p));
        }
        // By the name a .psyn has on the hardware: PsynLoader gives the dynamic type ids in this order.
        std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.code + ".psyn" < b.code + ".psyn"; });
        plugins = std::move(found);
    }

    void skip(const std::string& file, const std::string& why, LogLevel level)
    {
        if (reported.insert(file + '\n' + why).second) // once, not at every rescan
            logf(level, kTag, "/System/Synths/%s skipped: %s", file.c_str(), why.c_str());
    }

    std::unique_ptr<polysynth::FileSystem> card;
    std::vector<SynthPlugin> plugins;
    std::vector<std::string> names; // behind the views listFiles() returns
    std::map<std::string, Running> running;
    std::set<std::string> reported;
};

SynthPluginsFileSystem* gSynths = nullptr; // owned by the firmware's Synth, which lives as long as the program
} // namespace

std::unique_ptr<polysynth::FileSystem> makeSynthPluginsFileSystem(std::unique_ptr<polysynth::FileSystem> cardFolder)
{
    auto fs = std::make_unique<SynthPluginsFileSystem>(std::move(cardFolder));
    gSynths = fs.get();
    return fs;
}

const PsynPluginApi* loadSynthPlugin(const char* codeName, const PsynHostApi* host)
{
    return gSynths != nullptr && codeName != nullptr ? gSynths->load(codeName, host) : nullptr;
}

void unloadSynthPlugin(const char* codeName)
{
    if (gSynths != nullptr && codeName != nullptr)
        gSynths->unload(codeName);
}

} // namespace polypi
