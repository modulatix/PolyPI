#include "Scenes.h"

#include <stdio.h>
#include <string.h>

#include "CompressionRLE.h"
#include "DisplayList.h"
#include "RobotoMono-Bold_17_L4.h"
#include "RobotoMono-Light_14_L4.h"
#include "RobotoMono-Light_17_L4.h"
#include "RobotoMono-Regular_12_L4.h"
#include "RobotoMono-Regular_14_L4.h"
#include "battery_28x13_L4.h"
#include "poly_logo_160x172_L8.h"
#include "songIcons.h"

// Last: it defines short macro names (L4, RECTS, ...).
#include "FT81x.h"

namespace scenes
{
namespace
{
constexpr uint32_t kCapacity = 2048;
constexpr int kMaxFontBufferSize = 22396;

Board* current = nullptr;
uint8_t romMetrics[32][256];

const uint8_t* fontMetrics(uint8_t handle)
{
    if (current == nullptr)
    {
        return nullptr;
    }
    if (handle >= 1 && handle <= 5)
    {
        return current->fonts[handle - 1].metrics;
    }
    if (handle >= 16 && handle <= 31)
    {
        // As cDisplay::fontMetrics: the ROM table, read from the chip.
        const uint32_t table = current->chip.read32(0x2FFFFC);
        current->driver.readDataRAMG(romMetrics[handle], 256, table + (handle - 16) * 148);
        return romMetrics[handle];
    }
    return nullptr;
}

struct Builder
{
    std::vector<uint32_t> words;
    Builder() : words(kCapacity) { displayList::capture(words.data(), kCapacity - 1); }
    Scene finish(const char* name)
    {
        const uint32_t count = displayList::finish();
        if (count == 0)
        {
            fprintf(stderr, "scene %s does not fit a display list\n", name);
        }
        words.resize(count);
        words.push_back(FT_DISPLAY());
        return Scene{ name, words };
    }
};

void put(uint32_t word)
{
    displayList::put(word);
}

void rect(int x0, int y0, int x1, int y1)
{
    put(BEGIN(RECTS));
    put(VERTEX2F(x0, y0));
    put(VERTEX2F(x1, y1));
    put(END());
}

void color(uint32_t rgb)
{
    put((4UL << 24) | (rgb & 0xFFFFFF));
}

void text(int x, int y, int font, uint16_t options, const char* s)
{
    displayList::text(x, y, font, options, s, 0);
}

void bitmap(uint8_t handle, uint32_t address, uint8_t format, uint16_t stride, uint16_t width, uint16_t height)
{
    put(BITMAP_HANDLE(handle));
    put(BITMAP_SOURCE(address));
    put(BITMAP_LAYOUT_H(stride >> 10, height >> 9));
    put(BITMAP_LAYOUT(format, stride, height));
    put(BITMAP_SIZE_H(width >> 9, height >> 9));
    put(BITMAP_SIZE(NEAREST, BORDER, BORDER, width, height));
}
} // namespace

Board::Board() : driver(chip)
{
    current = this;
    displayList::setFontMetrics(fontMetrics);
    memset(fonts, 0, sizeof(fonts));
}

void Board::loadUi()
{
    current = this;
    static uint8_t logo[27520];
    decompress(poly_logo_160x172_l8_compressed,
               sizeof(poly_logo_160x172_l8_compressed) / sizeof(poly_logo_160x172_l8_compressed[0]),
               logo);
    driver.writeDataRAMG(logo, sizeof(logo), kLogoAddress);
    driver.writeDataRAMG(playIcon20x20, sizeof(playIcon20x20), kPlayIconAddress);
    driver.writeDataRAMG(battery_28x13_L4, sizeof(battery_28x13_L4), kBatteryAddress);

    // As cDisplay::loadFont.
    struct Compressed
    {
        const CompressedData* data;
        int count;
    };
    const Compressed data[5] = {
        { Roboto_Mono_Light_14_L4_compressed, (int)(sizeof(Roboto_Mono_Light_14_L4_compressed) / sizeof(CompressedData)) },
        { Roboto_Mono_Light_17_L4_compressed, (int)(sizeof(Roboto_Mono_Light_17_L4_compressed) / sizeof(CompressedData)) },
        { Roboto_Mono_Regular_14_L4_compressed, (int)(sizeof(Roboto_Mono_Regular_14_L4_compressed) / sizeof(CompressedData)) },
        { Roboto_Mono_Bold_17_L4_compressed, (int)(sizeof(Roboto_Mono_Bold_17_L4_compressed) / sizeof(CompressedData)) },
        { Roboto_Mono_Regular_12_L4_compressed, (int)(sizeof(Roboto_Mono_Regular_12_L4_compressed) / sizeof(CompressedData)) },
    };
    static uint8_t buffer[kMaxFontBufferSize];
    for (int i = 0; i < 5; i++)
    {
        memset(buffer, 0, sizeof(buffer));
        decompress(data[i].data, data[i].count, buffer);
        uint32_t characters = 0;
        for (int c = 0; c < 128; c++)
        {
            if (buffer[c])
            {
                characters++;
            }
        }
        UiFont& f = fonts[i];
        memcpy(f.metrics, buffer, sizeof(f.metrics));
        f.format = buffer[128];
        f.stride = buffer[132];
        f.width = buffer[136];
        f.height = buffer[140];
        f.size = characters * f.stride * f.height + 148;
        f.handle = (uint8_t)(i + 1);
        f.address = i == 0 ? 0 : fonts[i - 1].address + fonts[i - 1].size;
        f.address += 4 - f.address % 4;
        driver.writeFontRAMG(buffer, f.size, f.address);
    }

    // As cDisplay::bindFonts: one frame that sets the handles.
    Builder b;
    put(CLEAR_COLOR_RGB(0, 0, 0));
    put(CLEAR(1, 1, 1));
    for (const UiFont& f : fonts)
    {
        uint8_t first = 0;
        while (!f.metrics[first] && first < 127)
        {
            first++;
        }
        const int32_t source = (int32_t)(f.address + 148) - first * f.stride * f.height;
        put(BITMAP_HANDLE(f.handle));
        put(BITMAP_SOURCE((uint32_t)source));
        put(BITMAP_LAYOUT_H(0, 0));
        put(BITMAP_LAYOUT(f.format, f.stride, f.height));
        put(BITMAP_SIZE_H(0, 0));
        put(BITMAP_SIZE(NEAREST, BORDER, BORDER, f.width, f.height));
    }
    show(b.finish("bind").list);
}

void Board::show(const std::vector<uint32_t>& list)
{
    driver.writeDisplayList(0, list.data(), (uint32_t)list.size());
    driver.swapDisplayList();
}

Scene startScreen()
{
    // cDisplay::begin
    Builder b;
    put((2UL << 24) | 0x000000);
    put(CLEAR(1, 1, 1));
    put(VERTEX_FORMAT(0));
    put(SAVE_CONTEXT());
    bitmap(0, kLogoAddress, L8, 160, 160, 172);
    put(BEGIN(BITMAPS));
    put(VERTEX2F(400 - 80, 100));
    put(END());
    put(RESTORE_CONTEXT());
    return b.finish("start");
}

Scene batteryScreen()
{
    // cDisplay::showBatteryScreen(false, true, 65, ...)
    const int level = 65;
    Builder b;
    put((2UL << 24) | 0x000000);
    put(CLEAR(1, 1, 1));
    put(VERTEX_FORMAT(0));
    color(0xFFFFFF);
    text(400, 285, 27, OPT_CENTER, "Charging...");
    text(400, 320, 29, OPT_CENTER, "Battery level: 65%, voltage: 3.95V");
    const int batW = 75, batH = 30, batX = (800 - batW) / 2, batY = (480 - batH) / 2;
    color(level >= 20 ? 0x00FF00 : 0xFF0000);
    put(BEGIN(RECTS));
    put(VERTEX2F(batX, batY + 1));
    put(VERTEX2F(batX + (((batW - 4) * level) / 100), batY + (batH - 2)));
    put(END());
    color(0x888888);
    put(BEGIN(LINE_STRIP));
    put(VERTEX2F(batX, batY));
    put(VERTEX2F(batX + batW, batY));
    put(VERTEX2F(batX + batW, batY + batH));
    put(VERTEX2F(batX, batY + batH));
    put(VERTEX2F(batX, batY));
    put(END());
    rect(batX + batW, batY + (batH / 3), batX + batW + (batH / 6), batY + batH - (batH / 3));
    return b.finish("battery");
}

// A frame as busy as the pattern editor: eight tracks of note columns, row
// numbers, headers, a gradient bar, cursor, frames, icons and vertical text.
Scene patternScreen()
{
    static const char* kNotes[] = { "C-4", "D#4", "---", "G-3", "A#5", "F-2", "---", "B-4" };
    Builder b;
    put((2UL << 24) | 0x101010);
    put(CLEAR(1, 1, 1));
    put(VERTEX_FORMAT(0));
    put(LINE_WIDTH(8));

    // Top bar with a gradient.
    put(SAVE_CONTEXT());
    put(SCISSOR_XY(0, 0));
    put(SCISSOR_SIZE(800, 28));
    displayList::gradient(0, 0, 0x303040, 0, 28, 0x101018);
    put(RESTORE_CONTEXT());
    color(0xE0E0E0);
    text(8, 14, 4, OPT_CENTERY, "Pattern 01");
    text(792, 14, 2, OPT_CENTERY | OPT_RIGHTX, "BPM 120.0");
    put(BITMAP_HANDLE(6));
    bitmap(6, kPlayIconAddress, L4, 10, 20, 20);
    bitmap(7, kBatteryAddress, L4, 14, 28, 13);
    put(BEGIN(BITMAPS));
    put(VERTEX2II(600, 4, 6, 0));
    put(VERTEX2II(640, 8, 7, 0));
    put(END());

    const int rows = 15;
    const int rowHeight = 26;
    const int top = 56;
    for (int t = 0; t < 8; t++)
    {
        const int x = 30 + t * 96;
        color(0x2A2A30);
        rect(x + 2, 31, x + 93, 49);
        color(0xC0C0C0);
        char title[16];
        snprintf(title, sizeof(title), "Track %d", t + 1);
        text(x + 48, 40, 5, OPT_CENTER, title);
        color(0xD8D8D8);
        for (int r = 0; r < rows; r++)
        {
            char cellText[16];
            snprintf(cellText, sizeof(cellText), "%s %02d", kNotes[(r + t) % 8], (r * 3 + t) % 64);
            text(x + 6, top + r * rowHeight, 3, 0, cellText);
        }
    }
    // Row numbers.
    color(0x808080);
    for (int r = 0; r < rows; r++)
    {
        displayList::number(26, top + r * rowHeight, 5, OPT_RIGHTX | 2, r);
    }
    // Separators: one pixel, LINE_WIDTH(1) rectangles as in cArrangement.
    color(0x303030);
    put(LINE_WIDTH(1));
    put(BEGIN(RECTS));
    for (int r = 0; r <= rows; r += 4)
    {
        put(VERTEX2F(0, top - 4 + r * rowHeight));
        put(VERTEX2F(799, top - 4 + r * rowHeight));
    }
    put(END());
    put(LINE_WIDTH(8));
    // Cursor row: translucent.
    color(0x4060FF);
    put(COLOR_A(80));
    rect(0, top - 3 + 5 * rowHeight, 799, top + 6 * rowHeight - 5);
    put(COLOR_A(255));
    // Red frame around the active cell.
    color(0xFF0000);
    put(LINE_WIDTH(24));
    put(BEGIN(LINE_STRIP));
    put(VERTEX2F(30 + 2 * 96, top - 3 + 5 * rowHeight));
    put(VERTEX2F(30 + 3 * 96 - 2, top - 3 + 5 * rowHeight));
    put(VERTEX2F(30 + 3 * 96 - 2, top + 6 * rowHeight - 5));
    put(VERTEX2F(30 + 2 * 96, top + 6 * rowHeight - 5));
    put(VERTEX2F(30 + 2 * 96, top - 3 + 5 * rowHeight));
    put(END());
    put(LINE_WIDTH(16));
    // Scroll bar and position dots.
    color(0x606060);
    rect(796, 52, 798, 440);
    color(0xFFFFFF);
    put(POINT_SIZE(48));
    put(BEGIN(FTPOINTS));
    for (int i = 0; i < 4; i++)
    {
        put(VERTEX2F(360 + i * 24, 462));
    }
    put(END());
    return b.finish("pattern");
}

Scene textScreen()
{
    Builder b;
    put((2UL << 24) | 0x000000);
    put(CLEAR(1, 1, 1));
    put(VERTEX_FORMAT(0));
    color(0xFFFFFF);
    const char* sample = "The quick brown fox 0123456789 !?#";
    int y = 8;
    for (int f = 1; f <= 5; f++)
    {
        text(8, y, f, 0, sample);
        y += 24;
    }
    color(0xFFD060);
    for (int f = 26; f <= 31; f++)
    {
        text(8, y, f, 0, "ROM font Ag 12");
        y += f >= 30 ? 48 : 32;
    }
    color(0x80FF80);
    text(780, 300, 20, OPT_RIGHTX, "font 20 right");
    text(600, 360, 23, OPT_CENTER, "font 23 centre");
    displayList::number(600, 400, 4, OPT_CENTER | OPT_SIGNED, -1234);

    // Vertical text as cLabel draws it.
    color(0xFFFFFF);
    const UiFont& f = current->fonts[3];
    put(SAVE_CONTEXT());
    put(BITMAP_HANDLE(f.handle));
    put(BEGIN(BITMAPS));
    put(BITMAP_SIZE(NEAREST, BORDER, BORDER, f.height, f.height));
    displayList::rotate270(f.height);
    const char* vertical = "VERTICAL";
    int vy = 440;
    for (const char* c = vertical; *c; c++)
    {
        put(CELL((uint8_t)*c));
        put(VERTEX2F(740, vy));
        vy -= f.metrics[(uint8_t)*c];
    }
    put(END());
    put(RESTORE_CONTEXT());
    // Restore the font's size for the next frame.
    put(BITMAP_HANDLE(f.handle));
    put(BITMAP_SIZE(NEAREST, BORDER, BORDER, f.width, f.height));
    return b.finish("text");
}

Scene primitives()
{
    Builder b;
    put(CLEAR_COLOR_RGB(20, 20, 40));
    put(CLEAR(1, 1, 1));
    put(VERTEX_FORMAT(0));
    // Rectangles at line widths 1, 8, 16, 32, 80.
    const uint16_t widths[] = { 1, 8, 16, 32, 80 };
    for (int i = 0; i < 5; i++)
    {
        color(0xFFFFFF);
        put(LINE_WIDTH(widths[i]));
        rect(20 + i * 150, 20, 120 + i * 150, 80);
    }
    // Lines in all directions and widths.
    color(0x40FF40);
    put(VERTEX_FORMAT(4));
    for (int i = 0; i < 12; i++)
    {
        put(LINE_WIDTH(8 + i * 4));
        put(BEGIN(LINES));
        put(VERTEX2F(16 * (40 + i * 60), 16 * 110));
        put(VERTEX2F(16 * (40 + i * 60) + 16 * 40 * (i % 3), 16 * 200 - 16 * 20 * (i % 4)));
        put(END());
    }
    // Points with sub-pixel centres.
    color(0xFF8040);
    for (int i = 0; i < 10; i++)
    {
        put(POINT_SIZE(16 + i * 24));
        put(BEGIN(FTPOINTS));
        put(VERTEX2F(16 * (40 + i * 75) + i, 16 * 260 + 3 * i));
        put(END());
    }
    // A line strip: a sine.
    put(VERTEX_FORMAT(0));
    put(LINE_WIDTH(12));
    color(0x60C0FF);
    put(BEGIN(LINE_STRIP));
    static const int8_t wave[] = { 0, 19, 35, 46, 50, 46, 35, 19, 0, -19, -35, -46, -50, -46, -35, -19, 0 };
    for (int i = 0; i < 17; i++)
    {
        put(VERTEX2F(20 + i * 22, 380 + wave[i]));
    }
    put(END());
    // Edge strips: a filled shape below a polyline.
    put(SAVE_CONTEXT());
    put(SCISSOR_XY(420, 330));
    put(SCISSOR_SIZE(360, 130));
    color(0xA040FF);
    put(BEGIN(EDGE_STRIP_B));
    put(VERTEX2F(420, 400));
    put(VERTEX2F(500, 340));
    put(VERTEX2F(600, 420));
    put(VERTEX2F(780, 350));
    put(END());
    put(RESTORE_CONTEXT());
    return b.finish("primitives");
}

Scene bitmapFormats(ft81x::Emulator& chip)
{
    // 32x32 test images of each format, at 200000 onwards.
    struct Item
    {
        uint8_t format;
        uint32_t bpp;
    };
    const Item items[] = { { ARGB1555, 16 }, { L1, 1 }, { L4, 4 }, { L8, 8 }, { RGB332, 8 }, { ARGB2, 8 },
                           { ARGB4, 16 },    { RGB565, 16 }, { 14, 8 } /* PALETTED565 */,
                           { 15, 8 } /* PALETTED4444 */, { L2, 2 } };
    const int n = sizeof(items) / sizeof(items[0]);
    const uint32_t base = 200000;
    const uint32_t palette565 = 190000;
    const uint32_t palette4444 = 191000;
    for (int i = 0; i < 256; i++)
    {
        const uint16_t c565 = (uint16_t)(((i >> 3) << 11) | (((255 - i) >> 2) << 5) | ((i * 7 & 255) >> 3));
        const uint16_t c4444 = (uint16_t)(((i >> 4) << 12) | (15 << 8) | ((i & 15) << 4) | 8);
        chip.write16(palette565 + 2 * i, c565);
        chip.write16(palette4444 + 2 * i, c4444);
    }
    std::vector<uint8_t> image;
    for (int k = 0; k < n; k++)
    {
        const uint32_t stride = (32 * items[k].bpp + 7) / 8;
        image.assign(stride * 32, 0);
        for (int y = 0; y < 32; y++)
        {
            for (int x = 0; x < 32; x++)
            {
                const uint32_t v = (uint32_t)(x * 8 + y * 3) & 0xFF;
                const bool checker = ((x >> 2) ^ (y >> 2)) & 1;
                switch (items[k].bpp)
                {
                    case 1:
                        if (checker)
                            image[y * stride + x / 8] |= (uint8_t)(0x80 >> (x & 7));
                        break;
                    case 2: image[y * stride + x / 4] |= (uint8_t)(((x / 8) & 3) << (6 - 2 * (x & 3))); break;
                    case 4: image[y * stride + x / 2] |= (uint8_t)(((x / 2) & 15) << ((x & 1) ? 0 : 4)); break;
                    case 8: image[y * stride + x] = (uint8_t)(checker ? v : 255 - v); break;
                    default:
                    {
                        uint16_t w = 0;
                        if (items[k].format == RGB565)
                            w = (uint16_t)(((x * 31 / 31) << 11) | ((y * 63 / 31) << 5) | (checker ? 31 : 0));
                        else if (items[k].format == ARGB4)
                            w = (uint16_t)(((x / 2) << 12) | ((y / 2) << 8) | (15 << 4) | (checker ? 15 : 0));
                        else
                            w = (uint16_t)((checker ? 0x8000 : 0) | ((x & 31) << 10) | ((y & 31) << 5) | 16);
                        image[y * stride + 2 * x] = (uint8_t)w;
                        image[y * stride + 2 * x + 1] = (uint8_t)(w >> 8);
                    }
                }
            }
        }
        chip.write(base + k * 2048, image.data(), image.size());
    }

    Builder b;
    put(CLEAR_COLOR_RGB(64, 64, 64));
    put(CLEAR(1, 1, 1));
    put(VERTEX_FORMAT(0));
    for (int k = 0; k < n; k++)
    {
        const uint32_t stride = (32 * items[k].bpp + 7) / 8;
        bitmap(8, base + k * 2048, items[k].format, (uint16_t)stride, 32, 32);
        if (items[k].format == 14)
            put(PALETTE_SOURCE(palette565));
        if (items[k].format == 15)
            put(PALETTE_SOURCE(palette4444));
        // Plain, tinted, scaled 2x with bilinear filtering.
        put(BEGIN(BITMAPS));
        color(0xFFFFFF);
        put(VERTEX2F(10 + k * 70, 10));
        color(0xFF8080);
        put(VERTEX2F(10 + k * 70, 50));
        put(END());
        put(SAVE_CONTEXT());
        put(BITMAP_SIZE(BILINEAR, BORDER, BORDER, 64, 64));
        put(BITMAP_TRANSFORM_A(128));
        put(BITMAP_TRANSFORM_E(128));
        color(0xFFFFFF);
        put(BEGIN(BITMAPS));
        put(VERTEX2F(4 + k * 70, 100));
        put(END());
        put(BITMAP_SIZE(NEAREST, REPEAT, REPEAT, 64, 64));
        put(BITMAP_TRANSFORM_A(256));
        put(BITMAP_TRANSFORM_E(256));
        put(BEGIN(BITMAPS));
        put(VERTEX2F(4 + k * 70, 180));
        put(END());
        put(RESTORE_CONTEXT());
    }
    // The logo rotated by the coprocessor's matrix words for 30 degrees.
    bitmap(9, kLogoAddress, L8, 160, 160, 172);
    put(SAVE_CONTEXT());
    put(BITMAP_SIZE(BILINEAR, BORDER, BORDER, 260, 260));
    put(BITMAP_TRANSFORM_A(222));
    put(BITMAP_TRANSFORM_B(128));
    put(BITMAP_TRANSFORM_C((uint32_t)(-20 * 256)));
    put(BITMAP_TRANSFORM_D((uint32_t)-128));
    put(BITMAP_TRANSFORM_E(222));
    put(BITMAP_TRANSFORM_F(60 * 256));
    color(0x80FFFF);
    put(BEGIN(BITMAPS));
    put(VERTEX2F(300, 260));
    put(END());
    put(RESTORE_CONTEXT());
    return b.finish("bitmaps");
}

Scene blending()
{
    Builder b;
    put(CLEAR_COLOR_RGB(0, 0, 0));
    put(CLEAR_COLOR_A(0));
    put(CLEAR(1, 1, 1));
    put(VERTEX_FORMAT(0));
    put(LINE_WIDTH(8));
    // Overlapping translucent squares.
    const uint32_t colors[] = { 0xFF0000, 0x00FF00, 0x0000FF };
    for (int i = 0; i < 3; i++)
    {
        color(colors[i]);
        put(COLOR_A(128));
        rect(30 + i * 50, 30 + i * 30, 150 + i * 50, 150 + i * 30);
    }
    put(COLOR_A(255));
    // Additive blend.
    put(BLEND_FUNC(SRC_ALPHA, ONE));
    for (int i = 0; i < 3; i++)
    {
        color(colors[i]);
        rect(330 + i * 50, 30 + i * 30, 450 + i * 50, 150 + i * 30);
    }
    put(BLEND_FUNC(SRC_ALPHA, ONE_MINUS_SRC_ALPHA));
    // Scissor.
    put(SAVE_CONTEXT());
    put(SCISSOR_XY(620, 40));
    put(SCISSOR_SIZE(100, 100));
    color(0xFFFF00);
    put(POINT_SIZE(16 * 70));
    put(BEGIN(FTPOINTS));
    put(VERTEX2F(670, 90));
    put(END());
    put(RESTORE_CONTEXT());
    // Stencil: a ring = disc minus inner disc.
    put(SAVE_CONTEXT());
    put(COLOR_MASK(0, 0, 0, 0));
    put(STENCIL_OP(INCR, INCR));
    put(BEGIN(FTPOINTS));
    put(POINT_SIZE(16 * 60));
    put(VERTEX2F(120, 340));
    put(POINT_SIZE(16 * 35));
    put(VERTEX2F(120, 340));
    put(END());
    put(COLOR_MASK(1, 1, 1, 1));
    put(STENCIL_FUNC(EQUAL, 1, 255));
    put(STENCIL_OP(KEEP, KEEP));
    color(0x00FFC0);
    rect(40, 260, 200, 420);
    put(RESTORE_CONTEXT());
    // Colour mask: only green written.
    put(SAVE_CONTEXT());
    put(COLOR_MASK(0, 1, 0, 0));
    color(0xFFFFFF);
    rect(260, 260, 380, 420);
    put(RESTORE_CONTEXT());
    // Gradients, as CMD_GRADIENT expands them.
    put(SAVE_CONTEXT());
    put(SCISSOR_XY(420, 260));
    put(SCISSOR_SIZE(160, 160));
    displayList::gradient(420, 0, 0x000000, 580, 0, 0xFFFFFF);
    put(RESTORE_CONTEXT());
    put(SAVE_CONTEXT());
    put(SCISSOR_XY(600, 260));
    put(SCISSOR_SIZE(180, 160));
    displayList::gradient(600, 260, 0xFF2000, 780, 420, 0x2040FF);
    put(RESTORE_CONTEXT());
    return b.finish("blending");
}

std::vector<Scene> uiScenes()
{
    return { startScreen(), batteryScreen(), patternScreen(), textScreen() };
}
} // namespace scenes
