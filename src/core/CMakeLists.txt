# tracker_core: the Polyend firmware (core/ + synth/) built as one static library, Tracker+ (PLUS / IMX)
# feature set. Sources: TRACKER_CE_DIR (set by the top-level CMakeLists: the external/tracker-ce copy with
# patches/ applied). Our own shims: compat/ (headers that shadow or wrap firmware headers, included first)
# and support/ (the few functions the firmware expects the platform to provide).
set(TRACKER_ROOT "${TRACKER_CE_DIR}")
set(COMPAT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/compat")
set(CORE_DIR  "${TRACKER_ROOT}/core")
set(SYNTH_DIR "${TRACKER_ROOT}/synth")
set(UTIL_DIR  "${TRACKER_ROOT}/util")

# ---------------------------------------------------------------- version (mirrors version.mk, PRODUCT=PLUS)
file(STRINGS "${TRACKER_ROOT}/version.mk" _ver_lines REGEX "^(EDITION_NAME|PLUS_VER_[A-Z]+)[ \t]*:=")
foreach(_l IN LISTS _ver_lines)
  string(REGEX MATCH "^([A-Z_]+)[ \t]*:=[ \t]*(.*)$" _m "${_l}")
  string(STRIP "${CMAKE_MATCH_2}" _v)
  set(${CMAKE_MATCH_1} "${_v}")
endforeach()
if(PLUS_VER_BETA STREQUAL "true")
  set(FW_BETA 1)
else()
  set(FW_BETA 255)
endif()

# ---------------------------------------------------------------- sources
file(GLOB_RECURSE CORE_SOURCES CONFIGURE_DEPENDS
  "${CORE_DIR}/source/*.cpp"
  "${CORE_DIR}/libs/*.cpp"
  "${CORE_DIR}/libs/*.c"
  "${CORE_DIR}/interface/*.cpp"
  "${CORE_DIR}/effector/*.cpp"
  "${CORE_DIR}/FileManager/*.cpp"
  "${CORE_DIR}/Exporter/*.cpp"
  "${CORE_DIR}/AudioEngine/*.cpp"
  "${CORE_DIR}/synth/*.cpp")

file(GLOB_RECURSE SYNTH_SOURCES CONFIGURE_DEPENDS
  "${SYNTH_DIR}/source/*.cpp"
  "${SYNTH_DIR}/source/*.c"
  "${SYNTH_DIR}/config/*.cpp"
  "${UTIL_DIR}/3rdparty/fmt/*.cc"
  "${UTIL_DIR}/3rdparty/nanopb/*.c")
list(APPEND SYNTH_SOURCES "${UTIL_DIR}/source/AudioCS.cpp")

# Small PolyPI-specific pieces the core itself depends on (see compat/*.h)
set(SUPPORT_SOURCES
  "${CMAKE_CURRENT_SOURCE_DIR}/support/InterruptLock.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/support/PlatformMath.cpp")

add_library(tracker_core STATIC ${CORE_SOURCES} ${SYNTH_SOURCES} ${SUPPORT_SOURCES})
set_target_properties(tracker_core PROPERTIES OUTPUT_NAME tracker_core)

# ---------------------------------------------------------------- includes
# synth/makefile INCLUDES: only for the synth sources (its ./source and ./config shadow core's names)
set(_synth_includes
  "${SYNTH_DIR}/include"
  "${SYNTH_DIR}/config"
  "${SYNTH_DIR}/source"
  "${SYNTH_DIR}"
  "${TRACKER_ROOT}/synth-plugin-sdk/include"
  "${UTIL_DIR}/3rdparty/nanopb"
  "${UTIL_DIR}/3rdparty"
  "${UTIL_DIR}/include")
set(_core_includes
  "${COMPAT_DIR}" # first: shadows cr_section_macros.h and wraps config.h
  "${CORE_DIR}/include" "${CORE_DIR}/config" "${CORE_DIR}/source" "${CORE_DIR}/synth" "${CORE_DIR}/libs"
  "${CORE_DIR}/libs/Audio" "${CORE_DIR}/libs/ElapsedMillis" "${CORE_DIR}/libs/SerialFlash" "${CORE_DIR}/libs/SPI"
  "${CORE_DIR}/libs/Audio/utility" "${CORE_DIR}/libs/FT812" "${CORE_DIR}/libs/fonts" "${CORE_DIR}/libs/NewDisplay"
  "${CORE_DIR}/interface" "${CORE_DIR}/effector" "${CORE_DIR}/FileManager" "${CORE_DIR}/Exporter"
  "${CORE_DIR}/AudioEngine" "${CORE_DIR}/libs/Audio/Polyverb" "${CORE_DIR}/AudioEngine/ConstantValues"
  "${CORE_DIR}/AudioEngine/MasterEnhancer" "${UTIL_DIR}/include" "${UTIL_DIR}/3rdparty" "${SYNTH_DIR}/include")

# Per-file include paths: the two makefiles use different search paths (and both have a config/config.h).
set_source_files_properties(${SYNTH_SOURCES} PROPERTIES INCLUDE_DIRECTORIES "${_synth_includes}")
set_source_files_properties(${CORE_SOURCES} ${SUPPORT_SOURCES} PROPERTIES INCLUDE_DIRECTORIES "${_core_includes}")
# Public includes for consumers (platforms/rpi/source, tests): core's view.
target_include_directories(tracker_core INTERFACE ${_core_includes})

# ---------------------------------------------------------------- defines
target_compile_definitions(tracker_core PUBLIC
  PLATFORM_RPI=1
  # Tracker+ feature set: PLATFORM_IMX in the core is mostly a "product = Tracker+" switch; the few truly
  # hardware-specific spots are fenced with PLATFORM_RPI in patches (see docs/architecture.md).
  PLATFORM_IMX=1
  FEATURE_SYNTH=1
  PRODUCT_TRACKER_PLUS=1
  AUDIO_NULL_IS_SILENCE=1
  AUDIO_PERFORMANCE_INFO_ENABLED
  MEMORY_USAGE_INFO_ENABLED
  USB_MIDI
  LAYOUT_US_ENGLISH
  FMT_STATIC_THOUSANDS_SEPARATOR=','
  FW_EDITION_NAME="${EDITION_NAME}"
  FW_VER_MAJOR=${PLUS_VER_MAJOR}
  FW_VER_MINOR=${PLUS_VER_MINOR}
  FW_VER_PATCH=${PLUS_VER_PATCH}
  FW_VER_BETA=${FW_BETA})

# ---------------------------------------------------------------- flags
set(POLYPI_WARNING_FLAGS "-w" CACHE STRING "Warning flags for core/synth sources (list)")
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
target_compile_features(tracker_core PUBLIC cxx_std_20)
set_target_properties(tracker_core PROPERTIES CXX_EXTENSIONS ON) # gnu++20 like core/makefile

target_compile_options(tracker_core PRIVATE
  -fno-common -ffunction-sections -fdata-sections
  # makefiles force <cstdint> into every C++ TU; the prefix also supplies what newlib pulls in
  # implicitly and pre-empts dspinst.h (see compat/polypi_prefix.h)
  "SHELL:-include ${COMPAT_DIR}/polypi_prefix.h"
  $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
  # The firmware is warning-heavy and was written for arm-none-eabi-gcc; keep the build readable.
  # Audit builds override it, e.g. -DPOLYPI_WARNING_FLAGS="-Wshorten-64-to-32;-Wreturn-type".
  ${POLYPI_WARNING_FLAGS})
# util/3rdparty/enum_util.h probes enum values by converting them in a constant expression. clang 16-19
# report an out-of-range value as an error that -w does not silence, where newer clang (Homebrew's) lets the
# patched header's requires-check reject it. Turned off, the value is rejected by its name ("(E)5") instead.
# Ubuntu 24.04's clang 18 builds the CI packages (.github/workflows/packages.yml).
include(CheckCXXCompilerFlag)
check_cxx_compiler_flag(-Wno-enum-constexpr-conversion POLYPI_HAVE_WNO_ENUM_CONSTEXPR_CONVERSION)
if(POLYPI_HAVE_WNO_ENUM_CONSTEXPR_CONVERSION)
  target_compile_options(tracker_core PUBLIC $<$<COMPILE_LANGUAGE:CXX>:-Wno-enum-constexpr-conversion>)
endif()
# synth/makefile builds with -ffast-math (affects DSP results). Its -fsingle-precision-constant is
# GCC-only; clang has no equivalent, so float literals in synth/ stay double (only slower, not different
# where the code already uses `f` suffixes).
set_source_files_properties(${SYNTH_SOURCES} PROPERTIES COMPILE_OPTIONS "-ffast-math;-fno-math-errno")


# The firmware's LOG()/LOGF() (core/source/log.h) go to the PolyPI log (src/platform/HardwareGlue.cpp).
option(POLYPI_CORE_LOG "Compile the firmware's LOG()/LOGF() messages in (ENABLE_LOG)" ON)
if(POLYPI_CORE_LOG)
  target_compile_definitions(tracker_core PRIVATE ENABLE_LOG=1)
endif()

# Shared with src/native (native synths/effects are compiled into tracker_core) and the tests.
set(TRACKER_ROOT "${TRACKER_ROOT}" PARENT_SCOPE)
set(COMPAT_DIR "${COMPAT_DIR}" PARENT_SCOPE)
set(POLYPI_SYNTH_INCLUDES "${_synth_includes}" PARENT_SCOPE)
