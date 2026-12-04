// PolyPI: Sample Editor effects linked into the binary instead of .ptfx images.
//
// On the hardware, "Load Effect..." picks a .ptfx file from /System/Effects; PtfxLoader::loadPlugin
// copies its Cortex-M code into RAM and calls plugin_init/plugin_set_param/plugin_process_block at
// header offsets. On the Pi every editor-fx-sdk/effects/*.c is compiled in (CMakeLists.txt wraps
// each in effect_wrapper.c.in, which prefixes its four exported symbols), and:
//   * stubFiles() makes a code-less .ptfx per effect (header + string table, as ptfx_builder.py lays it
//     out); the platform writes them to the card's effects folder (src/native/NativePlugins.cpp);
//   * patch 0008 makes loadPlugin read such a file as usual (header + payload into the code buffer, where
//     the UI reads list/text strings from) and then call resolveNativePtfx() below instead of jumping
//     into the buffer. An effect is found by its display name, so an original ARM build of the same
//     effect works too; any other .ptfx fails to load ("Invalid" in the browser), as on a too-small MK66.
#include "NativeEffects.h"

#include "native_effect.h"

#include <algorithm>
#include <cstring>

#define POLYPI_FX(id) extern "C" const PolypiNativeEffect polypi_fx_##id;
#include "native_effects_list.inc"
#undef POLYPI_FX

namespace polypi
{
namespace
{

const PolypiNativeEffect* const kEffects[] = {
#define POLYPI_FX(id) &polypi_fx_##id,
#include "native_effects_list.inc"
#undef POLYPI_FX
};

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

// Mirrors build_ptfx() in editor-fx-sdk/ptfx_builder.py (with the string table at payload offset 0).
std::vector<uint8_t> buildStub(const PolypiNativeEffect& fx)
{
    PtfxHeader h{};
    std::vector<uint8_t> strings;
    h.magic = PTFX_MAGIC;
    h.format_version = 1;
    h.flags = fx.flags;
    copyField(h.display_name, sizeof(h.display_name), fx.name, 31);
    copyField(h.author, sizeof(h.author), fx.author, 15);
    h.num_params = static_cast<uint8_t>(std::min<uint32_t>(fx.paramCount, kMaxParams));
    h.scratch_size = fx.scratchSize;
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

    // A few bytes even without strings: the payload stands in for the code (never empty on a device).
    strings.resize(std::max<size_t>((strings.size() + 3) & ~size_t{3}, 4), 0);
    h.code_size = static_cast<uint32_t>(strings.size());

    std::vector<uint8_t> out(sizeof(h));
    std::memcpy(out.data(), &h, sizeof(h));
    out.insert(out.end(), strings.begin(), strings.end());
    return out;
}

} // namespace

namespace effects
{

std::vector<StubFile> stubFiles()
{
    std::vector<StubFile> out;
    for (const auto* fx : kEffects)
    {
        out.push_back({std::string(fx->id) + ".ptfx", buildStub(*fx)});
    }
    return out;
}

std::vector<std::string> effectNames()
{
    std::vector<std::string> out;
    for (const auto* fx : kEffects)
    {
        out.emplace_back(fx->name);
    }
    return out;
}

} // namespace effects

// Called from PtfxLoader::loadPlugin (patch 0008) after the header and payload are in memory.
bool resolveNativePtfx(const PtfxHeader& header,
                       PtfxInitFunc& outInit,
                       PtfxSetParamFunc& outSetParam,
                       PtfxProcessBlockFunc& outProcessBlock)
{
    char name[sizeof(header.display_name) + 1]{};
    std::memcpy(name, header.display_name, sizeof(header.display_name));
    for (const auto* fx : kEffects)
    {
        if (std::strncmp(fx->name, name, sizeof(header.display_name) - 1) == 0)
        {
            outInit = fx->init;
            outSetParam = fx->setParam;
            outProcessBlock = fx->processBlock;
            return true;
        }
    }
    outInit = nullptr;
    outSetParam = nullptr;
    outProcessBlock = nullptr;
    return false;
}

} // namespace polypi
