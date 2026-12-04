#ifndef FT81X_TESTS_SCENES_H_
#define FT81X_TESTS_SCENES_H_

// Reference display lists for the tests and the benchmark. The UI scenes are
// built the way the firmware builds its frames: with its display-list
// builder (core/libs/FT812/DisplayList.cpp), its fonts and its images,
// loaded into the chip through DisplayDriverFt81x as cDisplay does.

#include "ft81x/DisplayDriverFt81x.h"
#include "ft81x/Emulator.h"

#include <stdint.h>

#include <string>
#include <vector>

namespace scenes
{
// RAM_G addresses the firmware uses.
constexpr uint32_t kLogoAddress = 80000;
constexpr uint32_t kPlayIconAddress = 110000;
constexpr uint32_t kBatteryAddress = 111500;

struct UiFont
{
    uint32_t address;
    uint32_t size;
    uint8_t handle;
    uint8_t format;
    uint8_t stride;
    uint8_t width;
    uint8_t height;
    uint8_t metrics[256];
};

class Board
{
  public:
    Board();

    ft81x::Emulator chip;
    DisplayDriverFt81x driver;
    UiFont fonts[5];

    // Loads fonts and bitmaps like cDisplay::begin and binds the font
    // handles with a frame of their own.
    void loadUi();
    // Sends a list to RAM_DL and swaps it in, as cDisplay::showScreen does.
    void show(const std::vector<uint32_t>& list);
};

struct Scene
{
    std::string name;
    std::vector<uint32_t> list; // ends with DISPLAY
};

// Scenes from the UI (need Board::loadUi()).
Scene startScreen();
Scene batteryScreen();
Scene patternScreen();
Scene textScreen();
// Scenes of the display-list language.
Scene primitives();
Scene bitmapFormats(ft81x::Emulator& chip); // writes its bitmaps to RAM_G
Scene blending();

std::vector<Scene> uiScenes();
} // namespace scenes

#endif
