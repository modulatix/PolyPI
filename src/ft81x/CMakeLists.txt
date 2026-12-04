# Software FT81x (the Tracker's screen chip): renders the firmware's display lists and coprocessor commands
# into an RGBA framebuffer. Depends on no SDL and on nothing of the firmware but the DisplayDriver interface
# header (TRACKER_CE_DIR/core/include). Tests and benchmark: tests/ft81x.
add_library(ft81x STATIC
  src/Chip.cpp
  src/Coprocessor.cpp
  src/DisplayDriverFt81x.cpp
  src/ImageDecode.cpp
  src/Renderer.cpp
  src/RomFonts.cpp)
target_compile_features(ft81x PUBLIC cxx_std_20)
target_include_directories(ft81x PUBLIC include "${TRACKER_CE_DIR}/core/include")
target_compile_options(ft81x PRIVATE -Wall -fno-exceptions -fno-rtti)
target_link_libraries(ft81x PUBLIC Threads::Threads)
