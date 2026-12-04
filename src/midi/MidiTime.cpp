#include "midi/MidiTime.h"

#include <atomic>
#include <chrono>

namespace polypi
{
namespace midi
{
namespace
{
std::atomic<int64_t> lead{ 0 };
std::atomic<bool> align{ true };
thread_local int64_t overrideDue = 0; // 0: none
} // namespace

int64_t nowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void setAudioLeadNs(int64_t leadNs)
{
    lead.store(leadNs < 0 ? 0 : leadNs, std::memory_order_relaxed);
}

int64_t audioLeadNs()
{
    return lead.load(std::memory_order_relaxed);
}

void setAlignToAudio(bool on)
{
    align.store(on, std::memory_order_relaxed);
}

bool alignToAudio()
{
    return align.load(std::memory_order_relaxed);
}

int64_t eventDueNs()
{
    if (overrideDue != 0)
        return overrideDue;
    return nowNs() + (alignToAudio() ? audioLeadNs() : 0);
}

ScopedEventTime::ScopedEventTime(int64_t dueNs) : previous(overrideDue)
{
    overrideDue = dueNs;
}

ScopedEventTime::~ScopedEventTime()
{
    overrideDue = previous;
}

} // namespace midi
} // namespace polypi
