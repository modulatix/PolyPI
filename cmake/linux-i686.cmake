# A Linux PC, 32-bit x86 (i686): a 32-bit distribution (Debian 12 i386...) or 32-bit libraries on a 64-bit one.
# The same clang + lld + Debian bookworm sysroot as the Pi builds (rpi-common.cmake).
set(CMAKE_SYSTEM_PROCESSOR i686)
set(RPI_TRIPLE i686-linux-gnu)
set(RPI_MULTIARCH i386-linux-gnu)
set(RPI_SYSROOT_NAME bookworm-i386)
set(RPI_SYSROOT_NAME_ARCH i386)
# SSE2 (Pentium 4, Athlon 64 and later) and SSE arithmetic instead of the x87: the DSP gives the same results
# as on the other builds (no 80-bit intermediates) and runs much faster. Every CPU fast enough for PolyPI has it.
set(RPI_ARCH_FLAGS "-march=pentium4 -mtune=generic -mfpmath=sse")
# libstdc++ linked in: the program then needs glibc 2.34+ and no GLIBCXX_3.4.30 (GCC 12), so it runs on
# distributions with an older C++ library than Debian 12's. libgcc_s stays shared (every system has it): bookworm's
# static unwinder would ask for glibc 2.35 (_dl_find_object).
set(RPI_EXTRA_LINK_FLAGS "-static-libstdc++")
include("${CMAKE_CURRENT_LIST_DIR}/rpi-common.cmake")
