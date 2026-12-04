#include "config/PortConfig.h"

#include "platform/Log.h"

#include <cerrno>
#include <cstdlib>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

namespace polypi
{

namespace
{
const char* kTag = "config";

bool fileExists(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

const char kNewFileHeader[] =
  "; PolyPI port settings. See polypi.ini.example in the PolyPI sources for every key.\n"
  "; Comments and unknown keys are kept when the port saves this file.\n";
} // namespace

std::string homeDir()
{
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != 0)
        return home;
    if (const passwd* pw = getpwuid(getuid()); pw != nullptr && pw->pw_dir != nullptr)
        return pw->pw_dir;
    return ".";
}

std::string expandUser(const std::string& path)
{
    if (path == "~")
        return homeDir();
    if (path.rfind("~/", 0) == 0)
        return homeDir() + path.substr(1);
    return path;
}

std::string parentDir(const std::string& path)
{
    size_t slash = path.find_last_of('/');
    if (slash == std::string::npos)
        return ".";
    if (slash == 0)
        return "/";
    return path.substr(0, slash);
}

bool makeDirs(const std::string& path)
{
    if (path.empty())
        return false;
    struct stat st;
    if (stat(path.c_str(), &st) == 0)
        return S_ISDIR(st.st_mode);
    std::string parent = parentDir(path);
    if (parent != path && !makeDirs(parent))
        return false;
    return ::mkdir(path.c_str(), 0755) == 0 || errno == EEXIST;
}

std::string stateDir(const PortConfig& config)
{
    return config.getPath("system", "state_dir", "~/.polypi");
}

std::vector<std::string> PortConfig::searchPaths(const std::string& explicitPath)
{
    std::vector<std::string> paths;
    if (!explicitPath.empty())
        paths.push_back(expandUser(explicitPath));
    paths.push_back("/boot/firmware/polypi.ini");
    paths.push_back(userConfigPath());
    paths.push_back("/etc/polypi.ini");
    return paths;
}

std::string PortConfig::userConfigPath()
{
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg != nullptr && *xdg == '/')
        return std::string(xdg) + "/polypi/polypi.ini";
    return homeDir() + "/.config/polypi/polypi.ini";
}

bool PortConfig::load(const std::string& explicitPath)
{
    filePath.clear();
    file.parse({});

    if (!explicitPath.empty() && !fileExists(expandUser(explicitPath)))
    {
        filePath = expandUser(explicitPath);
        PLOG_W(kTag, "%s does not exist; starting with defaults, it will be created on save", filePath.c_str());
        return true;
    }

    for (const std::string& candidate : searchPaths(explicitPath))
    {
        if (!fileExists(candidate))
            continue;
        if (!file.load(candidate))
        {
            PLOG_E(kTag, "cannot read %s", candidate.c_str());
            return false;
        }
        filePath = candidate;
        PLOG_I(kTag, "using %s", filePath.c_str());
        return true;
    }
    PLOG_I(kTag, "no polypi.ini found; using defaults");
    return true;
}

std::string PortConfig::getString(const char* section, const char* key, const std::string& def) const
{
    auto value = file.get(section, key);
    return value ? *value : def;
}

long PortConfig::getInt(const char* section, const char* key, long def) const
{
    auto value = file.get(section, key);
    if (!value || value->empty())
        return def;
    char* end = nullptr;
    long result = std::strtol(value->c_str(), &end, 0);
    if (end == nullptr || *end != 0)
    {
        PLOG_W(kTag, "[%s] %s = %s is not a number; using %ld", section, key, value->c_str(), def);
        return def;
    }
    return result;
}

bool PortConfig::getBool(const char* section, const char* key, bool def) const
{
    auto value = file.get(section, key);
    if (!value || value->empty())
        return def;
    for (const char* yes : { "1", "yes", "true", "on" })
        if (iequals(*value, yes))
            return true;
    for (const char* no : { "0", "no", "false", "off" })
        if (iequals(*value, no))
            return false;
    PLOG_W(kTag, "[%s] %s = %s is not a boolean; using %s", section, key, value->c_str(), def ? "yes" : "no");
    return def;
}

std::string PortConfig::getPath(const char* section, const char* key, const std::string& def) const
{
    return expandUser(getString(section, key, def));
}

bool PortConfig::set(const char* section, const char* key, const std::string& value)
{
    file.set(section, key, value);

    auto trySave = [this](const std::string& path) {
        if (path.empty())
            return false;
        makeDirs(parentDir(path));
        if (!fileExists(path) && file.toString().find(';') != 0)
        {
            IniFile withHeader;
            withHeader.parse(std::string(kNewFileHeader) + file.toString());
            file = withHeader;
        }
        return file.save(path);
    };

    if (trySave(filePath))
        return true;

    std::string fallback = userConfigPath();
    if (fallback != filePath && trySave(fallback))
    {
        if (!filePath.empty())
            PLOG_W(kTag, "cannot write %s; settings moved to %s", filePath.c_str(), fallback.c_str());
        filePath = fallback;
        return true;
    }
    PLOG_E(kTag, "cannot save [%s] %s", section, key);
    return false;
}

} // namespace polypi
