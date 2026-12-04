// PolyPI: a 4-byte stand-in for an `int16_t*` that lives inside structures written verbatim to
// project/instrument files (strInstrument::strSampleBankSlot::address).
//
// On the 32-bit hardware (and on armhf) that field is a raw pointer, 4 bytes. On 64-bit targets
// (aarch64 Pi OS, macOS host) a raw pointer is 8 bytes and would shift every following field of the
// 372-byte strInstrument, breaking file compatibility. The stored value is never meaningful across
// devices: the loader overwrites `address` after reading an instrument, so only the size matters.
//
// Encoding: 0 = nullptr, otherwise (byte offset from externalRamSampleMemory) + 1, as a 32-bit
// two's complement value. Every pointer the firmware stores here points into the sample memory
// (or the static image next to it), well inside +-2 GiB.
#pragma once

#include <cstddef>
#include <cstdint>

extern int16_t externalRamSampleMemory[];

class SamplePtr32
{
  public:
    SamplePtr32() = default;
    constexpr SamplePtr32(std::nullptr_t) : enc_(0) {}
    SamplePtr32(int16_t* p) : enc_(encode(p)) {}

    SamplePtr32& operator=(int16_t* p)
    {
        enc_ = encode(p);
        return *this;
    }
    SamplePtr32& operator=(std::nullptr_t)
    {
        enc_ = 0;
        return *this;
    }

    operator int16_t*() const { return decode(enc_); }
    // Lets C-style casts such as `(uint8_t*)instr.sample.address` keep working.
    template<typename T>
    explicit operator T*() const
    {
        return reinterpret_cast<T*>(decode(enc_));
    }

    int16_t& operator[](std::ptrdiff_t i) const { return decode(enc_)[i]; }
    int16_t& operator*() const { return *decode(enc_); }

  private:
    static uint32_t encode(int16_t* p)
    {
        if (p == nullptr)
            return 0;
        const intptr_t diff = reinterpret_cast<intptr_t>(p) - reinterpret_cast<intptr_t>(externalRamSampleMemory);
        return static_cast<uint32_t>(static_cast<int32_t>(diff)) + 1u;
    }
    static int16_t* decode(uint32_t e)
    {
        if (e == 0)
            return nullptr;
        const intptr_t diff = static_cast<int32_t>(e - 1u);
        return reinterpret_cast<int16_t*>(reinterpret_cast<intptr_t>(externalRamSampleMemory) + diff);
    }

    uint32_t enc_;
};
static_assert(sizeof(SamplePtr32) == 4);
