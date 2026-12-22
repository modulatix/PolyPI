# Synth engines and Sample Editor effects as plugin files (docs/plugins.md): the loader, compiled into tracker_core,
# whose PsynLoader and PtfxLoader call it (patches 0007, 0008), and the files themselves, built by the authors' own
# tool, sdk/build_plugin.sh, with the SDK that the packages carry. They land in build/<preset>/plugins; the program
# puts them on the card.
set(_loader_sources EffectPlugins.cpp PluginFile.cpp PluginModule.cpp SynthPlugins.cpp)
list(TRANSFORM _loader_sources PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
set_source_files_properties(${_loader_sources} TARGET_DIRECTORY tracker_core PROPERTIES
  INCLUDE_DIRECTORIES "${POLYPI_SYNTH_INCLUDES};${CMAKE_SOURCE_DIR}/src;${CMAKE_SOURCE_DIR}/sdk/include")
# The firmware's Platform.h and, before core's older copy of it, the effect SDK's tracker_plugin.h (PluginParam).
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/EffectPlugins.cpp" TARGET_DIRECTORY tracker_core PROPERTIES
  INCLUDE_DIRECTORIES "${TRACKER_ROOT}/editor-fx-sdk;${TRACKER_ROOT}/core/include;${TRACKER_ROOT}/core/source;${COMPAT_DIR};${TRACKER_ROOT}/core/config;${CMAKE_SOURCE_DIR}/src;${CMAKE_SOURCE_DIR}/sdk/include")
target_sources(tracker_core PRIVATE ${_loader_sources})
target_link_libraries(tracker_core PUBLIC ${CMAKE_DL_LIBS})

# ---------------------------------------------------------------- the SDK (scripts/make_plugin_sdk.sh)
set(PLUGIN_SDK_DIR "${CMAKE_BINARY_DIR}/sdk")
file(GLOB_RECURSE _sdk_sources CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/sdk/*")
set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             ${_sdk_sources} "${CMAKE_SOURCE_DIR}/scripts/make_plugin_sdk.sh")
execute_process(COMMAND bash "${CMAKE_SOURCE_DIR}/scripts/make_plugin_sdk.sh" "${PLUGIN_SDK_DIR}" "${TRACKER_ROOT}"
                RESULT_VARIABLE _sdk_rc OUTPUT_VARIABLE _sdk_out ERROR_VARIABLE _sdk_out)
if(NOT _sdk_rc EQUAL 0)
  message(FATAL_ERROR "Putting the plugin SDK together failed:\n${_sdk_out}")
endif()
file(GLOB_RECURSE _sdk_files "${PLUGIN_SDK_DIR}/*")

# ---------------------------------------------------------------- the platform and its compiler
if(APPLE)
  set(PLUGIN_PLATFORM macos)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
  set(PLUGIN_PLATFORM arm64)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")
  set(PLUGIN_PLATFORM armhf)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64)$")
  set(PLUGIN_PLATFORM x86_64)
else()
  set(PLUGIN_PLATFORM i686)
endif()
set(_cc "${CMAKE_C_COMPILER}")
set(_cxx "${CMAKE_CXX_COMPILER}")
if(CMAKE_CROSSCOMPILING)
  # clang + lld + sysroot (cmake/rpi-common.cmake) as commands of one word, which build_plugin.sh takes in CC and CXX.
  foreach(_l c cxx)
    string(TOUPPER ${_l} _L)
    set(_${_l}_wrapper "${CMAKE_BINARY_DIR}/plugin-${_l}")
    file(CONFIGURE OUTPUT "${_${_l}_wrapper}" CONTENT "#!/bin/sh
exec \"${CMAKE_${_L}_COMPILER}\" --target=${RPI_TRIPLE} \"--sysroot=${CMAKE_SYSROOT}\" \"-fuse-ld=${RPI_LLD}\" --rtlib=libgcc --unwindlib=libgcc -Wno-unused-command-line-argument \"$@\"
" @ONLY)
    file(CHMOD "${_${_l}_wrapper}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ WORLD_READ)
  endforeach()
  set(_cc "${_c_wrapper}")
  set(_cxx "${_cxx_wrapper}")
endif()

# ---------------------------------------------------------------- the plugin files
set(PLUGIN_DIR "${CMAKE_BINARY_DIR}/plugins")
set(_plugin_files "")
function(polypi_plugin file source) # file: what build_plugin.sh makes of source; then: what else it depends on
  add_custom_command(OUTPUT "${PLUGIN_DIR}/${file}"
    COMMAND "${CMAKE_COMMAND}" -E env "CC=${_cc}" "CXX=${_cxx}"
            bash "${PLUGIN_SDK_DIR}/build_plugin.sh" --bundled --platform ${PLUGIN_PLATFORM} --out "${PLUGIN_DIR}" "${source}"
    DEPENDS ${_sdk_files} ${ARGN}
    COMMENT "Plugin ${file}"
    VERBATIM)
  set(_plugin_files ${_plugin_files} "${PLUGIN_DIR}/${file}" PARENT_SCOPE)
endfunction()

polypi_plugin(CHIP.${PLUGIN_PLATFORM}.synth "${PLUGIN_SDK_DIR}/synths/chip")
polypi_plugin(OXIDE.${PLUGIN_PLATFORM}.synth "${PLUGIN_SDK_DIR}/synths/oxide")
file(GLOB _effects CONFIGURE_DEPENDS "${PLUGIN_SDK_DIR}/tracker-ce/editor-fx-sdk/effects/*.c")
foreach(_fx IN LISTS _effects)
  get_filename_component(_id "${_fx}" NAME_WE)
  polypi_plugin(${_id}.${PLUGIN_PLATFORM}.effect "${_fx}")
endforeach()
set(POLYPI_EXTRA_SYNTHS "" CACHE STRING "Folders of more synths to build along with PolyPI's own (each with a psyn.conf)")
foreach(_dir IN LISTS POLYPI_EXTRA_SYNTHS)
  get_filename_component(_dir "${_dir}" ABSOLUTE)
  if(NOT EXISTS "${_dir}/psyn.conf")
    message(FATAL_ERROR "POLYPI_EXTRA_SYNTHS: no psyn.conf in ${_dir}")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_dir}/psyn.conf")
  file(STRINGS "${_dir}/psyn.conf" _code REGEX "^CODE_NAME[ \t]*=")
  string(REGEX REPLACE "^CODE_NAME[ \t]*=[ \t]*([^ \t]*).*$" "\\1" _code "${_code}")
  if(_code STREQUAL "" OR "${PLUGIN_DIR}/${_code}.${PLUGIN_PLATFORM}.synth" IN_LIST _plugin_files)
    message(FATAL_ERROR "POLYPI_EXTRA_SYNTHS: ${_dir}/psyn.conf: CODE_NAME '${_code}' missing or already used")
  endif()
  file(GLOB_RECURSE _own CONFIGURE_DEPENDS "${_dir}/*.c" "${_dir}/*.cpp" "${_dir}/*.h" "${_dir}/*.hpp")
  polypi_plugin(${_code}.${PLUGIN_PLATFORM}.synth "${_dir}" "${_dir}/psyn.conf" ${_own})
  message(STATUS "PolyPI: synth ${_code} (${_dir})")
endforeach()

# The SDK's example, as its author would build it: for the tests, not one of PolyPI's plugins.
if(POLYPI_BUILD_TESTS)
  set(TEST_PLUGIN_DIR "${CMAKE_BINARY_DIR}/test-plugins")
  add_custom_command(OUTPUT "${TEST_PLUGIN_DIR}/SINE.${PLUGIN_PLATFORM}.synth"
    COMMAND "${CMAKE_COMMAND}" -E env "CC=${_cc}" "CXX=${_cxx}" bash "${PLUGIN_SDK_DIR}/build_plugin.sh"
            --platform ${PLUGIN_PLATFORM} --out "${TEST_PLUGIN_DIR}" "${PLUGIN_SDK_DIR}/synths/simple_sine"
    DEPENDS ${_sdk_files}
    COMMENT "Plugin SINE.${PLUGIN_PLATFORM}.synth (tests)"
    VERBATIM)
  add_custom_target(test_plugins ALL DEPENDS "${TEST_PLUGIN_DIR}/SINE.${PLUGIN_PLATFORM}.synth")
endif()

# Files of an earlier configuration would still be put on the card.
file(GLOB _old "${PLUGIN_DIR}/*")
list(REMOVE_ITEM _old ${_plugin_files})
if(_old)
  file(REMOVE ${_old})
endif()
add_custom_target(plugins ALL DEPENDS ${_plugin_files})
