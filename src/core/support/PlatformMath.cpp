// sin_q15() for core/source/platform_math.h. On the devices it is CMSIS-DSP arm_sin_q15(); this is
// the same algorithm (512-entry table + linear interpolation, same fixed-point steps), so results
// match CMSIS up to the rounding of its generated table.
#include "platform_math.h"

#include <array>
#include <cmath>

namespace
{
constexpr int kTableSize = 512;
constexpr int kShift = 6; // FAST_MATH_Q15_SHIFT: 16 - 1 - log2(kTableSize)

std::array<int16_t, kTableSize + 1> makeTable()
{
    std::array<int16_t, kTableSize + 1> table{};
    for (int i = 0; i <= kTableSize; ++i)
    {
        double v = std::sin(2.0 * M_PI * i / kTableSize) * 32768.0;
        if (v > 32767.0)
            v = 32767.0;
        table[i] = static_cast<int16_t>(v); // truncation, as in CMSIS's sinTable_q15
    }
    return table;
}
const std::array<int16_t, kTableSize + 1> sinTable = makeTable();
} // namespace

int16_t sin_q15(int16_t x)
{
    // x in [0, 0x7FFF] maps to [0, 2*pi).
    if (x < 0)
        x = static_cast<int16_t>(x + 0x8000);
    int32_t index = static_cast<uint32_t>(x) >> kShift;
    int16_t fract = static_cast<int16_t>((x - (index << kShift)) << 9);
    int16_t a = sinTable[index];
    int16_t b = sinTable[index + 1];
    int16_t sinVal = static_cast<int16_t>((static_cast<int32_t>(0x8000 - fract) * a) >> 16);
    sinVal = static_cast<int16_t>(((static_cast<int32_t>(sinVal) << 16) + static_cast<int32_t>(fract) * b) >> 16);
    return static_cast<int16_t>(sinVal << 1);
}
