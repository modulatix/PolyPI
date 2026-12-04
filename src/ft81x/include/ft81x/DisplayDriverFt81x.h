#ifndef FT81X_DISPLAYDRIVERFT81X_H_
#define FT81X_DISPLAYDRIVERFT81X_H_

#include "DisplayDriver.h"
#include "ft81x/Emulator.h"

// DisplayDriver of the firmware on top of the software FT81x: does what the
// SPI driver of the i.MX platform does, with memory accesses to the emulator
// in place of SPI transfers.
class DisplayDriverFt81x : public DisplayDriver
{
  public:
    explicit DisplayDriverFt81x(ft81x::Emulator& chip);

    void setPowerState(bool state) override;
    void setBrightness(int value) override;
    void setRotation(int value) override;

    void getImgProps(uint32_t& addr, uint32_t& width, uint32_t& height) override;
    uint32_t getDisplayListOffset() override;
    void IncCMDOffset(uint16_t value) override;
    void WriteData32(uint32_t data) override;

    void beginCoProList() override;
    void beginCoProListNoCheck() override;
    void endCoProList() override;
    void awaitCoProEmpty() override;
    uint8_t isCoProEmpty() override;
    void writeDataRAMG(const uint8_t* imgData, uint32_t dataSize, uint32_t destAddress) override;
    void writeFontRAMG(const uint8_t* imgData, uint32_t dataSize, uint32_t destAddress) override;
    void readDataRAMG(uint8_t* imgData, uint32_t dataSize, uint32_t sourceAddress) override;
    void readBackDataRAMG(uint8_t* imgData, uint32_t dataSize, uint32_t sourceAddress) override;
    uint8_t sendString(const char* string, uint32_t length) override;
    void writeDataToCMD(const uint8_t* imgData, uint32_t totalDataSize) override;

    void writeDisplayList(uint32_t offset, const uint32_t* words, uint32_t count) override;
    void swapDisplayList() override;
    bool isDisplayListSwapPending() override;

    bool isPoweredOn() const { return powered; }

  private:
    // Writes bytes at the burst address, which wraps inside RAM_CMD.
    void writeCommandBytes(const uint8_t* data, uint32_t size);

    ft81x::Emulator& chip;
    uint16_t cmdOffset = 0;    // where the host thinks the next command goes
    uint32_t burstAddress = 0; // RAM_CMD offset of the open "SPI" burst
    bool powered = true;
};

#endif
