// PolyPI: puts the code-less .ptfx stubs of the linked-in Sample Editor effects on the card.
// See src/native/NativeEffects.cpp. Synth engines need nothing on the card (src/native/NativeSynths.cpp).
#include "native/NativePlugins.h"

#include "platform/Log.h"
#include "native/NativeEffects.h"
#include "SdPaths.h"

#include <cstring>
#include <vector>

namespace polypi
{
namespace
{
constexpr const char* kTag = "plugins";

bool sameContent(FileSystem& fs, const std::string& path, const std::vector<uint8_t>& data)
{
    if (!fs.exists(path.c_str()) || fs.getFileSize(path.c_str()) != data.size())
        return false;
    auto [ok, fh] = fs.openFile(path.c_str(), FileSystem::kRead);
    if (!ok)
        return false;
    std::vector<uint8_t> cur(data.size());
    int32_t n = fs.readFile(cur.data(), cur.size(), fh);
    fs.closeFile(fh);
    return n == static_cast<int32_t>(data.size()) && cur == data;
}

bool writeWhole(FileSystem& fs, const std::string& path, const std::vector<uint8_t>& data)
{
    if (fs.exists(path.c_str()))
        fs.remove(path.c_str());
    auto [ok, fh] = fs.openFile(path.c_str(), FileSystem::kWriteCreateNew);
    if (!ok)
        return false;
    int32_t n = fs.writeFile(data.data(), data.size(), fh);
    fs.closeFile(fh);
    return n == static_cast<int32_t>(data.size());
}
} // namespace

int installNativeEffectStubs(FileSystem& fs)
{
    if (!fs.isSdCardInserted())
        return 0;
    const std::string dir = SdPaths::effectsDir(&fs);
    if (!SdPaths::ensureDir(&fs, dir))
    {
        PLOG_W(kTag, "cannot create %s: native effects not installed", dir.c_str());
        return 0;
    }
    int written = 0;
    int failed = 0;
    const auto stubs = effects::stubFiles();
    for (const auto& stub : stubs)
    {
        const std::string path = dir + "/" + stub.fileName;
        if (sameContent(fs, path, stub.data))
            continue;
        if (writeWhole(fs, path, stub.data))
            ++written;
        else
            ++failed;
    }
    if (failed > 0)
        PLOG_W(kTag, "%d of %zu effect stubs could not be written to %s", failed, stubs.size(), dir.c_str());
    PLOG_I(kTag, "%zu native Sample Editor effects in %s (%d updated)", stubs.size(), dir.c_str(), written);
    return written;
}

} // namespace polypi
