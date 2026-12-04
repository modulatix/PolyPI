#include "ft81x/DisplayDriverFt81x.h"

#include <string.h>

#include <algorithm>

using namespace ft81x;

namespace
{
constexpr uint32_t kRingMask = kRamCmdSize - 1;
}

DisplayDriverFt81x::DisplayDriverFt81x(Emulator& chip) : chip(chip) {}

void DisplayDriverFt81x::setPowerState(bool state)
{
    powered = state;
}

void DisplayDriverFt81x::setBrightness(int value)
{
    chip.write8(reg::kPwmDuty, (uint8_t)std::clamp(value, 0, 128));
}

void DisplayDriverFt81x::setRotation(int value)
{
    chip.write8(reg::kRotate, (uint8_t)value);
}

void DisplayDriverFt81x::getImgProps(uint32_t& addr, uint32_t& width, uint32_t& height)
{
    const uint32_t write = chip.read32(reg::kCmdWrite);
    addr = chip.read32(kRamCmd + ((write - 12) & kRingMask));
    width = chip.read32(kRamCmd + ((write - 8) & kRingMask));
    height = chip.read32(kRamCmd + ((write - 4) & kRingMask));
}

uint32_t DisplayDriverFt81x::getDisplayListOffset()
{
    return chip.read32(reg::kCmdDl);
}

void DisplayDriverFt81x::IncCMDOffset(uint16_t value)
{
    cmdOffset = (uint16_t)((cmdOffset + value) & kRingMask);
}

void DisplayDriverFt81x::writeCommandBytes(const uint8_t* data, uint32_t size)
{
    for (uint32_t i = 0; i < size; i++)
    {
        chip.write8(kRamCmd + burstAddress, data[i]);
        burstAddress = (burstAddress + 1) & kRingMask;
    }
}

void DisplayDriverFt81x::WriteData32(uint32_t data)
{
    const uint8_t bytes[4] = { (uint8_t)data, (uint8_t)(data >> 8), (uint8_t)(data >> 16), (uint8_t)(data >> 24) };
    writeCommandBytes(bytes, 4);
}

void DisplayDriverFt81x::beginCoProList()
{
    awaitCoProEmpty();
    burstAddress = cmdOffset;
}

void DisplayDriverFt81x::beginCoProListNoCheck()
{
    burstAddress = cmdOffset;
}

void DisplayDriverFt81x::endCoProList()
{
    chip.write32(reg::kCmdWrite, cmdOffset);
}

void DisplayDriverFt81x::awaitCoProEmpty()
{
    // The emulated coprocessor runs when the write pointer is set, so it is
    // always done by now.
    cmdOffset = (uint16_t)chip.read32(reg::kCmdWrite);
}

uint8_t DisplayDriverFt81x::isCoProEmpty()
{
    const bool empty = chip.read32(reg::kCmdRead) == chip.read32(reg::kCmdWrite);
    if (empty)
    {
        cmdOffset = (uint16_t)chip.read32(reg::kCmdWrite);
    }
    return empty ? 1 : 0;
}

void DisplayDriverFt81x::writeDataRAMG(const uint8_t* imgData, uint32_t dataSize, uint32_t destAddress)
{
    chip.write(destAddress, imgData, dataSize);
    // The SPI driver pads the burst to whole words.
    static const uint8_t zeros[3] = { 0, 0, 0 };
    chip.write(destAddress + dataSize, zeros, (4 - (dataSize & 3)) & 3);
}

void DisplayDriverFt81x::writeFontRAMG(const uint8_t* imgData, uint32_t dataSize, uint32_t destAddress)
{
    // The metric block's glyph pointer is set to where the glyphs land.
    if (dataSize < 148)
    {
        writeDataRAMG(imgData, dataSize, destAddress);
        return;
    }
    chip.write(destAddress, imgData, 144);
    chip.write32(destAddress + 144, destAddress + 148);
    writeDataRAMG(imgData + 148, dataSize - 148, destAddress + 148);
}

void DisplayDriverFt81x::readDataRAMG(uint8_t* imgData, uint32_t dataSize, uint32_t sourceAddress)
{
    chip.read(sourceAddress, imgData, dataSize);
}

void DisplayDriverFt81x::readBackDataRAMG(uint8_t* imgData, uint32_t dataSize, uint32_t sourceAddress)
{
    // Reads upwards from sourceAddress - 1 and stores from the end down.
    for (uint32_t i = 0; i < dataSize; i++)
    {
        imgData[dataSize - 1 - i] = chip.read8(sourceAddress - 1 + i);
    }
}

uint8_t DisplayDriverFt81x::sendString(const char* string, uint32_t length)
{
    const uint32_t real = (uint32_t)strlen(string);
    if (length == 0 || length > real)
    {
        length = real;
    }
    writeCommandBytes((const uint8_t*)string, length);
    const uint32_t padded = (length + 1 + 3) & ~3u;
    static const uint8_t zeros[4] = { 0, 0, 0, 0 };
    writeCommandBytes(zeros, padded - length);
    return (uint8_t)padded;
}

void DisplayDriverFt81x::writeDataToCMD(const uint8_t* imgData, uint32_t totalDataSize)
{
    constexpr uint32_t kChunk = 1000;
    uint32_t sent = 0;
    while (sent < totalDataSize)
    {
        const uint32_t n = std::min(kChunk, totalDataSize - sent);
        burstAddress = cmdOffset;
        writeCommandBytes(imgData + sent, n);
        uint32_t padded = n;
        if (sent + n == totalDataSize)
        {
            static const uint8_t zeros[3] = { 0, 0, 0 };
            const uint32_t pad = (4 - (n & 3)) & 3;
            writeCommandBytes(zeros, pad);
            padded += pad;
        }
        IncCMDOffset((uint16_t)padded);
        chip.write32(reg::kCmdWrite, cmdOffset);
        sent += n;
    }
}

void DisplayDriverFt81x::writeDisplayList(uint32_t offset, const uint32_t* words, uint32_t count)
{
    chip.write(kRamDl + offset, words, count * 4);
}

void DisplayDriverFt81x::swapDisplayList()
{
    chip.write8(reg::kDlSwap, 2); // DLSWAP_FRAME
}

bool DisplayDriverFt81x::isDisplayListSwapPending()
{
    return chip.read8(reg::kDlSwap) != 0;
}
