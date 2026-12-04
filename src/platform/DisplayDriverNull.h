// DisplayDriver that accepts everything and draws nothing ([video] display = null): a headless run
// without the cost of the FT81x emulator. Reports the coprocessor as always idle.
#pragma once

#include "DisplayDriver.h"

#include <cstring>

class DisplayDriverNull final : public DisplayDriver
{
  public:
    void setPowerState(bool) override {}
    void setBrightness(int) override {}
    void setRotation(int) override {}

    void getImgProps(uint32_t& addr, uint32_t& width, uint32_t& height) override
    {
        addr = width = height = 0;
    }
    uint32_t getDisplayListOffset() override { return 0; }
    void IncCMDOffset(uint16_t) override {}
    void WriteData32(uint32_t) override {}

    void beginCoProList() override {}
    void beginCoProListNoCheck() override {}
    void endCoProList() override {}
    void awaitCoProEmpty() override {}
    uint8_t isCoProEmpty() override { return 1; }
    void writeDataRAMG(const uint8_t*, uint32_t, uint32_t) override {}
    void writeFontRAMG(const uint8_t*, uint32_t, uint32_t) override {}
    void readDataRAMG(uint8_t* data, uint32_t size, uint32_t) override { std::memset(data, 0, size); }
    void readBackDataRAMG(uint8_t* data, uint32_t size, uint32_t) override { std::memset(data, 0, size); }
    uint8_t sendString(const char* string, uint32_t length) override
    {
        // Bytes the string would take in RAM_CMD (with terminator, 4-aligned), like the real driver.
        uint32_t real = static_cast<uint32_t>(std::strlen(string));
        if (length == 0 || length > real)
            length = real;
        return static_cast<uint8_t>((length + 1 + 3) & ~3u);
    }
    void writeDataToCMD(const uint8_t*, uint32_t) override {}

    void writeDisplayList(uint32_t, const uint32_t*, uint32_t) override {}
    void swapDisplayList() override { ++frames; }
    bool isDisplayListSwapPending() override { return false; }

    uint32_t frameCount() const { return frames; }

  private:
    uint32_t frames = 0;
};
