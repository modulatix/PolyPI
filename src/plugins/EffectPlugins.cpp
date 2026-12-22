// On the hardware "Load Effect..." picks a .ptfx from /System/Effects, and PtfxLoader copies its Cortex-M code into
// RAM and calls plugin_init/plugin_set_param/plugin_process_block at offsets from the header. Here an effect is a
// module of this platform in a plugin file (<name>.<platform>.effect, PluginFile.h) in the same folder, built from
// the same source by sdk/build_plugin.sh. The parameter UI, the presets and the processing are the firmware's.
#include "plugins/EffectPlugins.h"

#include "platform/Log.h"
#include "plugins/PluginFile.h"
#include "plugins/PluginModule.h"

#include "polypi_plugin.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace polypi
{
namespace
{
const char* kTag = "effects";

// The interface of effects: API in the plugin files. As with the synths (SynthPlugins.cpp), a newer SDK may add
// functions at the end of the host's table; any other change needs a number of its own.
constexpr int kApi = 1;
constexpr size_t kPointer = sizeof(void*);
static_assert(offsetof(PtfxHostApi, sinf) == kPointer && offsetof(PtfxHostApi, get_text_param) == 21 * kPointer);
static_assert(sizeof(PluginParam) == (kPointer == 8 ? 40 : 28));
static_assert(sizeof(PolypiEffect) == 8 + 4 * kPointer);

constexpr uint16_t kHeaderSize = 472;
constexpr int kMaxParams = 12;
constexpr size_t kMaxListOptions = 16;
constexpr size_t kMaxListOptionLen = 10;
constexpr size_t kMaxTextLen = 64;

void copyField(char* dst, size_t dstSize, const char* src, size_t maxChars)
{
    std::memset(dst, 0, dstSize);
    if (src != nullptr)
    {
        std::strncpy(dst, src, std::min(maxChars, dstSize - 1));
    }
}

std::string trim(const std::string& s)
{
    size_t b = s.find_first_not_of(" \t");
    if (b == std::string::npos)
    {
        return {};
    }
    size_t e = s.find_last_not_of(" \t");
    return s.substr(b, e - b + 1);
}

void putU16(char* unit, uint16_t offset, uint8_t count)
{
    unit[0] = static_cast<char>(offset & 0xFF);
    unit[1] = static_cast<char>(offset >> 8);
    unit[2] = static_cast<char>(count);
}

// The header and the parameter texts as build_ptfx() in editor-fx-sdk/ptfx_builder.py lays them out, with the texts
// at the start of what would be the code.
void describe(const PluginHeader& file, const PolypiEffect& fx, PtfxHeader& h, std::vector<uint8_t>& strings)
{
    h = {};
    strings.clear();
    h.magic = PTFX_MAGIC;
    h.format_version = 1;
    h.flags = uint16_t(file.number("FLAGS", 0));
    copyField(h.display_name, sizeof(h.display_name), file.text("NAME").c_str(), 31);
    copyField(h.author, sizeof(h.author), file.text("AUTHOR").c_str(), 15);
    h.num_params = static_cast<uint8_t>(std::min<uint32_t>(fx.paramCount, kMaxParams));
    h.scratch_size = uint32_t(file.number("SCRATCH", 0));
    h.code_offset = kHeaderSize;

    for (int i = 0; i < h.num_params; ++i)
    {
        const PluginParam& p = fx.params[i];
        PtfxParamDef& d = h.params[i];
        copyField(d.label, sizeof(d.label), p.label, 7);
        d.display_type = static_cast<uint8_t>(p.type);
        d.min_val = p.min;
        d.max_val = p.max;
        d.default_val = p.default_val;
        d.step = p.step;
        if (p.type == PARAM_LIST)
        {
            std::vector<std::string> opts;
            std::string all = p.unit != nullptr ? p.unit : "";
            size_t pos = 0;
            while (pos <= all.size() && opts.size() < kMaxListOptions)
            {
                size_t bar = all.find('|', pos);
                std::string o = trim(all.substr(pos, bar == std::string::npos ? std::string::npos : bar - pos));
                if (!o.empty())
                {
                    opts.push_back(o.substr(0, kMaxListOptionLen));
                }
                if (bar == std::string::npos)
                {
                    break;
                }
                pos = bar + 1;
            }
            if (opts.empty())
            {
                opts.emplace_back("Default");
            }
            int def = static_cast<int>(p.default_val + (p.default_val >= 0 ? 0.5f : -0.5f));
            def = std::max(0, std::min(def, static_cast<int>(opts.size()) - 1));
            d.min_val = 0.0f;
            d.max_val = static_cast<float>(opts.size() - 1);
            d.default_val = static_cast<float>(def);
            d.step = 1.0f;
            putU16(d.unit, static_cast<uint16_t>(strings.size()), static_cast<uint8_t>(opts.size()));
            for (const auto& o : opts)
            {
                strings.insert(strings.end(), o.begin(), o.end());
                strings.push_back(0);
            }
        }
        else if (p.type == PARAM_TEXT)
        {
            std::string def = p.unit != nullptr ? p.unit : "";
            def = def.substr(0, kMaxTextLen);
            d.min_val = 0.0f;
            d.max_val = 1.0f;
            d.default_val = 0.0f;
            d.step = 0.0f;
            putU16(d.unit, static_cast<uint16_t>(strings.size()), static_cast<uint8_t>(kMaxTextLen));
            strings.insert(strings.end(), def.begin(), def.end());
            strings.push_back(0);
        }
        else
        {
            copyField(d.unit, sizeof(d.unit), p.unit, 5);
        }
    }

    strings.resize((strings.size() + 3) & ~size_t{3}, 0);
    h.code_size = static_cast<uint32_t>(strings.size());
}

std::vector<uint8_t> readFile(FileSystem& card, const char* path, size_t max)
{
    std::vector<uint8_t> data;
    auto [ok, file] = card.openFile(path, FileSystem::kRead);
    if (!ok)
        return data;
    data.resize(std::min(card.getFileSize(file), max));
    data.resize(size_t(std::max<int32_t>(card.readFile(data.data(), data.size(), file), 0)));
    card.closeFile(file);
    return data;
}

std::unique_ptr<PluginModule> openEffect(FileSystem& card, const char* path, PtfxHeader& header,
                                         std::vector<uint8_t>& strings, const PolypiEffect*& effect)
{
    const std::vector<uint8_t> file = readFile(card, path, PluginHeader::kMaxFileSize);
    PluginHeader h;
    std::string why;
    std::unique_ptr<PluginModule> module;
    if (parsePluginHeader(file, h, why) && isPluginUsable(h, PluginKind::kEffect, kApi, why) && isPluginIntact(file, h, why))
        module = PluginModule::open(std::span(file).subspan(h.payloadOffset), h.text("NAME"), why);
    if (module)
    {
        effect = static_cast<const PolypiEffect*>(module->symbol("polypi_effect"));
        if (effect == nullptr)
            why = "it is not an effect module (no polypi_effect in it)";
        else if (effect->hostApiSize > sizeof(PtfxHostApi))
            why = "built with a newer SDK than this PolyPI has: update PolyPI";
        else
        {
            describe(h, *effect, header, strings);
            return module;
        }
    }
    PLOG_W(kTag, "%s cannot be used: %s", path, why.c_str());
    return nullptr;
}

std::unique_ptr<PluginModule> gLoaded; // the effect behind "Load Effect..." in the list
} // namespace

const char* effectFileFilter()
{
    static const std::string filter = pluginFileSuffix(PluginKind::kEffect);
    return filter.c_str();
}

bool readEffectHeader(FileSystem& card, const char* path, PtfxHeader& out)
{
    // The browser asks again whenever it draws a line: remembered while the start of the file, which has the
    // checksum of the rest, stays the same.
    struct Known
    {
        std::vector<uint8_t> start;
        bool usable;
        PtfxHeader header;
    };
    static std::map<std::string, Known> known;
    std::vector<uint8_t> start = readFile(card, path, PluginHeader::kMaxSize);
    Known& k = known[path];
    if (k.start.empty() || k.start != start)
    {
        std::vector<uint8_t> strings;
        const PolypiEffect* effect = nullptr;
        k.usable = openEffect(card, path, k.header, strings, effect) != nullptr;
        k.start = std::move(start);
    }
    if (k.usable)
        out = k.header;
    return k.usable;
}

bool loadEffect(FileSystem& card, const char* path, uint8_t* codeBuffer, uint32_t codeBufferSize, PtfxHeader& outHeader,
                PtfxInitFunc& outInit, PtfxSetParamFunc& outSetParam, PtfxProcessBlockFunc& outProcessBlock)
{
    PtfxHeader header;
    std::vector<uint8_t> strings;
    const PolypiEffect* effect = nullptr;
    std::unique_ptr<PluginModule> module = openEffect(card, path, header, strings, effect);
    if (!module || strings.size() > codeBufferSize)
        return false;
    std::memcpy(codeBuffer, strings.data(), strings.size());
    outHeader = header;
    outInit = effect->init;
    outSetParam = effect->setParam;
    outProcessBlock = effect->processBlock;
    gLoaded = std::move(module);
    return true;
}

} // namespace polypi
