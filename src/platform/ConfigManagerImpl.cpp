#include "platform/ConfigManagerImpl.h"

#include "platform/Log.h"
#include "config/PortConfig.h"

#include <fcntl.h>
#include <unistd.h>

namespace
{
const char* kTag = "cfgbin";
}

void ConfigManagerImpl::init(const std::string& path)
{
    filePath = path;
    polypi::makeDirs(polypi::parentDir(filePath));
}

bool ConfigManagerImpl::readData(int address, void* data, int size)
{
    if (address < 0 || size < 0)
        return false;
    int fd = ::open(filePath.c_str(), O_RDONLY);
    if (fd < 0)
        return false;
    ssize_t got = ::pread(fd, data, static_cast<size_t>(size), address);
    ::close(fd);
    if (got != size)
    {
        PLOG_W(kTag, "%s: short read at %d (%zd of %d bytes)", filePath.c_str(), address, got, size);
        return false;
    }
    return true;
}

void ConfigManagerImpl::writeData(int address, void* data, int size)
{
    if (address < 0 || size < 0)
        return;
    int fd = ::open(filePath.c_str(), O_WRONLY | O_CREAT, 0644);
    if (fd < 0)
    {
        PLOG_E(kTag, "cannot open %s for writing", filePath.c_str());
        return;
    }
    ssize_t written = ::pwrite(fd, data, static_cast<size_t>(size), address);
    if (written != size)
        PLOG_E(kTag, "%s: write failed at %d", filePath.c_str(), address);
    ::fsync(fd);
    ::close(fd);
}
