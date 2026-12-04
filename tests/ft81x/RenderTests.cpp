// Renders the reference scenes to PNG and checks what can be checked
// exactly. Usage: ft81x_tests <output dir>

#include "Png.h"
#include "Scenes.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <string>
#include <vector>

#include "DisplayList.h"
#include "FT81x.h"

namespace
{
int failures = 0;
int checks = 0;
std::string outputDir = "test-output";

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        checks++;                                                                                  \
        if (!(cond))                                                                               \
        {                                                                                          \
            failures++;                                                                            \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);               \
        }                                                                                          \
    } while (0)

uint32_t rgb(const uint32_t* fb, int x, int y)
{
    const uint32_t p = fb[y * ft81x::kWidth + x];
    return ((p & 255) << 16) | (p & 0xFF00) | ((p >> 16) & 255);
}

void save(const std::string& name, const uint32_t* fb)
{
    const std::string path = outputDir + "/" + name + ".png";
    if (!png::write(path, fb, ft81x::kWidth, ft81x::kHeight))
    {
        fprintf(stderr, "cannot write %s\n", path.c_str());
        failures++;
    }
}

std::vector<uint32_t> render(ft81x::Emulator& chip, const std::vector<uint32_t>& list)
{
    std::vector<uint32_t> out(ft81x::kWidth * ft81x::kHeight);
    chip.renderList(list.data(), (uint32_t)list.size(), out.data());
    return out;
}

// --- coprocessor command helpers, as core/libs/FT812/FT812.cpp sends them --

struct Copro
{
    DisplayDriverFt81x& d;
    void begin() { d.beginCoProList(); }
    void end() { d.endCoProList(); }
    void w(uint32_t word)
    {
        d.WriteData32(word);
        d.IncCMDOffset(4);
    }
    void str(const char* s) { d.IncCMDOffset(d.sendString(s, 0)); }
};

void testDisplayListRules()
{
    ft81x::Emulator chip;
    // Rectangles: LINE_WIDTH(8) covers the vertices' pixels exactly;
    // LINE_WIDTH(1) still draws one pixel.
    std::vector<uint32_t> list = {
        CLEAR_COLOR_RGB(0, 0, 0), CLEAR(1, 1, 1), VERTEX_FORMAT(0), COLOR_RGB(255, 255, 255),
        LINE_WIDTH(8), BEGIN(RECTS), VERTEX2F(10, 10), VERTEX2F(19, 14),
        LINE_WIDTH(1), VERTEX2F(30, 40), VERTEX2F(60, 40),
        LINE_WIDTH(8), BEGIN(LINES), VERTEX2F(100, 10), VERTEX2F(100, 20), END(),
        // Context: SAVE, change colour, RESTORE.
        SAVE_CONTEXT(), COLOR_RGB(255, 0, 0), RESTORE_CONTEXT(),
        BEGIN(RECTS), VERTEX2F(200, 10), VERTEX2F(205, 15), END(),
        // CALL / RETURN to a subroutine at word 40.
        CALL(40),
        // JUMP over a red rectangle.
        JUMP(31), COLOR_RGB(255, 0, 0), BEGIN(RECTS), VERTEX2F(300, 10), VERTEX2F(305, 15), END(),
        NOP(), // 30
        // 31: MACRO 0 from REG_MACRO_0 sets the colour.
        MACRO(0), BEGIN(FTPOINTS), POINT_SIZE(8), VERTEX2F(400, 10), END(),
        FT_DISPLAY(), NOP(), NOP(), NOP(),
        // 40: subroutine
        COLOR_RGB(0, 0, 255), BEGIN(RECTS), VERTEX2F(250, 10), VERTEX2F(255, 15), END(),
        COLOR_RGB(255, 255, 255), RETURN(),
    };
    while (list.size() < 40)
        list.insert(list.begin() + 35, NOP());
    chip.write32(ft81x::reg::kMacro0, COLOR_RGB(0, 255, 0));
    std::vector<uint32_t> fb = render(chip, list);
    CHECK(rgb(fb.data(), 10, 10) == 0xFFFFFF);
    CHECK(rgb(fb.data(), 19, 14) == 0xFFFFFF);
    CHECK(rgb(fb.data(), 9, 10) == 0);
    CHECK(rgb(fb.data(), 20, 14) == 0);
    CHECK(rgb(fb.data(), 10, 9) == 0);
    CHECK(rgb(fb.data(), 10, 15) == 0);
    CHECK(rgb(fb.data(), 30, 40) == 0xFFFFFF);
    CHECK(rgb(fb.data(), 60, 40) == 0xFFFFFF);
    CHECK(rgb(fb.data(), 45, 39) == 0);
    CHECK(rgb(fb.data(), 45, 41) == 0);
    CHECK(rgb(fb.data(), 100, 15) == 0xFFFFFF);
    CHECK(rgb(fb.data(), 99, 15) == 0);
    CHECK(rgb(fb.data(), 101, 15) == 0);
    CHECK(rgb(fb.data(), 202, 12) == 0xFFFFFF); // colour restored
    CHECK(rgb(fb.data(), 252, 12) == 0x0000FF); // called
    CHECK(rgb(fb.data(), 302, 12) == 0);        // jumped over
    CHECK(rgb(fb.data(), 400, 10) == 0x00FF00); // macro
}

void testBlendingAndStencil()
{
    ft81x::Emulator chip;
    std::vector<uint32_t> list = {
        CLEAR_COLOR_RGB(100, 100, 100), CLEAR(1, 1, 1), VERTEX_FORMAT(0), LINE_WIDTH(8),
        // Half-transparent red over grey.
        COLOR_RGB(255, 0, 0), COLOR_A(128), BEGIN(RECTS), VERTEX2F(0, 0), VERTEX2F(9, 9),
        // ONE, ZERO replaces.
        COLOR_A(255), BLEND_FUNC(ONE, ZERO), COLOR_RGB(1, 2, 3), VERTEX2F(20, 0), VERTEX2F(29, 9),
        BLEND_FUNC(SRC_ALPHA, ONE_MINUS_SRC_ALPHA),
        // Colour mask: green only.
        COLOR_MASK(0, 1, 0, 0), COLOR_RGB(255, 255, 255), VERTEX2F(40, 0), VERTEX2F(49, 9), COLOR_MASK(1, 1, 1, 1),
        // Scissor clips.
        SCISSOR_XY(60, 0), SCISSOR_SIZE(5, 5), COLOR_RGB(0, 0, 255), VERTEX2F(55, 0), VERTEX2F(69, 9),
        SCISSOR_XY(0, 0), SCISSOR_SIZE(2048, 2048),
        // Stencil: mark 80..89, then draw where the stencil is 1.
        COLOR_MASK(0, 0, 0, 0), STENCIL_OP(INCR, INCR), VERTEX2F(80, 0), VERTEX2F(89, 9),
        COLOR_MASK(1, 1, 1, 1), STENCIL_FUNC(EQUAL, 1, 255), STENCIL_OP(KEEP, KEEP),
        COLOR_RGB(0, 255, 255), VERTEX2F(75, 0), VERTEX2F(94, 9),
        STENCIL_FUNC(ALWAYS, 0, 255),
        // Alpha test.
        ALPHA_FUNC(GREATER, 200), COLOR_RGB(255, 255, 0), COLOR_A(100), VERTEX2F(100, 0), VERTEX2F(109, 9),
        COLOR_A(255), VERTEX2F(110, 0), VERTEX2F(119, 9), END(),
        FT_DISPLAY(),
    };
    std::vector<uint32_t> fb = render(chip, list);
    const uint32_t blended = rgb(fb.data(), 5, 5);
    CHECK(((blended >> 16) & 255) >= 176 && ((blended >> 16) & 255) <= 179);
    CHECK((blended & 255) >= 48 && (blended & 255) <= 51);
    CHECK(rgb(fb.data(), 25, 5) == 0x010203);
    CHECK(rgb(fb.data(), 45, 5) == 0x64FF64);
    CHECK(rgb(fb.data(), 62, 2) == 0x0000FF);
    CHECK(rgb(fb.data(), 58, 2) == 0x646464);
    CHECK(rgb(fb.data(), 62, 7) == 0x646464);
    CHECK(rgb(fb.data(), 85, 5) == 0x00FFFF);
    CHECK(rgb(fb.data(), 77, 5) == 0x646464);
    CHECK(rgb(fb.data(), 105, 5) == 0x646464); // alpha 100 fails the test
    CHECK(rgb(fb.data(), 115, 5) == 0xFFFF00);
    save("unit-blending", fb.data());
}

void testBitmapsExact()
{
    ft81x::Emulator chip;
    // L8 ramp, RGB565 and ARGB4 texels, drawn 1:1.
    uint8_t l8[16];
    for (int i = 0; i < 16; i++)
        l8[i] = (uint8_t)(i * 17);
    chip.write(1000, l8, sizeof(l8));
    const uint16_t c565[2] = { 0xF800, 0x07E0 };
    chip.write(2000, c565, sizeof(c565));
    const uint16_t c4[2] = { 0xF00F, 0x80F0 };
    chip.write(3000, c4, sizeof(c4));
    std::vector<uint32_t> list = {
        CLEAR_COLOR_RGB(0, 0, 0), CLEAR(1, 1, 1),
        BITMAP_HANDLE(1), BITMAP_SOURCE(1000), BITMAP_LAYOUT(L8, 16, 1), BITMAP_SIZE(NEAREST, BORDER, BORDER, 16, 1),
        BITMAP_HANDLE(2), BITMAP_SOURCE(2000), BITMAP_LAYOUT(RGB565, 4, 1), BITMAP_SIZE(NEAREST, BORDER, BORDER, 2, 1),
        BITMAP_HANDLE(3), BITMAP_SOURCE(3000), BITMAP_LAYOUT(ARGB4, 4, 1), BITMAP_SIZE(NEAREST, BORDER, BORDER, 2, 1),
        BEGIN(BITMAPS), VERTEX2II(10, 10, 1, 0), VERTEX2II(10, 20, 2, 0), VERTEX2II(10, 30, 3, 0), END(),
        FT_DISPLAY(),
    };
    std::vector<uint32_t> fb = render(chip, list);
    CHECK(rgb(fb.data(), 10, 10) == 0);
    CHECK(rgb(fb.data(), 25, 10) == 0xFFFFFF);
    CHECK(rgb(fb.data(), 18, 10) == 0x888888);
    CHECK(rgb(fb.data(), 10, 20) == 0xFF0000);
    CHECK(rgb(fb.data(), 11, 20) == 0x00FF00);
    CHECK(rgb(fb.data(), 10, 30) == 0x0000FF);
    CHECK(rgb(fb.data(), 11, 30) == 0x008800); // a=8 g=15 over black
}

void testDriverAndCoprocessor()
{
    scenes::Board board;
    board.loadUi();
    ft81x::Emulator& chip = board.chip;
    DisplayDriverFt81x& d = board.driver;
    Copro c{ d };

    // writeFontRAMG fixes the glyph pointer; readBackDataRAMG reads downwards.
    CHECK(chip.read32(board.fonts[1].address + 144) == board.fonts[1].address + 148);
    uint8_t back[4];
    chip.write32(5000, 0x44332211);
    d.readBackDataRAMG(back, 4, 5001);
    CHECK(back[3] == 0x11 && back[2] == 0x22 && back[1] == 0x33 && back[0] == 0x44);

    // Swap keeps the old shown list in the list memory (double buffer).
    const uint32_t a[2] = { CLEAR_COLOR_RGB(1, 1, 1), FT_DISPLAY() };
    d.writeDisplayList(0, a, 2);
    d.swapDisplayList();
    CHECK(!d.isDisplayListSwapPending());
    const uint32_t b2[2] = { CLEAR_COLOR_RGB(2, 2, 2), FT_DISPLAY() };
    d.writeDisplayList(0, b2, 2);
    d.swapDisplayList();
    CHECK(chip.read32(ft81x::kRamDl) == CLEAR_COLOR_RGB(1, 1, 1));

    // Coprocessor TEXT, NUMBER and GRADIENT give the same words as the
    // firmware's DisplayList expansion.
    c.begin();
    c.w(CMD_DLSTART);
    c.w(CMD_SETFONT);
    c.w(4);
    c.w(board.fonts[3].address);
    c.w(CMD_TEXT);
    c.w((40u << 16) | 30);
    c.w(((uint32_t)(OPT_CENTERX | OPT_CENTERY) << 16) | 4);
    c.str("Hello, Tracker");
    c.w(CMD_NUMBER);
    c.w((80u << 16) | 30);
    c.w(((uint32_t)(OPT_SIGNED | 3) << 16) | 4);
    c.w((uint32_t)-42);
    c.w(CMD_GRADIENT);
    c.w((10u << 16) | 10);
    c.w(0x102030);
    c.w((50u << 16) | 200);
    c.w(0xF0E0D0);
    c.end();
    d.awaitCoProEmpty();
    CHECK(d.isCoProEmpty());
    const uint32_t produced = d.getDisplayListOffset() / 4;
    std::vector<uint32_t> fromChip(produced);
    chip.read(ft81x::kRamDl, fromChip.data(), produced * 4);
    std::vector<uint32_t> expected(512);
    displayList::capture(expected.data(), 512);
    displayList::text(30, 40, 4, OPT_CENTERX | OPT_CENTERY, "Hello, Tracker", 0);
    displayList::number(30, 80, 4, OPT_SIGNED | 3, -42);
    displayList::gradient(10, 10, 0x102030, 200, 50, 0xF0E0D0);
    expected.resize(displayList::finish());
    CHECK(fromChip == expected);
    CHECK(chip.stats().faults == 0);

    // A full coprocessor frame with the ROM fonts, swapped by CMD_SWAP.
    c.begin();
    c.w(CMD_DLSTART);
    c.w(CLEAR_COLOR_RGB(0, 0, 32));
    c.w(CLEAR(1, 1, 1));
    c.w(CMD_GRADIENT);
    c.w(0);
    c.w(0x000020);
    c.w((480u << 16) | 0);
    c.w(0x204060);
    c.w(COLOR_RGB(255, 255, 255));
    int y = 2;
    for (int font = 16; font <= 31; font++)
    {
        char line[64];
        snprintf(line, sizeof(line), "Font %d: Quick brown fox 0123 !?", font);
        c.w(CMD_TEXT);
        c.w(((uint32_t)y << 16) | 8);
        c.w(font);
        c.str(line);
        static const int kHeights[] = { 8, 8, 16, 16, 13, 17, 20, 22, 29, 38, 16, 20, 25, 28, 36, 49 };
        y += kHeights[font - 16] + 3;
    }
    c.w(CMD_SETBASE);
    c.w(16);
    c.w(CMD_NUMBER);
    c.w((440u << 16) | 790);
    c.w(((uint32_t)OPT_RIGHTX << 16) | 28);
    c.w(0xBEEF);
    c.w(CMD_SETBASE);
    c.w(10);
    c.w(FT_DISPLAY());
    c.w(CMD_SWAP);
    c.end();
    d.awaitCoProEmpty();
    save("copro-romfonts", chip.framebuffer());
    CHECK(chip.stats().faults == 0);

    // LOADIMAGE: a PNG streamed in chunks as cDisplay::update sends a file,
    // then GETPROPS read back as getImgProps does.
    std::vector<uint32_t> img(40 * 30);
    for (int i = 0; i < 40 * 30; i++)
        img[i] = 0x80000000u | ((i % 40) * 6) | (((i / 40) * 8) << 8) | (128 << 16);
    const std::vector<uint8_t> pngFile = png::encode(img.data(), 40, 30, true);
    auto loadImage = [&](const std::vector<uint8_t>& file, uint32_t address) {
        d.beginCoProListNoCheck();
        d.WriteData32(CMD_LOADIMAGE);
        d.WriteData32(address);
        d.WriteData32(OPT_NODL);
        d.IncCMDOffset(12);
        d.endCoProList();
        for (size_t at = 0; at < file.size(); at += 512)
        {
            d.writeDataToCMD(file.data() + at, (uint32_t)std::min<size_t>(512, file.size() - at));
        }
        d.beginCoProList();
        d.WriteData32(CMD_GETPROPS);
        d.WriteData32(0);
        d.WriteData32(0);
        d.WriteData32(0);
        d.IncCMDOffset(16);
        d.endCoProList();
        d.awaitCoProEmpty();
        uint32_t end, w, h;
        d.getImgProps(end, w, h);
        return std::vector<uint32_t>{ end, w, h };
    };
    std::vector<uint32_t> props = loadImage(pngFile, 300000);
    CHECK(props[1] == 40 && props[2] == 30);
    CHECK(props[0] == 300000 + 40 * 30 * 2); // ARGB4
    CHECK(chip.read16(300000) == 0x8008); // a=8, r=0, g=0, b=8

    FILE* f = fopen(FT81X_TEST_DATA "/photo.jpg", "rb");
    CHECK(f != nullptr);
    if (f)
    {
        std::vector<uint8_t> jpeg;
        uint8_t chunk[4096];
        size_t n;
        while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0)
            jpeg.insert(jpeg.end(), chunk, chunk + n);
        fclose(f);
        props = loadImage(jpeg, 350000);
        CHECK(props[1] == 160 && props[2] == 120);
        CHECK(props[0] == 350000 + 160 * 120 * 2); // RGB565
        CHECK(chip.stats().imageErrors == 0);
        // Show both images and take a snapshot as cDisplay::doScreenShot.
        std::vector<uint32_t> list = {
            CLEAR_COLOR_RGB(30, 30, 30), CLEAR(1, 1, 1),
            BITMAP_HANDLE(1), BITMAP_SOURCE(350000), BITMAP_LAYOUT(RGB565, 320, 120),
            BITMAP_SIZE(NEAREST, BORDER, BORDER, 160, 120),
            BITMAP_HANDLE(2), BITMAP_SOURCE(300000), BITMAP_LAYOUT(ARGB4, 80, 30),
            BITMAP_SIZE(NEAREST, BORDER, BORDER, 40, 30),
            BEGIN(BITMAPS), VERTEX2II(20, 20, 1, 0), VERTEX2II(200, 20, 2, 0), END(), FT_DISPLAY(),
        };
        board.show(list);
        save("copro-loadimage", chip.framebuffer());
        d.beginCoProList();
        d.WriteData32(CMD_SNAPSHOT2);
        d.WriteData32(0x20);
        d.WriteData32(600000);
        d.WriteData32((0u << 16) | 0);
        d.WriteData32((240u << 16) | 1600);
        d.IncCMDOffset(20);
        d.endCoProList();
        d.awaitCoProEmpty();
        uint8_t px[4];
        d.readDataRAMG(px, 4, 600000 + (30 * 800 + 30) * 4);
        const uint32_t shown = chip.framebuffer()[30 * 800 + 30];
        CHECK(px[2] == (shown & 255) && px[1] == ((shown >> 8) & 255) && px[0] == ((shown >> 16) & 255));
    }
}

void renderScenes()
{
    scenes::Board board;
    board.loadUi();
    for (const scenes::Scene& s : scenes::uiScenes())
    {
        CHECK(!s.list.empty() && s.list.size() <= 2048);
        board.show(s.list);
        save("ui-" + s.name, board.chip.framebuffer());
    }
    // Start screen: the logo's L8 pixels are drawn white with their alpha
    // over black; the logo's first column is at x = 320.
    board.show(scenes::startScreen().list);
    const uint32_t* fb = board.chip.framebuffer();
    bool logoVisible = false;
    for (int x = 320; x < 480; x++)
        logoVisible |= rgb(fb, x, 186) != 0;
    CHECK(logoVisible);
    CHECK(rgb(fb, 319, 186) == 0 && rgb(fb, 480, 186) == 0);
    // Battery: 65% fill is green.
    board.show(scenes::batteryScreen().list);
    CHECK(rgb(board.chip.framebuffer(), 380, 240) == 0x00FF00);

    // Banded rendering in threads gives the same pixels.
    for (const scenes::Scene& s : { scenes::patternScreen(), scenes::blending() })
    {
        board.chip.setRenderThreads(1);
        board.show(s.list);
        const std::vector<uint32_t> single(board.chip.framebuffer(), board.chip.framebuffer() + 800 * 480);
        board.chip.setRenderThreads(4);
        board.chip.render();
        CHECK(memcmp(single.data(), board.chip.framebuffer(), single.size() * 4) == 0);
        board.chip.setRenderThreads(1);
    }

    for (const scenes::Scene& s : { scenes::primitives(), scenes::blending() })
    {
        board.show(s.list);
        save("dl-" + s.name, board.chip.framebuffer());
    }
    const scenes::Scene formats = scenes::bitmapFormats(board.chip);
    board.show(formats.list);
    save("dl-" + formats.name, board.chip.framebuffer());
}
} // namespace

int main(int argc, char** argv)
{
    if (argc > 1)
        outputDir = argv[1];
    mkdir(outputDir.c_str(), 0755);

    testDisplayListRules();
    testBlendingAndStencil();
    testBitmapsExact();
    testDriverAndCoprocessor();
    renderScenes();

    printf("%d checks, %d failed; images in %s\n", checks, failures, outputDir.c_str());
    return failures == 0 ? 0 : 1;
}
