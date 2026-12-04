#ifndef FT81X_EMULATOR_H_
#define FT81X_EMULATOR_H_

// A software stand-in for the FT812 graphics chip of the Tracker.
//
// It is not a cycle-exact model. It implements what the Tracker UI sends:
// the display-list language (primitives, bitmaps, blending, scissor,
// stencil, context stack, CALL/JUMP/MACRO) and the coprocessor commands the
// firmware uses (DLSTART/SWAP, TEXT, NUMBER, GRADIENT, SETBITMAP, memory
// commands, LOADIMAGE, GETPROPS, SNAPSHOT2, ...). Widgets such as buttons or
// gauges are parsed and skipped. The ROM fonts are substitutes generated from
// a public-domain 8x8 font, with the sizes of the real ones.
//
// The host talks to it like to the chip over SPI: memory reads and writes in
// the chip's address space. Writing REG_CMD_WRITE runs the coprocessor,
// writing REG_DLSWAP swaps the display lists and renders the new one into
// an 800x480 RGBA buffer.
//
// Not thread-safe: use it from one thread.

#include <stddef.h>
#include <stdint.h>

#include <memory>

namespace ft81x
{
constexpr int kWidth = 800;
constexpr int kHeight = 480;

// Memory map (FT81x).
constexpr uint32_t kRamG = 0x000000;
constexpr uint32_t kRamGSize = 1024 * 1024;
constexpr uint32_t kRomFont = 0x1E0000;
constexpr uint32_t kRomFontAddr = 0x2FFFFC;
constexpr uint32_t kRamDl = 0x300000;
constexpr uint32_t kRamDlSize = 8192;
constexpr uint32_t kRamReg = 0x302000;
constexpr uint32_t kRamCmd = 0x308000;
constexpr uint32_t kRamCmdSize = 4096;

namespace reg
{
constexpr uint32_t kId = 0x302000;
constexpr uint32_t kFrames = 0x302004;
constexpr uint32_t kClock = 0x302008;
constexpr uint32_t kFrequency = 0x30200C;
constexpr uint32_t kCpuReset = 0x302020;
constexpr uint32_t kHSize = 0x302034;
constexpr uint32_t kVSize = 0x302048;
constexpr uint32_t kDlSwap = 0x302054;
constexpr uint32_t kRotate = 0x302058;
constexpr uint32_t kTag = 0x30207C;
constexpr uint32_t kPwmHz = 0x3020D0;
constexpr uint32_t kPwmDuty = 0x3020D4;
constexpr uint32_t kMacro0 = 0x3020D8;
constexpr uint32_t kMacro1 = 0x3020DC;
constexpr uint32_t kCmdRead = 0x3020F8;
constexpr uint32_t kCmdWrite = 0x3020FC;
constexpr uint32_t kCmdDl = 0x302100;
constexpr uint32_t kCmdbSpace = 0x302574;
constexpr uint32_t kCmdbWrite = 0x302578;
} // namespace reg

struct Stats
{
    uint32_t swaps = 0;               // display lists shown
    uint32_t coprocessorCommands = 0; // commands executed
    uint32_t skippedCommands = 0;     // parsed, not drawn (widgets, video, ...)
    uint32_t faults = 0;              // unknown coprocessor commands
    uint32_t imagesDecoded = 0;
    uint32_t imageErrors = 0;
    double lastRenderMs = 0;          // time of the last render
    double totalRenderMs = 0;         // sum over all renders (average = total / renders)
    double maxRenderMs = 0;           // longest render since the start
    uint64_t renders = 0;
};

class Chip;

class Emulator
{
  public:
    Emulator();
    ~Emulator();
    Emulator(const Emulator&) = delete;
    Emulator& operator=(const Emulator&) = delete;

    // Power-on state: memory cleared, ROM fonts in place, registers reset.
    void reset();

    // Host access to the chip's address space. Writes to RAM_CMD go into the
    // command ring; they run when REG_CMD_WRITE (or REG_CMDB_WRITE) is written.
    void write(uint32_t address, const void* data, size_t size);
    void read(uint32_t address, void* data, size_t size);
    void write8(uint32_t address, uint8_t value);
    void write16(uint32_t address, uint16_t value);
    void write32(uint32_t address, uint32_t value);
    uint8_t read8(uint32_t address);
    uint16_t read16(uint32_t address);
    uint32_t read32(uint32_t address);

    // The picture of the list shown now. 800x480 pixels, 4 bytes each in the
    // order R, G, B, A (SDL_PIXELFORMAT_RGBA32). A is the chip's alpha
    // channel, not opacity: ignore it when showing the picture.
    const uint32_t* framebuffer() const;
    // Increments whenever the framebuffer changes.
    uint32_t frameNumber() const;
    // Backlight 0..128 (REG_PWM_DUTY) and REG_ROTATE as the firmware set them.
    uint8_t brightness();
    uint8_t rotation();

    // Renders with `count` threads (1..8), each drawing a band of rows.
    // Default 1. Worth it on a Raspberry Pi with its four cores.
    void setRenderThreads(int count);
    // Draws the shown list again (after bitmap memory changed, say).
    void render();
    // Draws a display list of the caller into `out` (800x480 RGBA) with the
    // chip's memory and bitmap handles. For tests and tools.
    void renderList(const uint32_t* words, uint32_t count, uint32_t* out);

    const Stats& stats() const;

  private:
    std::unique_ptr<Chip> chip;
};
} // namespace ft81x

#endif
