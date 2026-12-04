// Devices the Pi does not have. Each keeps the state the firmware sets, without changing the
// interface the core sees. (MIDI ports: MidiPorts.h)
#pragma once

#include "Platform.h"

#include <array>
#include <atomic>

// FM radio (Si4703 on the device): not present.
class RadioStub final : public Radio
{
  public:
    void enableLineInput(bool) override {}
    void enable(bool) override {}
    bool setFrequency(float freq) override
    {
        frequency = freq;
        return false;
    }
    void setSeekCallback(void (*)(void)) override {}
    void seek(SeekDirection) override {}
    void updateSeek() override {}
    bool updateRDS() override { return false; }
    float getFrequency() override { return frequency; }
    float getBaseFrequency() override { return 87.5f; }
    float getSpacing() override { return 0.1f; }
    bool isinitialized() override { return false; }
    void clearRDS() override {}
    void setRegion(Region r) override { region = r; }
    bool isRegionChanged() override { return false; }
    char* getStationName() override { return stationName; }

  private:
    float frequency = 87.5f;
    Region region = kEurope;
    char stationName[9] = {};
};

// Mains powered: always full, never charging, never empty.
class BatteryStub final : public Battery
{
  public:
    void enableMonitoring() override {}
    int getLevel() override { return 100; }
    float getVoltage() override { return 4.2f; }
    bool getCharging() override { return false; }
    int getTimeTo() override { return 0; }
    bool getState() override { return true; }
    bool isEmpty() override { return false; }
};

class UsbStub final : public Usb
{
  public:
    void init() override {}
    void reset() override {}
    void update() override {}
    void setClassState(ClassType type, bool enable) override { classes[static_cast<int>(type)] = enable; }
    bool getClassState(ClassType type) override { return classes[static_cast<int>(type)]; }
    bool isAttached() override { return false; }

  private:
    std::array<bool, 5> classes{};
};

class UsbAudioStub final : public UsbAudio
{
  public:
    void beginFillData() override {}
    void fillChannelData(void*, int, int) override {}
    void finishFillData() override {}
};
