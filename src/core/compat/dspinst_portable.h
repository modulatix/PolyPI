// Portable C implementations of the Cortex-M4/M7 DSP helpers from core/libs/Audio/utility/dspinst.h.
// Force-included through polypi_prefix.h in place of dspinst.h (armv7-a/aarch64/x86-64 have no "ssat",
// "smmulr", "qadd16", ... in the same form). Each function reproduces the exact ARM instruction semantics,
// including saturation and rounding, so the audio graph produces bit-identical results.
#pragma once

#include <stdint.h>

#define DSPINST_INLINE static inline __attribute__((always_inline, unused))

DSPINST_INLINE int32_t dspinst_ssat(int64_t v, int bits)
{
    const int64_t max = ((int64_t)1 << (bits - 1)) - 1;
    const int64_t min = -((int64_t)1 << (bits - 1));
    return (int32_t)(v > max ? max : (v < min ? min : v));
}
DSPINST_INLINE int32_t dspinst_lo(uint32_t x) { return (int16_t)(x & 0xFFFF); }
DSPINST_INLINE int32_t dspinst_hi(uint32_t x) { return (int16_t)(x >> 16); }
DSPINST_INLINE uint32_t dspinst_pack(int32_t hi, int32_t lo)
{
    return ((uint32_t)(uint16_t)hi << 16) | (uint16_t)lo;
}

// computes limit((val >> rshift), 2**bits)
DSPINST_INLINE int32_t signed_saturate_rshift(int32_t val, int bits, int rshift)
{
    return dspinst_ssat(val >> rshift, bits);
}

// computes limit(val, 2**bits)
DSPINST_INLINE int16_t saturate16(int32_t val) { return (int16_t)dspinst_ssat(val, 16); }

// computes ((a[31:0] * b[15:0]) >> 16)  (smulwb)
DSPINST_INLINE int32_t signed_multiply_32x16b(int32_t a, uint32_t b)
{
    return (int32_t)(((int64_t)a * dspinst_lo(b)) >> 16);
}

// computes ((a[31:0] * b[31:16]) >> 16)  (smulwt)
DSPINST_INLINE int32_t signed_multiply_32x16t(int32_t a, uint32_t b)
{
    return (int32_t)(((int64_t)a * dspinst_hi(b)) >> 16);
}

// computes (((int64_t)a[31:0] * (int64_t)b[31:0]) >> 32)  (smmul)
DSPINST_INLINE int32_t multiply_32x32_rshift32(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * b) >> 32);
}

// computes (((int64_t)a[31:0] * (int64_t)b[31:0] + 0x8000000) >> 32)  (smmulr)
DSPINST_INLINE int32_t multiply_32x32_rshift32_rounded(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * b + 0x80000000LL) >> 32);
}

// computes sum + (((int64_t)a[31:0] * (int64_t)b[31:0] + 0x8000000) >> 32)  (smmlar)
DSPINST_INLINE int32_t multiply_accumulate_32x32_rshift32_rounded(int32_t sum, int32_t a, int32_t b)
{
    return (int32_t)((int64_t)(((uint64_t)(uint32_t)sum << 32) + (uint64_t)((int64_t)a * b) + 0x80000000ULL) >> 32);
}

// computes sum - (((int64_t)a[31:0] * (int64_t)b[31:0] + 0x8000000) >> 32)  (smmlsr)
DSPINST_INLINE int32_t multiply_subtract_32x32_rshift32_rounded(int32_t sum, int32_t a, int32_t b)
{
    return (int32_t)((int64_t)(((uint64_t)(uint32_t)sum << 32) - (uint64_t)((int64_t)a * b) + 0x80000000ULL) >> 32);
}

// computes (a[31:16] | (b[31:16] >> 16))  (pkhtb asr #16)
DSPINST_INLINE uint32_t pack_16t_16t(int32_t a, int32_t b)
{
    return ((uint32_t)a & 0xFFFF0000u) | ((uint32_t)b >> 16);
}

// computes (a[31:16] | b[15:0])  (pkhtb)
DSPINST_INLINE uint32_t pack_16t_16b(int32_t a, int32_t b)
{
    return ((uint32_t)a & 0xFFFF0000u) | ((uint32_t)b & 0x0000FFFFu);
}

// computes ((a[15:0] << 16) | b[15:0])  (pkhbt lsl #16)
DSPINST_INLINE uint32_t pack_16b_16b(int32_t a, int32_t b)
{
    return ((uint32_t)a << 16) | ((uint32_t)b & 0x0000FFFFu);
}

// saturating per-halfword add (qadd16)
DSPINST_INLINE uint32_t signed_add_16_and_16(uint32_t a, uint32_t b)
{
    return dspinst_pack(dspinst_ssat(dspinst_hi(a) + dspinst_hi(b), 16),
                        dspinst_ssat(dspinst_lo(a) + dspinst_lo(b), 16));
}

// saturating per-halfword subtract (qsub16)
DSPINST_INLINE int32_t signed_subtract_16_and_16(int32_t a, int32_t b)
{
    return (int32_t)dspinst_pack(dspinst_ssat(dspinst_hi(a) - dspinst_hi(b), 16),
                                 dspinst_ssat(dspinst_lo(a) - dspinst_lo(b), 16));
}

// per-halfword halving add (shadd16)
DSPINST_INLINE int32_t signed_halving_add_16_and_16(int32_t a, int32_t b)
{
    return (int32_t)dspinst_pack((dspinst_hi(a) + dspinst_hi(b)) >> 1, (dspinst_lo(a) + dspinst_lo(b)) >> 1);
}

// per-halfword halving subtract (shsub16)
DSPINST_INLINE int32_t signed_halving_subtract_16_and_16(int32_t a, int32_t b)
{
    return (int32_t)dspinst_pack((dspinst_hi(a) - dspinst_hi(b)) >> 1, (dspinst_lo(a) - dspinst_lo(b)) >> 1);
}

// computes (sum + ((a[31:0] * b[15:0]) >> 16))  (smlawb)
DSPINST_INLINE int32_t signed_multiply_accumulate_32x16b(int32_t sum, int32_t a, uint32_t b)
{
    return (int32_t)((uint32_t)sum + (uint32_t)signed_multiply_32x16b(a, b));
}

// computes (sum + ((a[31:0] * b[31:16]) >> 16))  (smlawt)
DSPINST_INLINE int32_t signed_multiply_accumulate_32x16t(int32_t sum, int32_t a, uint32_t b)
{
    return (int32_t)((uint32_t)sum + (uint32_t)signed_multiply_32x16t(a, b));
}

DSPINST_INLINE uint32_t logical_and(uint32_t a, uint32_t b) { return a & b; }

// computes ((a[15:0] * b[15:0]) + (a[31:16] * b[31:16]))  (smuad)
DSPINST_INLINE int32_t multiply_16tx16t_add_16bx16b(uint32_t a, uint32_t b)
{
    return (int32_t)((uint32_t)(dspinst_lo(a) * dspinst_lo(b)) + (uint32_t)(dspinst_hi(a) * dspinst_hi(b)));
}

// computes ((a[15:0] * b[31:16]) + (a[31:16] * b[15:0]))  (smuadx)
DSPINST_INLINE int32_t multiply_16tx16b_add_16bx16t(uint32_t a, uint32_t b)
{
    return (int32_t)((uint32_t)(dspinst_lo(a) * dspinst_hi(b)) + (uint32_t)(dspinst_hi(a) * dspinst_lo(b)));
}

// computes sum += ((a[15:0] * b[15:0]) + (a[31:16] * b[31:16]))  (smlald)
static inline int64_t multiply_accumulate_16tx16t_add_16bx16b(int64_t sum, uint32_t a, uint32_t b)
{
    return sum + (int64_t)dspinst_lo(a) * dspinst_lo(b) + (int64_t)dspinst_hi(a) * dspinst_hi(b);
}

// computes sum += ((a[15:0] * b[31:16]) + (a[31:16] * b[15:0]))  (smlaldx)
static inline int64_t multiply_accumulate_16tx16b_add_16bx16t(int64_t sum, uint32_t a, uint32_t b)
{
    return sum + (int64_t)dspinst_lo(a) * dspinst_hi(b) + (int64_t)dspinst_hi(a) * dspinst_lo(b);
}

DSPINST_INLINE int32_t multiply_16bx16b(uint32_t a, uint32_t b) { return dspinst_lo(a) * dspinst_lo(b); }
DSPINST_INLINE int32_t multiply_16bx16t(uint32_t a, uint32_t b) { return dspinst_lo(a) * dspinst_hi(b); }
DSPINST_INLINE int32_t multiply_16tx16b(uint32_t a, uint32_t b) { return dspinst_hi(a) * dspinst_lo(b); }
DSPINST_INLINE int32_t multiply_16tx16t(uint32_t a, uint32_t b) { return dspinst_hi(a) * dspinst_hi(b); }

// computes (a - b), result saturated to 32 bit integer range  (qsub)
DSPINST_INLINE int32_t substract_32_saturate(uint32_t a, uint32_t b)
{
    return dspinst_ssat((int64_t)(int32_t)a - (int64_t)(int32_t)b, 32);
}

// The sticky Q flag is not emulated (unused by the firmware).
DSPINST_INLINE uint32_t get_q_psr(void) { return 0; }
DSPINST_INLINE void clr_q_psr(void) {}

// Multiply two S.31 fractional integers, and return the 32 most significant
// bits after a shift left by the constant z.
static inline int32_t multiply_32x32_rshift(int32_t x, int32_t y, int z)
{
    return (int32_t)(((int64_t)x * y) >> (31 - z));
}

#undef DSPINST_INLINE
