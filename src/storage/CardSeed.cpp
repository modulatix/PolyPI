#include "storage/CardSeed.h"

#include "platform/Log.h"

#include <filesystem>
#include <system_error>

namespace polypi
{
namespace fs = std::filesystem;

namespace
{
const char* kTag = "card";

bool skipped(const fs::path& p)
{
    const std::string name = p.filename().string();
    return name == ".gitkeep" || name == ".DS_Store" || name.rfind("._", 0) == 0;
}
} // namespace

int seedCard(const std::string& from, const std::string& card)
{
    std::error_code ec;
    if (!fs::is_directory(from, ec))
        return 0;
    int written = 0;
    fs::recursive_directory_iterator it(from, fs::directory_options::skip_permission_denied, ec);
    if (ec)
    {
        PLOG_E(kTag, "cannot read %s: %s", from.c_str(), ec.message().c_str());
        return -1;
    }
    for (; it != fs::recursive_directory_iterator(); it.increment(ec))
    {
        if (ec)
        {
            PLOG_E(kTag, "reading %s: %s", from.c_str(), ec.message().c_str());
            return -1;
        }
        const fs::path src = it->path();
        if (skipped(src) || !it->is_regular_file(ec))
            continue;
        const fs::path dst = fs::path(card) / fs::relative(src, from, ec);
        if (ec)
            return -1;
        std::error_code e1, e2;
        const bool same = fs::exists(dst, e1) && fs::file_size(dst, e1) == fs::file_size(src, e2) &&
                          fs::last_write_time(dst, e1) == fs::last_write_time(src, e2) && !e1 && !e2;
        if (same)
            continue;
        fs::create_directories(dst.parent_path(), ec);
        if (ec || !fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec))
        {
            PLOG_E(kTag, "cannot write %s: %s", dst.string().c_str(), ec.message().c_str());
            return -1;
        }
        fs::last_write_time(dst, fs::last_write_time(src, e2), e1); // like rsync -t: next start skips it
        ++written;
    }
    if (written > 0)
        PLOG_I(kTag, "%d stock card file(s) copied to %s", written, card.c_str());
    return written;
}

std::string stockCardDir(const std::string& programDir)
{
    if (programDir.empty())
        return {};
    const fs::path base(programDir);
    for (const char* rel : {"sd-card", "../../share/polypi/sd-card", "../share/polypi/sd-card"})
    {
        std::error_code ec;
        const fs::path dir = (base / rel).lexically_normal();
        if (fs::is_directory(dir, ec))
            return dir.string();
    }
    return {};
}
} // namespace polypi
