// Stand-ins for the FT81x ROM: fonts 16..34, their metric table and the
// gradient ramp. The glyphs are drawn from the public-domain 8x8 VGA font,
// scaled to the cell sizes of the chip's fonts, so that text placed with the
// ROM metrics lands where it would on the device.

#include "Chip.h"

#include <string.h>

typedef uint8_t Uint8;
#define SDL_COMPILE_TIME_ASSERT(name, x)
#define SDL_arraysize(a) (sizeof(a) / sizeof(a[0]))
#include "../third_party/font8x8.h"

namespace ft81x
{
namespace
{
struct RomFont
{
    uint8_t height;
    uint8_t format; // 1 = L1, 2 = L4
    uint8_t width;  // advance and cell width
};

// Heights and formats of the chip's ROM fonts 16..34; widths approximate
// their average advance.
const RomFont kFonts[] = {
    { 8, 1, 8 },   { 8, 1, 8 },   { 16, 1, 8 },  { 16, 1, 8 },  { 13, 1, 8 },
    { 17, 1, 10 }, { 20, 1, 12 }, { 22, 1, 13 }, { 29, 1, 17 }, { 38, 1, 22 },
    { 16, 2, 9 },  { 20, 2, 11 }, { 25, 2, 14 }, { 28, 2, 16 }, { 36, 2, 20 },
    { 49, 2, 27 }, { 63, 2, 36 }, { 83, 2, 47 }, { 108, 2, 61 },
};
constexpr int kFirstFont = 16;
constexpr int kFontCount = sizeof(kFonts) / sizeof(kFonts[0]);
constexpr uint32_t kMetricSize = 148;
constexpr uint32_t kTable = 0x2FF000;
constexpr uint32_t kRampSize = 2048;
constexpr int kFirstChar = 32;
constexpr int kLastChar = 126;

bool sourcePixel(int ch, int x, int y)
{
    if (ch <= 32 || ch > 126 || x < 0 || x > 7 || y < 0 || y > 7)
    {
        return false;
    }
    return (SDL_RenderDebugTextFontData[(ch - 33) * 8 + y] >> x) & 1; // bit 0 is the left pixel
}

void put32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

uint32_t get32(const uint8_t* p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}
} // namespace

void buildRom(uint8_t* space)
{
    // The ramp the coprocessor's CMD_GRADIENT stretches: zero for 128
    // texels, a rise over 256, then full.
    for (uint32_t i = 0; i < kRampSize; i++)
    {
        space[kRomGradientRamp + i] = i < 128 ? 0 : (i < 384 ? (uint8_t)(i - 128) : 255);
    }

    uint32_t next = kRomFont;
    for (int f = 0; f < kFontCount; f++)
    {
        const RomFont& font = kFonts[f];
        const uint32_t stride = font.format == 1 ? (font.width + 7) / 8 : (font.width + 1) / 2;
        const uint32_t glyphBytes = stride * font.height;
        const uint32_t size = glyphBytes * (kLastChar - kFirstChar + 1);
        if (next < kRomGradientRamp + kRampSize && next + size > 0x200000)
        {
            next = (kRomGradientRamp + kRampSize + 3) & ~3u;
        }
        const uint32_t data = next;
        next = (next + size + 3) & ~3u;

        // Glyph body: the 8x8 cell stretched over most of the height.
        const int body = font.height <= 8 ? font.height : (font.height * 4 + 2) / 5;
        const int top = (font.height - body) / 2;
        for (int ch = kFirstChar; ch <= kLastChar; ch++)
        {
            uint8_t* glyph = space + data + (ch - kFirstChar) * glyphBytes;
            for (int y = 0; y < font.height; y++)
            {
                for (int x = 0; x < font.width; x++)
                {
                    uint32_t level;
                    if (font.format == 1)
                    {
                        const int sx = (2 * x + 1) * 8 / (2 * font.width);
                        const int sy = ((2 * (y - top) + 1) * 8) / (2 * body);
                        level = (y >= top && sourcePixel(ch, sx, sy)) ? 1 : 0;
                        glyph[y * stride + x / 8] |= (uint8_t)(level << (7 - (x & 7)));
                    }
                    else
                    {
                        int hits = 0;
                        for (int sy4 = 0; sy4 < 4; sy4++)
                        {
                            for (int sx4 = 0; sx4 < 4; sx4++)
                            {
                                const float fx = (x + (sx4 + 0.5f) / 4) * 8 / font.width;
                                const float fy = (y - top + (sy4 + 0.5f) / 4) * 8 / body;
                                if (fy >= 0 && sourcePixel(ch, (int)fx, (int)fy))
                                {
                                    hits++;
                                }
                            }
                        }
                        level = hits == 16 ? 15 : (uint32_t)hits;
                        glyph[y * stride + x / 2] |= (uint8_t)((x & 1) ? level : level << 4);
                    }
                }
            }
        }

        uint8_t* metric = space + kTable + f * kMetricSize;
        memset(metric, 0, kMetricSize);
        for (int ch = kFirstChar; ch <= kLastChar; ch++)
        {
            metric[ch] = font.width;
        }
        put32(metric + 128, font.format);
        put32(metric + 132, stride);
        put32(metric + 136, font.width);
        put32(metric + 140, font.height);
        // Like the chip's legacy fonts: the pointer is where the glyph of
        // character 0 would be, so that the cell number is the character.
        put32(metric + 144, (data - kFirstChar * glyphBytes) & kSpaceMask);
    }
    put32(space + kRomFontAddr, kTable);
}

void romFontHandle(const uint8_t* space, int font, BitmapHandle& h)
{
    if (font < kFirstFont || font >= kFirstFont + kFontCount)
    {
        return;
    }
    const uint8_t* metric = space + get32(space + kRomFontAddr) + (font - kFirstFont) * kMetricSize;
    const uint32_t stride = get32(metric + 132);
    const uint32_t width = get32(metric + 136);
    const uint32_t height = get32(metric + 140);
    h = BitmapHandle();
    h.source = get32(metric + 144) & 0x3FFFFF;
    h.format = (uint8_t)get32(metric + 128);
    h.stride = stride & 1023;
    h.strideHigh = (uint8_t)(stride >> 10);
    h.layoutHeight = height & 511;
    h.layoutHeightHigh = (uint8_t)(height >> 9);
    h.width = width & 511;
    h.widthHigh = (uint8_t)(width >> 9);
    h.height = height & 511;
    h.heightHigh = (uint8_t)(height >> 9);
}
} // namespace ft81x
