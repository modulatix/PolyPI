#include "input/InputDevices.h"

#include <algorithm>

// ---------------------------------------------------------------- SwitchGroupImpl

void SwitchGroupImpl::setActionCallback(ActionType action, void (*callback)(uint8_t))
{
    if (action >= kPress && action <= kHold)
        callbacks[action] = callback;
}

void SwitchGroupImpl::press(int idx, uint32_t nowMs)
{
    if (idx < 0 || idx >= kMaxSwitches || pressed[idx])
        return;
    holdStart[idx] = nowMs;
    holdFactor[idx] = 0;
    // As in Keys::update(): the callback runs before the switch reads as pressed.
    if (callbacks[kPress] != nullptr)
        callbacks[kPress](static_cast<uint8_t>(idx));
    pressed[idx] = true;
}

void SwitchGroupImpl::release(int idx, uint32_t nowMs)
{
    (void)nowMs;
    if (idx < 0 || idx >= kMaxSwitches || !pressed[idx])
        return;
    // ...and still reads as pressed during its release callback.
    if (callbacks[kRelease] != nullptr)
        callbacks[kRelease](static_cast<uint8_t>(idx));
    pressed[idx] = false;
}

void SwitchGroupImpl::releaseAll(uint32_t nowMs)
{
    for (int i = 0; i < kMaxSwitches; ++i)
        release(i, nowMs);
}

void SwitchGroupImpl::update(uint32_t nowMs)
{
    for (int i = 0; i < kMaxSwitches; ++i)
    {
        if (!pressed[i])
            continue;
        // Same arithmetic as the driver, including its unsigned wrap for hold times under 270 ms
        // (the period then becomes huge and the hold events stop).
        const uint32_t period = static_cast<uint32_t>(holdTimeMs - kHoldStepDiff[holdFactor[i]]);
        if (nowMs - holdStart[i] > period)
        {
            if (holdFactor[i] < kHoldSteps - 1)
                ++holdFactor[i];
            holdStart[i] = nowMs;
            if (callbacks[kHold] != nullptr)
                callbacks[kHold](static_cast<uint8_t>(i));
        }
    }
}

// ---------------------------------------------------------------- EncoderImpl

// platforms/imx/source/EncoderImpl.cpp (indexed by pulses, 4 per click).
const uint16_t EncoderImpl::kAccelerationTable[kLevels][kLookupSize] = {
    /*1*/ { 0,  1,  2,  3,  4,  5,  8,  12, 16, 18, 20, 22, 24, 26, 28, 30, 32, 34, 36, 38, 40, 42, 44, 46, 48,
            50, 52, 54, 56, 58, 60, 62, 64, 66, 68, 70, 72, 74, 76, 78, 80, 82, 84, 86, 88, 90, 92 },
    /*2*/ { 0,  1,  2,  3,  4,  5,  8,  12, 17, 23, 2,  22, 24, 26, 28, 30, 32, 34, 36, 38, 40, 42, 44, 46, 48,
            50, 52, 54, 56, 58, 60, 62, 64, 66, 68, 70, 72, 74, 76, 78, 80, 82, 84, 86, 88, 90, 92 },
    /*3*/ { 0,   1,   2,   3,   4,   6,   7,   8,   9,   10,  38,  47,  57,  68,  80,  93,
            107, 122, 138, 155, 173, 192, 212, 233, 255, 278, 302, 327, 353, 380, 408, 437,
            467, 498, 530, 563, 597, 632, 668, 705, 743, 782, 822, 863, 905, 948 },
    /*4*/ { 0,   1,   2,   3,   4,   8,   12,  17,  23,  30,  38,  47,  57,  68,  80,  93,
            107, 122, 138, 155, 173, 192, 212, 233, 255, 278, 302, 327, 353, 380, 408, 437,
            467, 498, 530, 563, 597, 632, 668, 705, 743, 782, 822, 863, 905, 948 },
    /*5*/ { 0, 1, 2, 3, 4 },
};

void EncoderImpl::setAcceleration(int value)
{
    accel = std::clamp(value, 0, kLevels);
}

int EncoderImpl::accelerate(int clicks) const
{
    const int pulses = clicks * kPulsesOnClick;
    int result = pulses;
    if (accel != 0)
    {
        const int maxDiff = kLookupSize - 1;
        const int diff = std::clamp(pulses, -maxDiff, maxDiff);
        result = diff >= 0 ? kAccelerationTable[accel - 1][diff] : -kAccelerationTable[accel - 1][-diff];
    }
    return result / kPulsesOnClick;
}

void EncoderImpl::update(uint32_t nowMs)
{
    if (pendingDirect != 0)
    {
        const int value = std::clamp(pendingDirect, -32768, 32767);
        pendingDirect = 0;
        if (changeCallback != nullptr)
            changeCallback(0, static_cast<int16_t>(value));
    }
    // The device reads the counter every 100 ms; an idle encoder answers the first click at once.
    if (pendingClicks == 0 || (updatedOnce && nowMs - lastUpdate <= kUpdateTimeMs))
        return;
    const int value = accelerate(pendingClicks);
    pendingClicks = 0;
    lastUpdate = nowMs;
    updatedOnce = true;
    if (value != 0 && changeCallback != nullptr)
        changeCallback(0, static_cast<int16_t>(value));
}
