// Comes before every C++ source of a synth (build_plugin.sh): what the SDK's headers get from the
// arm-none-eabi toolchain and not from a desktop one. src/core/compat/polypi_prefix.h has the same for the firmware.
#pragma once

#include <cstdint>

// util/3rdparty/tiny/optional.h: the unused addresses it knows for x86-64 are unused on 64-bit ARM too, and
// libc++ (macOS) has no _GLIBCXX_THROW_OR_ABORT.
#if defined(__aarch64__) || defined(__arm64__)
#define TINY_OPTIONAL_x64
#endif
#if !defined(_GLIBCXX_THROW_OR_ABORT)
#define _GLIBCXX_THROW_OR_ABORT(_EXC) (__builtin_abort())
#endif
