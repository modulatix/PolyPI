# PolyPI tests.
#   unit/   C++ test programs (ctest runs the self-contained ones; the others take a card directory and are
#           driven by scripts/*_check.sh)
#   keys/   key scripts for the scripted keyboard checks (polypi --keys, scripts/pi_keys.py on the Pi)
#   ft81x/  FT81x renderer tests (reference PNGs) and benchmark
#   tools/  helper programs for checks on the Pi
#   plugins/  modules only the tests load
set(POLYPI_COMPAT_DIR "${CMAKE_SOURCE_DIR}/src/core/compat")

function(polypi_test name)
  add_executable(${name} ${ARGN})
  target_compile_options(${name} PRIVATE -fno-exceptions -fno-rtti)
  target_link_libraries(${name} PRIVATE polypi_platform tracker_core)
endfunction()

polypi_test(polypi_platform_tests unit/PlatformTests.cpp)
add_test(NAME polypi_platform_tests COMMAND polypi_platform_tests)
polypi_test(polypi_input_tests unit/InputTests.cpp)
add_test(NAME polypi_input_tests COMMAND polypi_input_tests)
polypi_test(polypi_fs_tests unit/FileSystemTests.cpp)
add_test(NAME polypi_fs_tests COMMAND polypi_fs_tests)
# polypi_project_test <card dir>: create, save and reopen a project with the firmware.
polypi_test(polypi_project_test unit/ProjectTest.cpp)
# polypi_sample_order_test <card dir> [stock card dir]: which sample lands in which slot (multi-file import,
# a project copied out of order, the stock card's projects). ctest runs it on a fresh card, without a stock card.
polypi_test(polypi_sample_order_test unit/SampleOrderTest.cpp)
add_test(NAME polypi_sample_order_test
         COMMAND sh -c "rm -rf \"$1\" && \"$2\" \"$1\" >/dev/null && \"$3\" \"$1\"" sh
                 ${CMAKE_CURRENT_BINARY_DIR}/sample-order-card ${CMAKE_SOURCE_DIR}/scripts/fill_sd.sh
                 $<TARGET_FILE:polypi_sample_order_test>)
# The same on a real FAT file system (a disk image macOS mounts; skipped when it cannot be made).
if(APPLE)
  add_test(NAME polypi_fat_card_check
           COMMAND ${CMAKE_SOURCE_DIR}/scripts/fat_card_check.sh --build $<TARGET_FILE_DIR:polypi_sample_order_test>)
  set_tests_properties(polypi_fat_card_check PROPERTIES SKIP_RETURN_CODE 77)
endif()
# polypi_audio_test <card dir> <out dir>: the audio pipeline with the firmware (scripts/audio_check.sh).
polypi_test(polypi_audio_test unit/AudioTest.cpp)
# polypi_midi_test --unit (ctest) or <card dir> <out dir> with the firmware (scripts/midi_check.sh).
polypi_test(polypi_midi_test unit/MidiTest.cpp)
add_test(NAME polypi_midi_unit COMMAND polypi_midi_test --unit)
# polypi_coremidi_test: the CoreMIDI backend against real CoreMIDI, with made-up virtual devices (macOS).
if(APPLE)
  polypi_test(polypi_coremidi_test unit/CoreMidiTest.cpp)
  add_test(NAME polypi_coremidi_test COMMAND polypi_coremidi_test)
endif()
# polypi_plugins_test <card dir> <out dir>: PolyPI's own synths and effects (scripts/plugins_check.sh).
polypi_test(polypi_plugins_test unit/PluginsTest.cpp unit/PluginTestSupport.cpp)
# polypi_synth_files_test <card dir> <out dir> <dir with the test plugins> [--reopen]: a user's synths on the
# card: added, replaced, damaged, for another platform, built with an older SDK, gone. Two runs, because the firmware keeps an engine until
# it restarts.
polypi_test(polypi_synth_files_test unit/SynthFilesTest.cpp unit/PluginTestSupport.cpp)
foreach(_t polypi_plugins_test polypi_synth_files_test)
  target_compile_options(${_t} PRIVATE "SHELL:-include ${POLYPI_COMPAT_DIR}/polypi_prefix.h") # Synth.h (tiny::optional)
endforeach()
add_library(older_synth MODULE plugins/older_synth.c)
target_include_directories(older_synth PRIVATE "${CMAKE_SOURCE_DIR}/sdk/include" "${TRACKER_CE_DIR}/synth-plugin-sdk/include")
set_target_properties(older_synth PROPERTIES PREFIX "" SUFFIX .module C_VISIBILITY_PRESET hidden
                      LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-plugins")
add_dependencies(polypi_synth_files_test test_plugins older_synth)
add_test(NAME polypi_synth_files_test
         COMMAND sh -c "rm -rf \"$1\" && \"$2\" \"$1/sd\" >/dev/null && \"$3\" \"$1/sd\" \"$1/out\" \"$4\" && \"$3\" \"$1/sd\" \"$1/out\" \"$4\" --reopen"
                 sh ${CMAKE_CURRENT_BINARY_DIR}/synth-files ${CMAKE_SOURCE_DIR}/scripts/fill_sd.sh
                 $<TARGET_FILE:polypi_synth_files_test> ${CMAKE_BINARY_DIR}/test-plugins)
# polypi_plugin_file_tests: the plugin file format and what is put on the card, without the firmware running.
polypi_test(polypi_plugin_file_tests unit/PluginFileTests.cpp)
add_test(NAME polypi_plugin_file_tests COMMAND polypi_plugin_file_tests ${CMAKE_BINARY_DIR}/plugins)

# ---------------------------------------------------------------- ft81x
# Drawn with the firmware's own display-list builder, fonts and images, compiled from the Tracker sources.
set(_ui "${TRACKER_CE_DIR}/core/libs")
add_library(ft81x_tracker_ui STATIC
  "${_ui}/FT812/DisplayList.cpp"
  "${_ui}/NewDisplay/CompressionRLE.cpp"
  "${_ui}/fonts/RobotoMono-Bold_17_L4.cpp"
  "${_ui}/fonts/RobotoMono-Light_14_L4.cpp"
  "${_ui}/fonts/RobotoMono-Light_17_L4.cpp"
  "${_ui}/fonts/RobotoMono-Regular_12_L4.cpp"
  "${_ui}/fonts/RobotoMono-Regular_14_L4.cpp"
  "${_ui}/images/poly_logo_160x172_L8.cpp")
target_include_directories(ft81x_tracker_ui PUBLIC
  "${_ui}" "${_ui}/FT812" "${_ui}/NewDisplay" "${_ui}/fonts" "${_ui}/images")
target_compile_features(ft81x_tracker_ui PUBLIC cxx_std_20)

add_executable(ft81x_tests ft81x/RenderTests.cpp ft81x/Scenes.cpp)
target_link_libraries(ft81x_tests PRIVATE ft81x ft81x_tracker_ui)
target_compile_definitions(ft81x_tests PRIVATE FT81X_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/ft81x/data")
add_test(NAME ft81x_tests COMMAND ft81x_tests "${CMAKE_CURRENT_BINARY_DIR}/ft81x-output")

add_executable(ft81x_bench ft81x/Bench.cpp ft81x/Scenes.cpp)
target_link_libraries(ft81x_bench PRIVATE ft81x ft81x_tracker_ui)

# ---------------------------------------------------------------- Pi helpers
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # Virtual keyboard for scripted checks on the Pi (scripts/pi_keys.py drives it over ssh).
  add_executable(polypi_uinput tools/polypi_uinput.c)
endif()
