// CRC-32 (IEEE 802.3, the zlib one): what FastCRC32::crc32 computes on the original Tracker
// (platforms/mk66). The i.MX build returns 0 ("no CRC"); the firmware accepts both when reading,
// so files written by PolyPI stay readable everywhere.
#pragma once

#include "Platform.h"

class CrcCalculatorImpl final : public CrcCalculator
{
  public:
    uint32_t calculate32bitCrc(const uint8_t* data, const uint16_t datalen) override;

    static uint32_t crc32(const uint8_t* data, size_t length, uint32_t crc = 0);
};
