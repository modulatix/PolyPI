# PolyPI — Polyend Tracker CE as a Linux/SDL3 application for the Raspberry Pi (2 and later),
# with a native macOS build for development.
#
#   cmake --preset host        && cmake --build --preset host         # macOS, window
#   cmake --preset rpi-armhf   && cmake --build --preset rpi-armhf    # Pi, 32-bit OS
#   cmake --preset rpi-arm64   && cmake --build --preset rpi-arm64    # Pi, 64-bit OS
#   cmake --preset linux-x86_64 && cmake --build --preset linux-x86_64 # Linux PC (linux-i686: 32-bit)
#
# The Pi and PC presets need the sysroot and the cross-built SDL3 in build/deps: scripts/build_sdl3.sh.
cmake_minimum_required(VERSION 3.20)
project(polypi VERSION 0.3.0 LANGUAGES C CXX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON) # used by scripts/layout_audit.py

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()
option(POLYPI_BUILD_TESTS "Build the PolyPI tests" ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin") # build/<preset>/bin: polypi and the test programs

# ---------------------------------------------------------------- firmware sources
# external/tracker-ce is the upstream Polyend repository (git submodule, never modified). The build uses a
# copy of it with patches/*.patch applied, made at configure time in the build directory; CMake re-runs
# the step when a patch or the script changes.
set(POLYPI_UPSTREAM_DIR "${CMAKE_SOURCE_DIR}/external/tracker-ce")
if(NOT EXISTS "${POLYPI_UPSTREAM_DIR}/core/include/Platform.h")
  message(FATAL_ERROR "external/tracker-ce is empty. Run: git submodule update --init")
endif()
set(TRACKER_CE_DIR "${CMAKE_BINARY_DIR}/tracker-src")
file(GLOB POLYPI_PATCHES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/patches/*.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             ${POLYPI_PATCHES} "${CMAKE_SOURCE_DIR}/scripts/prepare_tracker.sh")
execute_process(COMMAND bash "${CMAKE_SOURCE_DIR}/scripts/prepare_tracker.sh" "${TRACKER_CE_DIR}"
                RESULT_VARIABLE _prep_rc OUTPUT_VARIABLE _prep_out ERROR_VARIABLE _prep_out)
if(NOT _prep_rc EQUAL 0)
  message(FATAL_ERROR "Preparing the firmware sources failed:\n${_prep_out}")
endif()
string(STRIP "${_prep_out}" _prep_out)
message(STATUS "${_prep_out}")

execute_process(COMMAND git -C "${CMAKE_SOURCE_DIR}" describe --tags --match "v[0-9]*" --always --dirty
                OUTPUT_VARIABLE POLYPI_GIT_ID OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT POLYPI_GIT_ID)
  set(POLYPI_GIT_ID "unknown")
endif()

find_package(Threads REQUIRED)

# 32-bit Linux (armhf, i686): 64-bit file offsets and inode numbers. Without them stat()/readdir() fail with
# EOVERFLOW on files over 2 GB and on file systems with 64-bit inode numbers (XFS, btrfs). time_t stays 32-bit:
# _TIME_BITS=64 would change the ALSA library's ABI (struct timespec in its API).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SIZEOF_VOID_P EQUAL 4)
  add_compile_definitions(_FILE_OFFSET_BITS=64)
endif()

if(APPLE)
  # Keep Spotlight out of the build tree: indexing fresh builds loads the machine and upsets timing checks.
  file(TOUCH "${CMAKE_BINARY_DIR}/.metadata_never_index")
endif()

add_subdirectory(src)
if(POLYPI_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
