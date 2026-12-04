// polypi.ini: settings of the port itself (not the tracker's own config, which ConfigManager keeps).
//
// Lookup order (first file that exists wins):
//   1. --config <file>
//   2. /boot/firmware/polypi.ini   FAT boot partition: editable from any PC with a card reader
//   3. ~/.config/polypi/polypi.ini
//   4. /etc/polypi.ini
// No file at all is fine: every key has a default. Runtime changes (the port settings menu) go
// through set(), which saves the whole file back keeping comments and unknown keys. See
// packaging/polypi.ini.example for the known keys.
#pragma once

#include "config/IniFile.h"

#include <string>
#include <vector>

namespace polypi
{

class PortConfig
{
  public:
    // Candidate paths in lookup order; explicitPath (may be empty) first.
    static std::vector<std::string> searchPaths(const std::string& explicitPath);
    // Where a new file is created when none was found (or the found one cannot be written).
    static std::string userConfigPath();

    // Finds and loads the file. With an explicit path that does not exist yet, that path becomes the
    // file to save to (the config starts empty). False only if an existing file could not be read.
    bool load(const std::string& explicitPath = {});

    // The file in use; empty if none was found and nothing has been saved yet.
    const std::string& path() const { return filePath; }

    std::string getString(const char* section, const char* key, const std::string& def = {}) const;
    long getInt(const char* section, const char* key, long def) const;
    bool getBool(const char* section, const char* key, bool def) const;
    // Like getString, with a leading "~/" expanded to the home directory.
    std::string getPath(const char* section, const char* key, const std::string& def = {}) const;

    // Changes a key and saves the file at once. If there is no file yet, or it cannot be written
    // (e.g. read-only /etc/polypi.ini), the whole config moves to userConfigPath().
    bool set(const char* section, const char* key, const std::string& value);

    IniFile& ini() { return file; }
    const IniFile& ini() const { return file; }

  private:
    IniFile file;
    std::string filePath;
};

// ---- small host helpers shared by the platform
std::string homeDir();
std::string expandUser(const std::string& path);
// mkdir -p. True if the directory exists afterwards.
bool makeDirs(const std::string& path);
std::string parentDir(const std::string& path);
// The port's private state (firmware config.bin…): [system] state_dir, default ~/.polypi.
std::string stateDir(const PortConfig& config);

} // namespace polypi
