// PolyPI log: timestamped lines to stderr and, optionally, to a file. Thread-safe.
// The firmware's own LOG()/LOGF() (core/source/log.h, enabled with ENABLE_LOG) land here too.
#pragma once

#include <cstdarg>
#include <string>

namespace polypi
{

enum class LogLevel
{
    kDebug,
    kInfo,
    kWarn,
    kError
};

// Opens (appends to) a log file in addition to stderr. Empty path: stderr only.
bool logOpenFile(const std::string& path);
void logSetLevel(LogLevel level);
void logClose();

void logf(LogLevel level, const char* tag, const char* format, ...) __attribute__((format(printf, 3, 4)));
void logv(LogLevel level, const char* tag, const char* format, va_list args);

} // namespace polypi

#define PLOG_D(tag, ...) ::polypi::logf(::polypi::LogLevel::kDebug, tag, __VA_ARGS__)
#define PLOG_I(tag, ...) ::polypi::logf(::polypi::LogLevel::kInfo, tag, __VA_ARGS__)
#define PLOG_W(tag, ...) ::polypi::logf(::polypi::LogLevel::kWarn, tag, __VA_ARGS__)
#define PLOG_E(tag, ...) ::polypi::logf(::polypi::LogLevel::kError, tag, __VA_ARGS__)
