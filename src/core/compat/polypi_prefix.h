// Force-included (-include) into every core/synth translation unit of the PolyPI build (CMakeLists.txt).
#pragma once

// The firmware gets these transitively through newlib / arm-none-eabi headers; glibc and libc++ do not.
#include <assert.h>
#include <stdint.h>
#ifdef __cplusplus
#include <cstdint>
#include <optional> // core/interface/sampleImporter/sampleImporter.h uses std::optional without including it
#endif

// core/libs/Audio/utility/dspinst.h is Cortex-M DSP inline assembly ("ssat", "smmulr", "qadd16", ...).
// Its include guard is claimed here and the bit-exact portable versions are provided instead, so the
// original header expands to nothing wherever it is included from.
#define dspinst_h_
#include "dspinst_portable.h"

// util/3rdparty/tiny/optional.h: the x64 sentinel (top non-canonical address) is valid on AArch64 too,
// and libc++ (macOS host) has no _GLIBCXX_THROW_OR_ABORT. Firmware is built with -fno-exceptions anyway.
#if defined(__aarch64__) || defined(__arm64__)
#define TINY_OPTIONAL_x64
#endif
#if defined(__cplusplus) && !defined(_GLIBCXX_THROW_OR_ABORT)
#define _GLIBCXX_THROW_OR_ABORT(_EXC) (__builtin_abort())
#endif
