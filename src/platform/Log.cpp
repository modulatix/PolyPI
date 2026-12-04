#include "platform/Log.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace polypi
{

namespace
{
std::mutex& logMutex()
{
    static std::mutex m;
    return m;
}
FILE* logFile = nullptr;
LogLevel minLevel = LogLevel::kInfo;
const auto startTime = std::chrono::steady_clock::now();

const char* levelName(LogLevel level)
{
    switch (level)
    {
    case LogLevel::kDebug: return "D";
    case LogLevel::kInfo: return "I";
    case LogLevel::kWarn: return "W";
    case LogLevel::kError: return "E";
    }
    return "?";
}
} // namespace

bool logOpenFile(const std::string& path)
{
    std::lock_guard<std::mutex> lock(logMutex());
    if (logFile != nullptr)
    {
        std::fclose(logFile);
        logFile = nullptr;
    }
    if (path.empty())
        return true;
    logFile = std::fopen(path.c_str(), "a");
    return logFile != nullptr;
}

void logSetLevel(LogLevel level)
{
    minLevel = level;
}

void logClose()
{
    logOpenFile({});
}

void logv(LogLevel level, const char* tag, const char* format, va_list args)
{
    if (level < minLevel)
        return;

    char message[1024];
    vsnprintf(message, sizeof(message), format, args);
    // The firmware's messages often carry their own trailing newline.
    size_t len = std::strlen(message);
    while (len > 0 && (message[len - 1] == '\n' || message[len - 1] == '\r'))
        message[--len] = 0;

    double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - startTime).count();

    std::lock_guard<std::mutex> lock(logMutex());
    std::fprintf(stderr, "[%9.3f] %s %-8s %s\n", t, levelName(level), tag, message);
    if (logFile != nullptr)
    {
        std::fprintf(logFile, "[%9.3f] %s %-8s %s\n", t, levelName(level), tag, message);
        std::fflush(logFile);
    }
}

void logf(LogLevel level, const char* tag, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    logv(level, tag, format, args);
    va_end(args);
}

} // namespace polypi
