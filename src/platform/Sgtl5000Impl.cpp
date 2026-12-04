#include "platform/Sgtl5000Impl.h"

#include <algorithm>
#include <cmath>

float Sgtl5000Impl::volumeToGain(float v)
{
    if (!(v > 0.0f))
        return 0.0f; // the device mutes the headphone amp at 0
    // mapClamped<float>(volume, 0.01, 1.0, kMinHeadphonesAnalogVolume 0x7F, kMax 0x00), cast to uint8_t
    const float clamped = std::clamp(v, 0.01f, 1.0f);
    const float mapped = 127.0f + (clamped - 0.01f) * (0.0f - 127.0f) / (1.0f - 0.01f);
    const int reg = static_cast<uint8_t>(mapped);
    if (reg == 0x18)
        return 1.0f; // exact unity at the default volume: output stays bit-identical
    return std::pow(10.0f, (12.0f - 0.5f * reg) / 20.0f);
}

void Sgtl5000Impl::setMasterVolume(float v)
{
    volume.store(v, std::memory_order_relaxed);
    gain.store(volumeToGain(v), std::memory_order_relaxed);
}

void Sgtl5000Impl::setLineInLevel(int level)
{
    // CHIP_ANA_ADC_CTRL: 0..15 = 0..22.5 dB in 1.5 dB steps
    const int n = std::clamp(level, 0, 15);
    lineInGain.store(n == 0 ? 1.0f : std::pow(10.0f, 1.5f * n / 20.0f), std::memory_order_relaxed);
}

float Sgtl5000Impl::inputGain() const
{
    // The mic preamp (+20..40 dB) is for a bare capsule; a computer's input already has its own preamp,
    // so only the line input gets the chip's ADC gain.
    return input.load(std::memory_order_relaxed) == kLineIn ? lineInGain.load(std::memory_order_relaxed) : 1.0f;
}
