// PolyPI: synth engines linked into the binary instead of .psyn images loaded from the card.
//
// On the hardware, synth/source/synths/PsynLoader scans /System/Synths/*.psyn, copies each image into
// SDRAM, relocates it and calls its Thumb entry point psyn_plugin_entry(). Those images are Cortex-M7
// machine code, so on the Pi only engines with source code can exist: the SDK reference engines
// synth-plugin-sdk/engines/{chip,oxide}.cpp, plus external engine projects named in the CMake variable
// POLYPI_EXTRA_SYNTHS (such as PolyD; their psyn.conf gives the header fields), compiled here with the
// host (CMakeLists.txt renames each one's psyn_plugin_entry to polypi_psyn_entry_<name>).
//
// Everything else in PsynLoader stays as on the device (the PsynHostApi glue, metadata translation, voice
// sleep, sample slots, randomize, eviction). Patch 0007 changes only two things:
//   * core/synth/Synth.cpp hands PsynLoader the virtual "/System/Synths" below instead of the card folder:
//     it lists one stub "<CODE>.psyn" per linked engine (a valid 128-byte PsynHeader with the same fields
//     synth-plugin-sdk/Makefile gives psyn_builder.py, plus a few bytes of dummy payload, no relocations).
//     Only createFolder() reaches the real card folder, so the firmware still sets up /System/Synths on a
//     new card as on the device (PsynLoader's scan/rescan create it);
//   * PsynLoader calls nativePsynEntry(code_name) instead of jumping into the loaded image.
// Factory engines (ACD, DIRT, FAT, PERC, VAP, WTFM) are never listed, so the UI does not offer them;
// projects that use them get the firmware's own handling of an unknown instrument type.
#include "PolySynth/FileSystem.h"
#include "PolySynth/psyn_plugin.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

extern "C" const PsynPluginApi* polypi_psyn_entry_chip(const PsynHostApi* host);
extern "C" const PsynPluginApi* polypi_psyn_entry_oxide(const PsynHostApi* host);
#define POLYPI_EXTRA_SYNTH(code, name, folder, wave, tracker, voices, maxVoices, channels, flags, entry) \
    extern "C" const PsynPluginApi* entry(const PsynHostApi* host);
#include "native_synths_extra.inc"
#undef POLYPI_EXTRA_SYNTH

namespace polypi
{
namespace
{

struct NativeEngine
{
    const char* codeName;
    const char* displayName;
    const char* patchFolder;
    uint16_t typeIdWave;
    uint16_t typeIdPlayTracker; // 0 = dynamic (PsynLoader assigns 100+, in file-name order)
    uint8_t defaultVoices;
    uint8_t maxVoices;
    uint8_t outputChannels;
    uint16_t flags;
    PsynEntryFn entry;
};

// Values as in synth-plugin-sdk/Makefile (the psyn_builder.py arguments of CHIP.psyn and OXIDE.psyn), so
// type ids, and with them projects saved on a Tracker+ that use these engines, match the hardware.
// External engines follow, with the values of their psyn.conf. The stub folder lists them sorted by file
// name, like PsynLoader's scan of the card.
constexpr uint16_t kChipFlags =
  PSYN_FLAG_SUPPORTS_IDLE_SLEEP | PSYN_FLAG_HAS_VOICE_TICK_IDLE | PSYN_FLAG_HAS_RANDOMIZE_PATCH;
constexpr uint16_t kOxideFlags = PSYN_FLAG_HAS_SAMPLE_SLOTS | PSYN_FLAG_SUPPORTS_IDLE_SLEEP |
                                 PSYN_FLAG_HAS_VOICE_TICK_IDLE | PSYN_FLAG_HAS_RANDOMIZE_PATCH;
const NativeEngine kEngines[] = {
    {"CHIP", "Chiptune", "CHIP", 12, 8, 4, 8, 1, kChipFlags, &polypi_psyn_entry_chip},
    {"OXIDE", "Oxide", "OXIDE", 0, 0, 4, 8, 2, kOxideFlags, &polypi_psyn_entry_oxide},
#define POLYPI_EXTRA_SYNTH(code, name, folder, wave, tracker, voices, maxVoices, channels, flags, entry) \
    {code, name, folder, wave, tracker, voices, maxVoices, channels, (flags), &entry},
#include "native_synths_extra.inc"
#undef POLYPI_EXTRA_SYNTH
};

constexpr uint32_t kStubPayloadSize = 8; // PsynLoader wants code_size > 0; the bytes are never executed

std::string stubFileName(const NativeEngine& e)
{
    return std::string(e.codeName) + ".psyn";
}

std::vector<uint8_t> stubImage(const NativeEngine& e)
{
    PsynHeader h{};
    h.magic = PSYN_MAGIC;
    h.api_version = PSYN_API_VERSION;
    h.flags = e.flags;
    h.type_id_wave = e.typeIdWave;
    h.type_id_play_tracker = e.typeIdPlayTracker;
    std::strncpy(h.code_name, e.codeName, sizeof(h.code_name) - 1);
    std::strncpy(h.display_name, e.displayName, sizeof(h.display_name) - 1);
    std::strncpy(h.patch_folder, e.patchFolder, sizeof(h.patch_folder) - 1);
    h.default_voices = e.defaultVoices;
    h.max_voices = e.maxVoices;
    h.output_channels = e.outputChannels;
    h.renders_aux_sends = 0;
    h.code_size = kStubPayloadSize;
    std::vector<uint8_t> image(sizeof(h) + kStubPayloadSize, 0);
    std::memcpy(image.data(), &h, sizeof(h));
    return image;
}

bool equalsIgnoreCase(const std::string& a, const std::string& b)
{
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y)
                      { return std::tolower(static_cast<unsigned char>(x)) ==
                               std::tolower(static_cast<unsigned char>(y)); });
}

// Read-only in-memory folder with the stub images (what PsynLoader sees as /System/Synths).
class NativeSynthsFileSystem final : public polysynth::FileSystem
{
  public:
    explicit NativeSynthsFileSystem(std::unique_ptr<polysynth::FileSystem> cardFolder)
      : cardFolder(std::move(cardFolder))
    {
        for (const auto& e : kEngines)
        {
            files.push_back({stubFileName(e), stubImage(e)});
        }
        std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return a.name < b.name; });
    }

    std::vector<std::string_view> listFiles(const std::string& path,
                                            std::function<bool(const std::string& name)> matcher,
                                            tiny_optional<int> maxFiles) override
    {
        std::vector<std::string_view> out;
        if (!path.empty() && path != "/")
        {
            return out;
        }
        for (const auto& f : files)
        {
            if (maxFiles.has_value() && static_cast<int>(out.size()) >= *maxFiles)
            {
                break;
            }
            if (!matcher || matcher(f.name))
            {
                out.emplace_back(f.name);
            }
        }
        return out;
    }

    std::optional<FileHandle> open(const std::string& path, OpenOptions options) override
    {
        if (options == OpenOptions::kWrite)
        {
            return std::nullopt;
        }
        std::string name = (!path.empty() && path[0] == '/') ? path.substr(1) : path;
        for (auto& f : files)
        {
            if (equalsIgnoreCase(f.name, name))
            {
                auto* h = new OpenFile{&f, 0};
                return static_cast<FileHandle>(h);
            }
        }
        return std::nullopt;
    }

    void close(FileHandle file) override { delete static_cast<OpenFile*>(file); }

    bool write(FileHandle, std::span<const uint8_t>) override { return false; }

    int32_t read(FileHandle file, std::span<uint8_t> buf) override
    {
        auto* h = static_cast<OpenFile*>(file);
        if (h == nullptr)
        {
            return -1;
        }
        const auto& data = h->file->data;
        size_t n = std::min(buf.size(), data.size() - std::min(h->pos, data.size()));
        std::memcpy(buf.data(), data.data() + h->pos, n);
        h->pos += n;
        return static_cast<int32_t>(n);
    }

    bool seek(FileHandle file, int offset) override
    {
        auto* h = static_cast<OpenFile*>(file);
        if (h == nullptr || offset < 0 || static_cast<size_t>(offset) > h->file->data.size())
        {
            return false;
        }
        h->pos = static_cast<size_t>(offset);
        return true;
    }

    void createFolder(const std::string& path) override
    {
        if (cardFolder)
        {
            cardFolder->createFolder(path);
        }
    }

  private:
    struct File
    {
        std::string name;
        std::vector<uint8_t> data;
    };
    struct OpenFile
    {
        const File* file;
        size_t pos;
    };
    std::vector<File> files;
    std::unique_ptr<polysynth::FileSystem> cardFolder;
};

} // namespace

// Code names of all linked-in engines (for tests).
std::vector<std::string> nativeSynthCodeNames()
{
    std::vector<std::string> out;
    for (const auto& e : kEngines)
    {
        out.emplace_back(e.codeName);
    }
    return out;
}

// Called from core/synth/Synth.cpp (patch 0007) in place of the card's /System/Synths adapter.
std::unique_ptr<polysynth::FileSystem> makeNativeSynthsFileSystem(std::unique_ptr<polysynth::FileSystem> cardFolder)
{
    return std::make_unique<NativeSynthsFileSystem>(std::move(cardFolder));
}

// Called from PsynLoader::ensurePluginLoaded (patch 0007) in place of the image's Thumb entry point.
PsynEntryFn nativePsynEntry(const char* codeName)
{
    if (codeName == nullptr)
    {
        return nullptr;
    }
    for (const auto& e : kEngines)
    {
        if (std::strcmp(e.codeName, codeName) == 0)
        {
            return e.entry;
        }
    }
    return nullptr;
}

} // namespace polypi
