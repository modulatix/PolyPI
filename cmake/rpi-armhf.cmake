# Raspberry Pi 2/3/4/5/Zero 2 — 32-bit ARMv7-A hard-float (Raspberry Pi OS 32-bit)
set(CMAKE_SYSTEM_PROCESSOR armv7l)
set(RPI_TRIPLE arm-linux-gnueabihf)
set(RPI_MULTIARCH arm-linux-gnueabihf)
set(RPI_SYSROOT_NAME bookworm-armhf)
set(RPI_SYSROOT_NAME_ARCH armhf)
# Cortex-A7 baseline (Pi 2); runs on every later model too (A53/A72/A76 run ARMv7VE code in 32-bit mode).
# -mcpu=cortex-a7 rather than -march=armv7-a: hardware integer divide and A7 scheduling, ~5% faster
# screen emulation on a Pi 2 (T10, docs/pi-report.md).
set(RPI_ARCH_FLAGS "-mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -mthumb")
include("${CMAKE_CURRENT_LIST_DIR}/rpi-common.cmake")
