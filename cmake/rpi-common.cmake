# Shared logic for the cross toolchains (clang + lld + Debian bookworm sysroot), on macOS or Linux: the
# Raspberry Pi (rpi-armhf, rpi-arm64) and the Linux PC (linux-x86_64, linux-i686).
# Expects RPI_TRIPLE, RPI_ARCH_FLAGS, RPI_SYSROOT_NAME, CMAKE_SYSTEM_PROCESSOR to be set; RPI_EXTRA_LINK_FLAGS is optional.
set(CMAKE_SYSTEM_NAME Linux)

set(RPI_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
get_filename_component(RPI_ROOT "${RPI_ROOT}" ABSOLUTE)
if(NOT DEFINED RPI_SYSROOT)
  set(RPI_SYSROOT "${RPI_ROOT}/build/deps/sysroots/${RPI_SYSROOT_NAME}")
endif()
if(NOT EXISTS "${RPI_SYSROOT}/usr/include")
  message(FATAL_ERROR "Sysroot not found: ${RPI_SYSROOT}\nRun: scripts/build_sdl3.sh ${RPI_SYSROOT_NAME_ARCH}  (makes the sysroot and the cross-built SDL3)")
endif()

# LLVM: clang + lld + llvm-ar/ranlib/strip. Looked up in $POLYPI_LLVM_DIR, Homebrew's llvm/lld (macOS:
# brew install llvm lld), then PATH under the plain or versioned names of a Linux distribution
# (apt install clang lld llvm: /usr/bin/clang, or clang-18 with llvm-ar-18...).
set(_rpi_llvm_dirs $ENV{POLYPI_LLVM_DIR} /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin
                   /opt/homebrew/opt/lld/bin /usr/local/opt/lld/bin)
set(_rpi_llvm_versions 22 21 20 19 18 17 16 15)
macro(rpi_find_llvm var tool)
  find_program(${var} ${tool} PATHS ${_rpi_llvm_dirs} NO_DEFAULT_PATH)
  if(NOT ${var})
    set(_names ${tool})
    foreach(_v ${_rpi_llvm_versions})
      list(APPEND _names ${tool}-${_v})
    endforeach()
    find_program(${var} NAMES ${_names} NAMES_PER_DIR)
  endif()
endmacro()
rpi_find_llvm(RPI_CLANG clang)
rpi_find_llvm(RPI_CLANGXX clang++)
rpi_find_llvm(RPI_LLVM_AR llvm-ar)
rpi_find_llvm(RPI_LLVM_RANLIB llvm-ranlib)
rpi_find_llvm(RPI_LLVM_STRIP llvm-strip)
rpi_find_llvm(RPI_LLD ld.lld)
if(NOT RPI_CLANG OR NOT RPI_CLANGXX OR NOT RPI_LLD OR NOT RPI_LLVM_AR)
  message(FATAL_ERROR "Need clang, lld and the LLVM tools: brew install llvm lld (macOS), apt install clang lld llvm "
                      "(Debian/Ubuntu), or POLYPI_LLVM_DIR=<dir with clang>")
endif()

set(CMAKE_C_COMPILER   "${RPI_CLANG}")
set(CMAKE_CXX_COMPILER "${RPI_CLANGXX}")
set(CMAKE_AR     "${RPI_LLVM_AR}"     CACHE FILEPATH "")
set(CMAKE_RANLIB "${RPI_LLVM_RANLIB}" CACHE FILEPATH "")
set(CMAKE_STRIP  "${RPI_LLVM_STRIP}"  CACHE FILEPATH "")
set(CMAKE_C_COMPILER_TARGET   ${RPI_TRIPLE})
set(CMAKE_CXX_COMPILER_TARGET ${RPI_TRIPLE})
set(CMAKE_ASM_COMPILER_TARGET ${RPI_TRIPLE})
set(CMAKE_SYSROOT "${RPI_SYSROOT}")

set(CMAKE_C_FLAGS_INIT   "${RPI_ARCH_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${RPI_ARCH_FLAGS}")
set(_ld "-fuse-ld=${RPI_LLD} --rtlib=libgcc --unwindlib=libgcc ${RPI_EXTRA_LINK_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS_INIT    "${_ld}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_ld}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_ld}")

# Sysroot + our own cross-built libs (build/deps/sdl3/<arch>, e.g. SDL3) + anything passed with -DCMAKE_FIND_ROOT_PATH
list(APPEND CMAKE_FIND_ROOT_PATH "${RPI_SYSROOT}" "${RPI_ROOT}/build/deps/sdl3/${RPI_SYSROOT_NAME_ARCH}")
list(REMOVE_DUPLICATES CMAKE_FIND_ROOT_PATH)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# pkg-config must look only inside the sysroot
set(ENV{PKG_CONFIG_SYSROOT_DIR} "${RPI_SYSROOT}")
set(ENV{PKG_CONFIG_LIBDIR} "${RPI_SYSROOT}/usr/lib/${RPI_MULTIARCH}/pkgconfig:${RPI_SYSROOT}/usr/share/pkgconfig")
set(ENV{PKG_CONFIG_PATH} "")
