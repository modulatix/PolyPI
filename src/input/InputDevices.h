// Buttons, pads and the encoder as the firmware sees them (core/include/Platform.h). The keyboard
// front end (KeyboardInput) drives them; the timing follows the device's drivers so the firmware
// behaves as on the hardware:
//  - SwitchGroupImpl: platforms/imx/source/Drivers/Keys.cpp (press/release + repeating hold events
//    whose period shrinks while the switch stays down);
//  - EncoderImpl: platforms/imx/source/EncoderImpl.cpp (clicks summed per 100 ms window, then the
//    acceleration table chosen by setAcceleration()).
// Everything runs on the main thread, like updateHardware() in the device's main loop.
#pragma once

#include "Platform.h"

#include <array>
#include <cstdint>

class SwitchGroupImpl final : public SwitchGroup
{
  public:
    static constexpr int kMaxSwitches = 64;

    // --- SwitchGroup
    void setHoldTime(int timeMs) override { holdTimeMs = timeMs; }
    bool isButtonPressed(int idx) override { return idx >= 0 && idx < kMaxSwitches && pressed[idx]; }
    void setActionCallback(ActionType action, void (*callback)(uint8_t)) override;

    // --- input side
    // A switch went down / up. Repeated presses of a switch already down are ignored.
    void press(int idx, uint32_t nowMs);
    void release(int idx, uint32_t nowMs);
    // Releases everything that is down (focus lost).
    void releaseAll(uint32_t nowMs);
    // Fires the hold events that are due. Call every main-loop iteration.
    void update(uint32_t nowMs);

    int holdTime() const { return holdTimeMs; }
    bool isDown(int idx) const { return idx >= 0 && idx < kMaxSwitches && pressed[idx]; }

  private:
    static constexpr int kHoldSteps = 6;
    static constexpr uint16_t kHoldStepDiff[kHoldSteps] = { 0, 100, 190, 235, 255, 270 };

    int holdTimeMs = 333; // the device driver's default
    std::array<bool, kMaxSwitches> pressed{};
    std::array<uint32_t, kMaxSwitches> holdStart{};
    std::array<uint8_t, kMaxSwitches> holdFactor{};
    void (*callbacks[3])(uint8_t) = {};
};

class EncoderImpl final : public Encoder
{
  public:
    static constexpr int kUpdateTimeMs = 100;

    // --- Encoder
    void setAcceleration(int value) override;
    void setResolution(int value) override { resolution = value; } // ignored, as on i.MX

    // --- input side
    void setChangeCallback(void (*callback)(uint8_t, int16_t)) { changeCallback = callback; }
    // Detent clicks (+ clockwise). Delivered at the next update() through the acceleration table.
    void addClicks(int clicks) { pendingClicks += clicks; }
    // A value passed to the firmware as is (the keyboard's big step), at the next update().
    void addDirect(int value) { pendingDirect += value; }
    void update(uint32_t nowMs);

    int acceleration() const { return accel; }
    // The firmware value for `clicks` clicks within one update window (public for the tests).
    int accelerate(int clicks) const;

  private:
    static constexpr int kPulsesOnClick = 4;
    static constexpr int kLookupSize = 50;
    static constexpr int kLevels = 5;
    static const uint16_t kAccelerationTable[kLevels][kLookupSize];

    void (*changeCallback)(uint8_t, int16_t) = nullptr;
    int accel = 3; // EncoderImpl::init() on i.MX
    int resolution = 1;
    int pendingClicks = 0;
    int pendingDirect = 0;
    uint32_t lastUpdate = 0;
    bool updatedOnce = false;
};

// Pad backlight, kept for the on-screen pad grid.
class LedsImpl final : public Leds
{
  public:
    static constexpr int kMaxLeds = 64;
    void setLed(int idx, bool enabled, int brightness) override
    {
        if (idx >= 0 && idx < kMaxLeds)
        {
            const uint8_t v = enabled ? static_cast<uint8_t>(brightness < 0 ? 0 : brightness > 255 ? 255 : brightness) : 0;
            if (levels[idx] != v)
            {
                levels[idx] = v;
                ++changes;
            }
        }
    }
    uint8_t level(int idx) const { return idx >= 0 && idx < kMaxLeds ? levels[idx] : 0; }
    // Grows whenever a level changes (the overlay redraws then).
    uint32_t changeCount() const { return changes; }

  private:
    std::array<uint8_t, kMaxLeds> levels{};
    uint32_t changes = 0;
};
