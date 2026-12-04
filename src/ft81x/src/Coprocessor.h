#ifndef FT81X_COPROCESSOR_H_
#define FT81X_COPROCESSOR_H_

#include <stdint.h>

#include <vector>

namespace ft81x
{
class Chip;

// Runs the command ring (RAM_CMD) from REG_CMD_READ to REG_CMD_WRITE.
// A command whose parameters or data have not all arrived waits for the
// next write, like on the chip.
class Coprocessor
{
  public:
    explicit Coprocessor(Chip& chip);
    void reset();
    void run();

  private:
    enum class Stream
    {
        kNone,
        kImage,
        kInflate,
        kMemWrite,
        kSkip, // padding after streamed data
    };

    uint32_t available() const;
    uint32_t peek32(uint32_t offset) const;
    uint8_t peek8(uint32_t offset) const;
    void poke32(uint32_t offset, uint32_t value);
    void advance(uint32_t bytes);
    // Feeds streamed data; returns false while it waits for more.
    bool stream();

    void execute(uint32_t op, const uint32_t* p, const char* text);
    void dl(uint32_t word);
    void text(int32_t x, int32_t y, uint32_t font, uint32_t options, const char* s, uint32_t length);
    void number(int32_t x, int32_t y, uint32_t font, uint32_t options, int32_t n);
    void gradient(int32_t x0, int32_t y0, uint32_t rgb0, int32_t x1, int32_t y1, uint32_t rgb1);
    void setBitmap(uint32_t source, uint32_t format, uint32_t width, uint32_t height);
    void bindFont(uint32_t font, uint32_t firstChar);
    void snapshot(uint32_t format, uint32_t ptr, int32_t x, int32_t y, int32_t w, int32_t h);
    void finishImage();
    void finishInflate();

    Chip& chip;
    uint32_t fonts[32];   // metric block address per bitmap handle
    uint32_t numberBase = 10;
    int64_t matrix[6];    // bitmap-to-screen, 16.16
    uint32_t lastPointer = 0;
    uint32_t imageWidth = 0;
    uint32_t imageHeight = 0;

    Stream mode = Stream::kNone;
    std::vector<uint8_t> buffer;
    uint32_t streamTarget = 0;  // RAM_G address the data goes to
    uint32_t streamOptions = 0;
    uint32_t streamRemaining = 0;
};
} // namespace ft81x

#endif
