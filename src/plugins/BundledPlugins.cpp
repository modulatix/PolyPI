#include "plugins/BundledPlugins.h"

#include "platform/Log.h"
#include "plugins/PluginFile.h"
#include "SdPaths.h"

#include <algorithm>
#include <climits>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <unistd.h>
#include <vector>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace polypi
{
namespace
{
namespace fs = std::filesystem;
constexpr const char* kTag = "plugins";

fs::path programFile()
{
#if defined(__APPLE__)
    char path[PATH_MAX];
    uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size) != 0)
        return {};
#else
    const char* path = "/proc/self/exe";
#endif
    std::error_code ec;
    return fs::canonical(path, ec);
}

std::vector<uint8_t> readCardFile(FileSystem& card, const std::string& path, size_t max)
{
    std::vector<uint8_t> data;
    auto [ok, file] = card.openFile(path.c_str(), FileSystem::kRead);
    if (!ok)
        return data;
    data.resize(max);
    data.resize(size_t(std::max<int32_t>(card.readFile(data.data(), max, file), 0)));
    card.closeFile(file);
    return data;
}

bool writeCardFile(FileSystem& card, const std::string& path, const std::vector<uint8_t>& data)
{
    if (card.exists(path.c_str()) && !card.remove(path.c_str()))
        return false;
    auto [ok, file] = card.openFile(path.c_str(), FileSystem::kWriteCreateNew);
    if (!ok)
        return false;
    const int32_t n = card.writeFile(data.data(), data.size(), file);
    card.closeFile(file);
    return n == int32_t(data.size());
}

// Is the file on the card to be replaced by ours?
bool wantsOurs(FileSystem& card, const std::string& path, const std::vector<uint8_t>& ours)
{
    if (!card.exists(path.c_str()))
        return true;
    const std::vector<uint8_t> theirs = readCardFile(card, path, ours.size() + 1);
    if (theirs == ours)
        return false;
    PluginHeader header;
    std::string why;
    if (!parsePluginHeader(theirs, header, why) || header.number("BUNDLED", 0) != 0)
        return true;
    PLOG_I(kTag, "%s is not the one PolyPI comes with: left as it is", path.c_str());
    return false;
}
} // namespace

std::string bundledPluginsDir()
{
    const fs::path dir = programFile().parent_path();
    if (dir.empty())
        return {};
    for (const char* rel : {"plugins", "../Resources/plugins", "../plugins"})
    {
        std::error_code ec;
        const fs::path p = (dir / rel).lexically_normal();
        if (fs::is_directory(p, ec))
            return p.string();
    }
    return {};
}

int installBundledPlugins(FileSystem& card, const std::string& from)
{
    if (from.empty() || !card.isSdCardInserted())
        return 0;
    int written = 0, total = 0;
    std::error_code ec;
    for (fs::directory_iterator it(from, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    {
        const fs::path source = it->path();
        const std::string name = source.filename().string();
        const std::string suffix = pluginFileSuffix(PluginKind::kSynth);
        if (name.size() <= suffix.size() || name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0)
            continue;
        std::ifstream in(source, std::ios::binary);
        const std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        PluginHeader header;
        std::string why;
        if (!parsePluginHeader(data, header, why) || !isPluginIntact(data, header, why))
        {
            PLOG_E(kTag, "%s: %s", source.c_str(), why.c_str());
            continue;
        }
        ++total;
        const std::string dir = SdPaths::synthsDir(&card);
        const std::string path = dir + "/" + name;
        if (!SdPaths::ensureDir(&card, dir))
        {
            PLOG_E(kTag, "cannot create %s on the card", dir.c_str());
            return written;
        }
        if (!wantsOurs(card, path, data))
            continue;
        if (writeCardFile(card, path, data))
            ++written;
        else
            PLOG_E(kTag, "cannot write %s to the card", path.c_str());
    }
    PLOG_I(kTag, "%d plugin file(s) from %s, %d copied to the card", total, from.c_str(), written);
    return written;
}

} // namespace polypi
