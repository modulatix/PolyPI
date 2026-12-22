#include "plugins/PluginModule.h"

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <unistd.h>
#include <vector>
#if defined(__linux__)
#include <sys/mman.h>
#ifndef MFD_EXEC
#define MFD_EXEC 0x0010U // Linux 6.3
#endif
#endif

namespace polypi
{
namespace
{
namespace fs = std::filesystem;

#if defined(__linux__)
bool writeAll(int fd, std::span<const uint8_t> data)
{
    while (!data.empty())
    {
        const ssize_t n = ::write(fd, data.data(), data.size());
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        data = data.subspan(size_t(n));
    }
    return true;
}

// A path of the module in memory; fd must stay open until it is unloaded: the dynamic loader takes a path it has
// seen for the library it has loaded from it, and a number that is in use is not given to another file.
std::string materialize(std::span<const uint8_t> module, const std::string& name, int& fd, std::string& why)
{
    // MFD_EXEC says that the file is meant to be executable; kernels before 6.3 do not know the flag.
    fd = ::memfd_create(name.c_str(), MFD_CLOEXEC | MFD_EXEC);
    if (fd < 0 && errno == EINVAL)
        fd = ::memfd_create(name.c_str(), MFD_CLOEXEC);
    if (fd < 0 || !writeAll(fd, module))
    {
        why = std::string("no memory file: ") + std::strerror(errno);
        return {};
    }
    return "/proc/self/fd/" + std::to_string(fd);
}
#else
bool sameContent(const fs::path& path, std::span<const uint8_t> data)
{
    std::ifstream in(path, std::ios::binary);
    const std::vector<char> have((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return have.size() == data.size() && std::memcmp(have.data(), data.data(), data.size()) == 0;
}

// The module's copy in the cache folder, "<name>-<hash of the content>.dylib"; copies of other builds go.
std::string materialize(std::span<const uint8_t> module, const std::string& name, int&, std::string& why)
{
    const char* home = std::getenv("HOME");
    std::error_code ec;
    const fs::path dir = home != nullptr && home[0] != 0 ? fs::path(home) / "Library/Caches/PolyPI/plugins"
                                                         : fs::temp_directory_path(ec) / "PolyPI-plugins";
    fs::create_directories(dir, ec);
    uint64_t hash = 14695981039346656037u; // FNV-1a
    for (uint8_t b : module)
        hash = (hash ^ b) * 1099511628211u;
    char id[32];
    std::snprintf(id, sizeof(id), "-%016llx.dylib", static_cast<unsigned long long>(hash));
    const fs::path path = dir / (name + id);
    if (sameContent(path, module))
        return path.string();
    // Under another name first: a second PolyPI may be doing the same.
    const fs::path temporary = dir / (name + id + "." + std::to_string(::getpid()));
    std::ofstream out(temporary, std::ios::binary);
    out.write(reinterpret_cast<const char*>(module.data()), std::streamsize(module.size()));
    out.close();
    if (out)
        fs::rename(temporary, path, ec);
    if (!out || ec)
    {
        why = "cannot write " + path.string();
        fs::remove(temporary, ec);
        return {};
    }
    for (fs::directory_iterator it(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    {
        const std::string other = it->path().filename().string();
        std::error_code ignored;
        if (other.size() == name.size() + std::strlen(id) && other.compare(0, name.size() + 1, name + "-") == 0 &&
            it->path() != path)
            fs::remove(it->path(), ignored); // a loaded one lives on without its name
    }
    return path.string();
}
#endif

// What dlerror() says without the path of our copy: "<path>: undefined symbol: x" (glibc),
// "dlopen(<path>, 0x0006): tried: '<path>' (not a mach-o file), '/System/...' (no such file)..." (macOS).
std::string loaderReason(const std::string& path)
{
    const char* e = ::dlerror();
    std::string text = e != nullptr ? e : "the system does not load it";
    if (const size_t at = text.find("'" + path + "' ("); at != std::string::npos)
    {
        text = text.substr(at + path.size() + 4);
        return text.substr(0, text.find("), '"));
    }
    if (text.compare(0, path.size() + 2, path + ": ") == 0)
        text = text.substr(path.size() + 2);
    return text;
}
} // namespace

std::unique_ptr<PluginModule> PluginModule::open(std::span<const uint8_t> module, const std::string& name,
                                                 std::string& why)
{
    std::string fileName = name;
    for (char& c : fileName)
        if (std::isalnum(static_cast<unsigned char>(c)) == 0)
            c = '_';
    int fd = -1;
    const std::string path = materialize(module, fileName, fd, why);
    void* handle = path.empty() ? nullptr : ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle != nullptr)
        return std::unique_ptr<PluginModule>(new PluginModule(handle, fd));
    if (!path.empty())
        why = loaderReason(path);
    if (fd >= 0)
        ::close(fd);
    return nullptr;
}

PluginModule::~PluginModule()
{
    ::dlclose(handle);
    if (fd >= 0)
        ::close(fd);
}

void* PluginModule::symbol(const char* name) const
{
    return ::dlsym(handle, name);
}

} // namespace polypi
