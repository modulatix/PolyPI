# PolyPI sources. Include root is src/: #include "midi/MidiRouter.h".
#
#   core/      the Polyend firmware as the static library tracker_core (+ compat/ shims, support/)
#   native/    open-source Sample Editor effects, compiled into tracker_core
#   plugins/   synth engines as plugin files: the loader, and the build of the files PolyPI comes with
#   ft81x/     software FT81x screen chip (library, no SDL, no firmware code)
#   platform/ storage/ audio/ midi/ input/ config/   polypi_platform: Platform.h for Linux/macOS, no SDL
#   frontend/  everything on SDL3: window/KMSDRM, audio device, keyboard, overlays, port menu
#   app/       main(): options, configuration, boot and the main loop
add_subdirectory(core)
add_subdirectory(native)
add_subdirectory(plugins)
add_subdirectory(ft81x)

# ---------------------------------------------------------------- polypi_platform (no SDL; used by the tests)
add_library(polypi_platform STATIC
  audio/AlsaCards.cpp
  audio/AudioFiles.cpp
  audio/AudioRenderer.cpp
  audio/NullAudio.cpp
  config/IniFile.cpp
  config/PortConfig.cpp
  input/InputDevices.cpp
  input/KeyboardInput.cpp
  input/Keymap.cpp
  midi/MidiAlsa.cpp
  midi/MidiCoreMidi.cpp
  midi/MidiPorts.cpp
  midi/MidiRouter.cpp
  midi/MidiTime.cpp
  midi/MidiVirtual.cpp
  native/NativePlugins.cpp
  platform/ConfigManagerImpl.cpp
  platform/CrcCalculatorImpl.cpp
  platform/HardwareGlue.cpp
  platform/Log.cpp
  platform/PlatformImpl.cpp
  platform/Sgtl5000Impl.cpp
  platform/TimerImpl.cpp
  plugins/BundledPlugins.cpp
  storage/CardSeed.cpp
  storage/FileSystemImpl.cpp)
target_include_directories(polypi_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(polypi_platform PUBLIC POLYPI_BUILD_ID="polypi-${POLYPI_GIT_ID}")
target_compile_options(polypi_platform PRIVATE -Wall -Wextra -Wno-unused-parameter
                       $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)
# tracker_core's interface: firmware headers (Platform.h, Tracker.h…) and the PLATFORM_* defines.
target_link_libraries(polypi_platform PUBLIC tracker_core ft81x Threads::Threads)
add_dependencies(polypi_platform plugins) # whoever runs the firmware needs them next to the program
# MIDI through the ALSA sequencer on Linux (libasound from the sysroot when cross-compiling).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  find_package(ALSA REQUIRED)
  target_compile_definitions(polypi_platform PRIVATE POLYPI_HAVE_ALSA=1)
  target_link_libraries(polypi_platform PUBLIC ALSA::ALSA)
elseif(APPLE)
  target_link_libraries(polypi_platform PUBLIC "-framework CoreMIDI" "-framework CoreFoundation")
endif()

# ---------------------------------------------------------------- polypi (the application, SDL3)
# Host: SDL3 from Homebrew (or the system). Pi: build/deps/sdl3/<arch> from scripts/build_sdl3.sh, found
# through the toolchain's CMAKE_FIND_ROOT_PATH.
find_package(SDL3 REQUIRED CONFIG COMPONENTS SDL3-shared)
message(STATUS "SDL3 ${SDL3_VERSION}: ${SDL3_DIR}")
if(SDL3_VERSION VERSION_LESS 3.4.0)
  message(FATAL_ERROR "SDL 3.4.0+ needed (SDL_SCALEMODE_PIXELART, SDL_SavePNG)")
endif()

add_executable(polypi
  app/AudioOutput.cpp
  app/LoopStats.cpp
  app/Options.cpp
  app/Startup.cpp
  app/main.cpp
  frontend/KeyEventFlags.cpp
  frontend/KeyScript.cpp
  frontend/SdlAudio.cpp
  frontend/SdlInput.cpp
  frontend/SdlInputOverlay.cpp
  frontend/SdlVideo.cpp
  frontend/menu/MidiMenuPage.cpp
  frontend/menu/PortMenu.cpp
  frontend/menu/PortMenuDialogs.cpp
  frontend/menu/PortMenuWidgets.cpp
  frontend/menu/PortMenuPages.cpp)
target_compile_options(polypi PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
target_link_libraries(polypi PRIVATE polypi_platform tracker_core SDL3::SDL3-shared)
if(APPLE)
  # KeyEventFlags reads the current NSEvent through the Objective-C runtime.
  target_link_libraries(polypi PRIVATE objc)
endif()
if(CMAKE_CROSSCOMPILING)
  # On the Pi: libSDL3.so.0 next to the binary or in ./lib (deployed by scripts/deploy_pi.sh), else the system.
  set_target_properties(polypi PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "\$ORIGIN;\$ORIGIN/lib")
endif()
if(NOT APPLE)
  # Unused firmware code stays out of the binary (sources are built with -ffunction/-fdata-sections).
  target_link_options(polypi PRIVATE -Wl,--gc-sections)
else()
  target_link_options(polypi PRIVATE -Wl,-dead_strip)
endif()

# ---------------------------------------------------------------- PolyPI.app (macOS)
# cmake --build --preset host --target macos_app  ->  build/host/PolyPI.app (scripts/make_macos_app.sh)
if(APPLE)
  add_custom_target(macos_app
    COMMAND bash "${CMAKE_SOURCE_DIR}/scripts/make_macos_app.sh" "$<TARGET_FILE:polypi>" "${CMAKE_BINARY_DIR}"
            "${PROJECT_VERSION}"
    DEPENDS polypi
    COMMENT "Packing PolyPI.app"
    VERBATIM)
endif()
