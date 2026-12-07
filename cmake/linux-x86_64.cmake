# A Linux PC, 64-bit x86 (x86_64): Debian 12, Ubuntu 22.04, Fedora 36 and later (docs/linux.md).
# The same clang + lld + Debian bookworm sysroot as the Pi builds (rpi-common.cmake).
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(RPI_TRIPLE x86_64-linux-gnu)
set(RPI_MULTIARCH x86_64-linux-gnu)
set(RPI_SYSROOT_NAME bookworm-amd64)
set(RPI_SYSROOT_NAME_ARCH amd64)
# The x86-64 baseline (every 64-bit PC), tuned for current CPUs.
set(RPI_ARCH_FLAGS "-march=x86-64 -mtune=generic")
# libstdc++ linked in: the program then needs glibc 2.34+ and no GLIBCXX_3.4.30 (GCC 12), so it runs on
# distributions with an older C++ library than Debian 12's. libgcc_s stays shared (every system has it): bookworm's
# static unwinder would ask for glibc 2.35 (_dl_find_object).
set(RPI_EXTRA_LINK_FLAGS "-static-libstdc++")
include("${CMAKE_CURRENT_LIST_DIR}/rpi-common.cmake")
