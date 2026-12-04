# Native synth engines and Sample Editor effects, compiled into tracker_core. Source properties are set
# with TARGET_DIRECTORY tracker_core: the target lives in src/core, and source properties are per directory.
# .psyn synths and .ptfx Sample Editor effects are Cortex-M machine code loaded from the card. On the Pi the
# open-source ones are compiled into tracker_core; patches 0007/0008 route the loaders to them.
# Synths: synth-plugin-sdk/engines/*.cpp, built like synth/ (same includes, defines and -ffast-math, so they
# see the same polysynth headers as the host). The SDK bridge's bare-metal runtime is disabled under
# PLATFORM_RPI (patch 0007); each engine's psyn_plugin_entry gets its own name.
set(POLYPI_PSYN_ENGINES chip oxide) # registered in NativeSynths.cpp
set(_native_synth_sources "${CMAKE_CURRENT_SOURCE_DIR}/NativeSynths.cpp")
foreach(_eng IN LISTS POLYPI_PSYN_ENGINES)
  set(_src "${TRACKER_ROOT}/synth-plugin-sdk/engines/${_eng}.cpp")
  list(APPEND _native_synth_sources "${_src}")
  # PRODUCT_WAVE as in the SDK Makefile: the engines implement CustomSynthVoice's 2-argument render of that
  # configuration (it only selects that template variant and synth/config's FEATURE_SEQUENCER, which only
  # PatchImpl uses).
  set_source_files_properties("${_src}" TARGET_DIRECTORY tracker_core PROPERTIES
    COMPILE_DEFINITIONS "psyn_plugin_entry=polypi_psyn_entry_${_eng};PRODUCT_WAVE=1")
endforeach()
set_source_files_properties(${_native_synth_sources} TARGET_DIRECTORY tracker_core PROPERTIES
  INCLUDE_DIRECTORIES "${POLYPI_SYNTH_INCLUDES}" COMPILE_OPTIONS "-ffast-math;-fno-math-errno")
# Effects: each editor-fx-sdk/effects/<id>.c is wrapped (effect_wrapper.c.in) so its four exported
# symbols get a polypi_fx_<id>_ prefix; name/author/flags/scratch come from its // PTFX_* header comments.
file(GLOB _fx_sources CONFIGURE_DEPENDS "${TRACKER_ROOT}/editor-fx-sdk/effects/*.c")
list(SORT _fx_sources)
set(_fx_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/native_effects")
set(_fx_list "")
set(_native_fx_sources "${CMAKE_CURRENT_SOURCE_DIR}/NativeEffects.cpp")
set(_fx_flag_EFFECT 0)
set(_fx_flag_GENERATOR 1)
set(_fx_flag_STEREO 2)
set(_fx_flag_WAVETABLE 4)
set(_fx_flag_CONVERT_TO_MONO 8)
set(_fx_flag_IMX_ONLY 16)
foreach(_fx IN LISTS _fx_sources)
  get_filename_component(FX_ID "${_fx}" NAME_WE)
  set(FX_SOURCE "${_fx}")
  file(STRINGS "${_fx}" _fx_meta REGEX "^//[ \t]*PTFX_[A-Z]+[ \t]*:")
  set(FX_NAME "${FX_ID}")
  set(FX_AUTHOR "")
  set(FX_FLAGS 0)
  set(FX_SCRATCH 0)
  foreach(_m IN LISTS _fx_meta)
    string(REGEX MATCH "^//[ \t]*PTFX_([A-Z]+)[ \t]*:[ \t]*(.*)$" _ "${_m}")
    set(_key "${CMAKE_MATCH_1}")
    string(STRIP "${CMAKE_MATCH_2}" _val)
    string(REPLACE "\"" "" _val "${_val}")
    if(_key STREQUAL "NAME")
      set(FX_NAME "${_val}")
    elseif(_key STREQUAL "AUTHOR")
      set(FX_AUTHOR "${_val}")
    elseif(_key STREQUAL "SCRATCH")
      set(FX_SCRATCH "${_val}u")
    elseif(_key STREQUAL "FLAGS")
      string(REPLACE "|" "," _val "${_val}")
      string(REPLACE "," ";" _parts "${_val}")
      set(_bits 0)
      foreach(_p IN LISTS _parts)
        string(STRIP "${_p}" _p)
        string(TOUPPER "${_p}" _p)
        if(DEFINED _fx_flag_${_p})
          math(EXPR _bits "${_bits} | ${_fx_flag_${_p}}")
        endif()
      endforeach()
      set(FX_FLAGS ${_bits})
    endif()
  endforeach()
  configure_file("${CMAKE_CURRENT_SOURCE_DIR}/effect_wrapper.c.in" "${_fx_gen_dir}/fx_${FX_ID}.c" @ONLY)
  list(APPEND _native_fx_sources "${_fx_gen_dir}/fx_${FX_ID}.c")
  string(APPEND _fx_list "POLYPI_FX(${FX_ID})\n")
endforeach()
file(CONFIGURE OUTPUT "${_fx_gen_dir}/native_effects_list.inc" CONTENT "${_fx_list}" @ONLY)
set_source_files_properties(${_native_fx_sources} TARGET_DIRECTORY tracker_core PROPERTIES INCLUDE_DIRECTORIES
  "${CMAKE_CURRENT_SOURCE_DIR};${TRACKER_ROOT}/editor-fx-sdk;${_fx_gen_dir}")
target_sources(tracker_core PRIVATE ${_native_synth_sources} ${_native_fx_sources})

