// A PolyPI plugin file: a synth engine (<CODE>.<platform>.synth) or a Sample Editor effect
// (<name>.<platform>.effect) for one platform, made by sdk/build_plugin.sh.
//
//   PolyPI plugin 1          text lines: this first line, then "KEY = value"
//   KIND = synth             synth | effect
//   PLATFORM = armhf         armhf | arm64 | x86_64 | i686 | macos
//   API = 1                  the interface version of the SDK headers it was built with
//   CODE_NAME = CHIP ...     what the kind needs (psyn.conf keys, PTFX_* comments)
//   SIZE = 141320            bytes of the module after the header
//   CKSUM = 1930511436       POSIX cksum of the file without this line
//                            an empty line, then the module: an ELF shared object or a Mach-O bundle
//
// The header tells everything the program wants to know without running the code, and the checksum keeps
// a damaged file (a card pulled out while copying) away from the system's loader, which would crash on it.
// No firmware and no SDL here.
#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace polypi
{

enum class PluginKind
{
    kSynth,
    kEffect
};

struct PluginHeader
{
    static constexpr size_t kMaxSize = 4096;               // the text part, with the empty line
    static constexpr size_t kMaxFileSize = 32u << 20;      // anything larger is not a plugin
    std::map<std::string, std::string> fields;             // KEY -> value, as in the file
    size_t payloadOffset = 0;                              // where the module starts
    size_t payloadSize = 0;                                // SIZE
    uint32_t checksum = 0;                                 // CKSUM
    size_t checksumLineBegin = 0, checksumLineEnd = 0;     // the CKSUM line, left out of the sum

    std::string text(const char* key, const char* fallback = "") const;
    int number(const char* key, int fallback) const;
};

// What this program was built for (PLATFORM), and the end of the file names made for it
// (".armhf.synth", ".armhf.effect").
const char* pluginPlatform();
std::string pluginFileSuffix(PluginKind kind);

// Reads the text part from the first bytes of a file (kMaxSize of them, or the whole file).
// False with the reason in `why` when this is not a plugin file or its header is damaged.
bool parsePluginHeader(std::span<const uint8_t> data, PluginHeader& out, std::string& why);

// Is it a plugin of this kind for this platform and interface version?
bool isPluginUsable(const PluginHeader& header, PluginKind kind, int api, std::string& why);

// The checksum of a whole file, as CKSUM should have it.
uint32_t pluginChecksum(std::span<const uint8_t> file, const PluginHeader& header);

// The whole file against SIZE and CKSUM.
bool isPluginIntact(std::span<const uint8_t> file, const PluginHeader& header, std::string& why);

} // namespace polypi
