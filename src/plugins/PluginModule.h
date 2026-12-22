// The code of a plugin file (PluginFile.h) loaded into the program: dlopen() of a module that is in memory.
//
// It is never opened from the card itself: a card is often FAT, may be mounted noexec, and replacing the file
// of a loaded library would pull the running code from under the program. Linux: an anonymous memory file
// (memfd), nothing touches the disk. macOS has none: a copy in ~/Library/Caches/PolyPI/plugins, kept because the
// system examines every new library for a tenth of a second or more when it is loaded for the first time.
// After the last PluginModule of a file is gone the next one starts with fresh static data, as a .psyn does.
#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace polypi
{

class PluginModule
{
  public:
    // `name` is only for people (and the copy's file name). nullptr with the reason in `why`, in the system
    // loader's words: a missing library, a newer glibc...
    static std::unique_ptr<PluginModule> open(std::span<const uint8_t> module, const std::string& name,
                                              std::string& why);
    ~PluginModule(); // unloads the code: nothing of the plugin may be in use
    PluginModule(const PluginModule&) = delete;
    PluginModule& operator=(const PluginModule&) = delete;

    void* symbol(const char* name) const; // nullptr if the module does not export it

  private:
    PluginModule(void* handle, int fd) : handle(handle), fd(fd) {}
    void* handle;
    int fd; // Linux: stays open while loaded, see PluginModule.cpp; -1 on macOS
};

} // namespace polypi
