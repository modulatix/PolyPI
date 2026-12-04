#ifndef FT81X_CHIP_H_
#define FT81X_CHIP_H_

#include "ft81x/Emulator.h"

#include "Coprocessor.h"

#include <stdint.h>

#include <memory>
#include <vector>

namespace ft81x
{
// Bitmap addresses are 22 bits wide; the whole range is backed by memory so
// that a fetch never needs a range check.
constexpr uint32_t kSpaceSize = 1u << 22;
constexpr uint32_t kSpaceMask = kSpaceSize - 1;
constexpr uint32_t kDlWords = kRamDlSize / 4;

struct BitmapHandle
{
    uint32_t source = 0;
    uint8_t format = 0;
    uint16_t stride = 0; // low 10 bits, from BITMAP_LAYOUT
    uint16_t layoutHeight = 0;
    uint8_t strideHigh = 0;
    uint8_t layoutHeightHigh = 0;
    uint8_t filter = 0;
    uint8_t wrapX = 0;
    uint8_t wrapY = 0;
    uint16_t width = 0; // low 9 bits, from BITMAP_SIZE
    uint16_t height = 0;
    uint8_t widthHigh = 0;
    uint8_t heightHigh = 0;

    uint32_t fullStride() const { return ((uint32_t)strideHigh << 10) | stride; }
    uint32_t fullLayoutHeight() const { return ((uint32_t)layoutHeightHigh << 9) | layoutHeight; }
    uint32_t fullWidth() const
    {
        uint32_t w = ((uint32_t)widthHigh << 9) | width;
        return w == 0 ? 2048 : w;
    }
    uint32_t fullHeight() const
    {
        uint32_t h = ((uint32_t)heightHigh << 9) | height;
        return h == 0 ? 2048 : h;
    }
};

// The graphics context: what SAVE_CONTEXT keeps.
struct Context
{
    uint8_t alphaFunc = 7;
    uint8_t alphaRef = 0;
    uint8_t handle = 0;
    uint8_t cell = 0;
    int32_t transform[6] = { 256, 0, 0, 0, 256, 0 }; // A..F
    uint8_t blendSrc = 2;
    uint8_t blendDst = 4;
    uint32_t clearColor = 0; // 0xAARRGGBB
    uint8_t clearStencil = 0;
    uint8_t clearTag = 0;
    uint32_t color = 0xFFFFFFFF; // 0xAARRGGBB
    uint8_t colorMask = 0xF;     // r g b a, bit 3 = r
    uint16_t lineWidth = 16;
    uint16_t pointSize = 16;
    int32_t scissorX = 0;
    int32_t scissorY = 0;
    int32_t scissorW = 2048;
    int32_t scissorH = 2048;
    uint8_t stencilFunc = 7;
    uint8_t stencilRef = 0;
    uint8_t stencilFuncMask = 255;
    uint8_t stencilFail = 1;
    uint8_t stencilPass = 1;
    uint8_t stencilWriteMask = 255;
    uint8_t tag = 255;
    uint8_t tagMask = 1;
    uint8_t vertexFormat = 4;
    uint32_t paletteSource = 0;
    int32_t translateX = 0;
    int32_t translateY = 0;
};

// Runs display lists: rasterizes them into a framebuffer.
class Renderer
{
  public:
    Renderer(const uint8_t* space, const uint32_t* registers);

    void resetHandles();
    BitmapHandle& handle(int i) { return handles[i & 31]; }

    // Runs the list into `out` (kWidth * kHeight RGBA pixels).
    void run(const uint32_t* words, uint32_t count, uint32_t* out);
    // Runs the list for rows [y0, y1) only; other rows of `out` are left
    // alone. Bands of one frame can run in parallel on separate renderers.
    void runBand(const uint32_t* words, uint32_t count, uint32_t* out, int y0, int y1);
    void copyHandles(const Renderer& other);

  private:
    struct Vertex
    {
        int32_t x; // 1/16 pixel
        int32_t y;
        uint8_t handle;
        uint8_t cell;
    };

    void execute(uint32_t word);
    void vertex(const Vertex& v);
    void updateClip();
    void updateFastPath();

    void clear(bool color, bool stencil);
    void drawPoint(const Vertex& v);
    void drawLine(const Vertex& a, const Vertex& b);
    void drawRect(const Vertex& a, const Vertex& b);
    void drawEdge(const Vertex& a, const Vertex& b);
    void drawBitmap(const Vertex& v);

    // Coverage in 0..255; color 0xAARRGGBB.
    void span(int y, int x0, int x1, uint32_t color, uint32_t coverage);
    void fragment(int x, int y, uint32_t r, uint32_t g, uint32_t b, uint32_t a);

    const uint8_t* space;
    const uint32_t* registers;
    BitmapHandle handles[32];

    // Per run.
    uint32_t* fb = nullptr;
    std::vector<uint8_t> stencil;
    Context ctx;
    Context stack[4];
    int stackDepth = 0;
    uint8_t primitive = 0;
    bool havePrevious = false;
    Vertex previous{};
    int clipX0 = 0, clipY0 = 0, clipX1 = 0, clipY1 = 0; // x1/y1 exclusive
    int bandY0 = 0, bandY1 = kHeight;
    bool fastPath = true; // default blend, no tests, all channels written
    // fragment(): no alpha test and no stencil, and the blend reduced to one of the modes the UI uses.
    bool noTests = true;
    uint8_t blendMode = 0; // 0 generic, 1 over (default), 2 copy (ONE, ZERO), 3 RGB += src * (1 - dst alpha)
    // The band is cleared lazily: a list that starts with a full CLEAR (they all do) writes the band
    // once instead of zeroing it first, and the stencil is only zeroed if something uses it. On a Pi 2
    // each pass over the 1.5 MB frame costs ~1.5 ms of memory bandwidth.
    bool fbPending = false;
    bool stencilPending = false;
    void touchFb();
    void touchStencil();
};

class Chip
{
  public:
    Chip();
    ~Chip();

    void reset();
    void write(uint32_t address, const uint8_t* data, size_t size);
    void read(uint32_t address, uint8_t* data, size_t size);

    uint32_t reg(uint32_t address) const { return registers[(address - kRamReg) >> 2]; }
    void setReg(uint32_t address, uint32_t value) { registers[(address - kRamReg) >> 2] = value; }

    // The display list being built (RAM_DL as the host and the coprocessor
    // see it) and the one shown.
    uint32_t* backList() { return lists[back]; }
    const uint32_t* frontList() const { return lists[back ^ 1]; }
    void swap();
    void render();
    void setRenderThreads(int count);
    void renderList(const uint32_t* words, uint32_t count, uint32_t* out);

    uint8_t* space() { return memory.data(); }
    uint8_t* commandRing() { return cmd; }
    Renderer& renderer() { return painter; }
    const uint32_t* framebuffer() const { return frame.data(); }

    uint32_t frameNumber = 0;
    Stats stats;

  private:
    void writeRegister(uint32_t address, uint32_t value);
    void writeCommandBulk(const uint8_t* data, size_t size);

    std::vector<uint8_t> memory; // RAM_G and ROM, 22-bit address space
    uint32_t lists[2][kDlWords];
    int back = 0;
    uint32_t registers[1024];
    uint8_t cmd[kRamCmdSize];
    std::vector<uint32_t> frame;
    Renderer painter;
    std::vector<std::unique_ptr<Renderer>> helpers; // extra bands
    std::unique_ptr<Coprocessor> copro;
};

// ROM contents generated at reset (fonts, gradient ramp, font table).
void buildRom(uint8_t* space);
// Configures bitmap handles 16..31 for the ROM fonts.
void romFontHandle(const uint8_t* space, int font, BitmapHandle& h);
constexpr uint32_t kRomGradientRamp = 0x200065;
} // namespace ft81x

#endif
