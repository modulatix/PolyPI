#include "plugins/PluginFile.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>

namespace polypi
{
namespace
{
constexpr const char* kFirstLine = "PolyPI plugin 1";

std::string trimmed(const std::string& s)
{
    const size_t b = s.find_first_not_of(" \t\r");
    return b == std::string::npos ? std::string() : s.substr(b, s.find_last_not_of(" \t\r") - b + 1);
}

// The checksum of the POSIX cksum command.
class Cksum
{
  public:
    Cksum()
    {
        for (uint32_t i = 0; i < 256; ++i)
        {
            uint32_t c = i << 24;
            for (int bit = 0; bit < 8; ++bit)
                c = (c << 1) ^ ((c & 0x80000000u) ? 0x04C11DB7u : 0u);
            table[i] = c;
        }
    }
    void add(std::span<const uint8_t> data)
    {
        for (uint8_t b : data)
            step(b);
        length += data.size();
    }
    uint32_t value()
    {
        for (uint64_t n = length; n != 0; n >>= 8)
            step(uint8_t(n));
        return ~crc;
    }

  private:
    void step(uint8_t b) { crc = (crc << 8) ^ table[(crc >> 24) ^ b]; }
    std::array<uint32_t, 256> table{};
    uint32_t crc = 0;
    uint64_t length = 0;
};

bool toUnsigned(const std::string& s, uint64_t max, uint64_t& out)
{
    if (s.empty() || s.size() > 19 || s.find_first_not_of("0123456789") != std::string::npos)
        return false;
    out = std::strtoull(s.c_str(), nullptr, 10);
    return out <= max;
}
} // namespace

std::string PluginHeader::text(const char* key, const char* fallback) const
{
    const auto it = fields.find(key);
    return it == fields.end() ? fallback : it->second;
}

int PluginHeader::number(const char* key, int fallback) const
{
    const auto it = fields.find(key);
    uint64_t v = 0;
    return it != fields.end() && toUnsigned(it->second, 0x7FFFFFFF, v) ? int(v) : fallback;
}

const char* pluginPlatform()
{
#if defined(__APPLE__)
    return "macos"; // one file for arm64 and x86_64
#elif defined(__aarch64__)
    return "arm64";
#elif defined(__arm__)
    return "armhf";
#elif defined(__x86_64__)
    return "x86_64";
#elif defined(__i386__)
    return "i686";
#else
#error "PolyPI plugins: name this platform here and in sdk/build_plugin.sh"
#endif
}

std::string pluginFileSuffix(PluginKind kind)
{
    return std::string(".") + pluginPlatform() + (kind == PluginKind::kSynth ? ".synth" : ".effect");
}

bool parsePluginHeader(std::span<const uint8_t> data, PluginHeader& out, std::string& why)
{
    out = {};
    const size_t firstLen = std::strlen(kFirstLine);
    if (data.size() <= firstLen || std::memcmp(data.data(), kFirstLine, firstLen) != 0 || data[firstLen] != '\n')
    {
        why = "not a PolyPI plugin file";
        return false;
    }
    const size_t limit = std::min(data.size(), PluginHeader::kMaxSize);
    for (size_t pos = firstLen + 1;;)
    {
        size_t end = pos;
        while (end < limit && data[end] != '\n' && data[end] != 0)
            ++end;
        if (end >= limit || data[end] == 0)
        {
            why = "damaged (its header has no end)";
            return false;
        }
        if (end == pos)
        {
            out.payloadOffset = end + 1;
            break;
        }
        const std::string line(reinterpret_cast<const char*>(data.data()) + pos, end - pos);
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
        {
            why = "damaged (a header line without \"=\")";
            return false;
        }
        const std::string key = trimmed(line.substr(0, eq));
        out.fields[key] = trimmed(line.substr(eq + 1));
        if (key == "CKSUM")
        {
            out.checksumLineBegin = pos;
            out.checksumLineEnd = end + 1;
        }
        pos = end + 1;
    }
    uint64_t size = 0, sum = 0;
    if (!toUnsigned(out.text("SIZE"), PluginHeader::kMaxFileSize, size) || size == 0 ||
        !toUnsigned(out.text("CKSUM"), 0xFFFFFFFFu, sum))
    {
        why = "damaged (no SIZE or CKSUM in its header)";
        return false;
    }
    out.payloadSize = size_t(size);
    out.checksum = uint32_t(sum);
    return true;
}

bool isPluginUsable(const PluginHeader& header, PluginKind kind, int api, std::string& why)
{
    const char* wanted = kind == PluginKind::kSynth ? "synth" : "effect";
    if (header.text("KIND") != wanted)
    {
        why = "KIND is \"" + header.text("KIND") + "\", not \"" + wanted + "\"";
        return false;
    }
    if (header.text("PLATFORM") != pluginPlatform())
    {
        why = "built for " + header.text("PLATFORM", "an unknown platform") + ", this PolyPI needs " + pluginPlatform();
        return false;
    }
    if (header.number("API", -1) != api)
    {
        why = "built for plugin interface " + header.text("API", "?") + ", this PolyPI has " + std::to_string(api) +
              ": rebuild it with this version's SDK";
        return false;
    }
    return true;
}

uint32_t pluginChecksum(std::span<const uint8_t> file, const PluginHeader& header)
{
    Cksum sum;
    sum.add(file.first(header.checksumLineBegin));
    sum.add(file.subspan(header.checksumLineEnd));
    return sum.value();
}

bool isPluginIntact(std::span<const uint8_t> file, const PluginHeader& header, std::string& why)
{
    if (file.size() != header.payloadOffset + header.payloadSize)
    {
        why = "damaged (" + std::to_string(file.size()) + " bytes instead of " +
              std::to_string(header.payloadOffset + header.payloadSize) + ")";
        return false;
    }
    if (pluginChecksum(file, header) != header.checksum)
    {
        why = "damaged (wrong checksum)";
        return false;
    }
    return true;
}

} // namespace polypi
