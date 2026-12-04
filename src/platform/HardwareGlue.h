#pragma once

#include <cstdint>

class PlatformImpl;

namespace polypi
{
// The platform the free glue functions (mute, ...) act on.
void setGluePlatform(PlatformImpl* platform);
} // namespace polypi

void disableAudioInterrupt();
void enableAudioInterrupt();
void muteAudioOutByKey();
void unmuteAudioOutByKey();
uint8_t isAudioOutMuted();
