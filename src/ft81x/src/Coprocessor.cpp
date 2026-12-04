#include "Coprocessor.h"

#include "Chip.h"
#include "ImageDecode.h"

#include <math.h>
#include <string.h>

#include <algorithm>

namespace ft81x
{
namespace
{
constexpr uint32_t kCmdBase = 0xFFFFFF00;
constexpr uint32_t kRingMask = kRamCmdSize - 1;

enum Command : uint8_t
{
    kDlStart = 0x00,
    kSwap = 0x01,
    kInterrupt = 0x02,
    kBgColor = 0x09,
    kFgColor = 0x0A,
    kGradient = 0x0B,
    kText = 0x0C,
    kButton = 0x0D,
    kKeys = 0x0E,
    kProgress = 0x0F,
    kSlider = 0x10,
    kScrollbar = 0x11,
    kToggle = 0x12,
    kGauge = 0x13,
    kClock = 0x14,
    kCalibrate = 0x15,
    kSpinner = 0x16,
    kStop = 0x17,
    kMemCrc = 0x18,
    kRegRead = 0x19,
    kMemWrite = 0x1A,
    kMemSet = 0x1B,
    kMemZero = 0x1C,
    kMemCpy = 0x1D,
    kAppend = 0x1E,
    kSnapshot = 0x1F,
    kTouchTransform = 0x20,
    kBitmapTransform = 0x21,
    kInflate = 0x22,
    kGetPtr = 0x23,
    kLoadImage = 0x24,
    kGetProps = 0x25,
    kLoadIdentity = 0x26,
    kTranslate = 0x27,
    kScale = 0x28,
    kRotate = 0x29,
    kSetMatrix = 0x2A,
    kSetFont = 0x2B,
    kTrack = 0x2C,
    kDial = 0x2D,
    kNumber = 0x2E,
    kScreenSaver = 0x2F,
    kSketch = 0x30,
    kLogo = 0x31,
    kColdStart = 0x32,
    kGetMatrix = 0x33,
    kGradColor = 0x34,
    kCSketch = 0x35,
    kSetRotate = 0x36,
    kSnapshot2 = 0x37,
    kSetBase = 0x38,
    kMediaFifo = 0x39,
    kPlayVideo = 0x3A,
    kSetFont2 = 0x3B,
    kSetScratch = 0x3C,
    kRomFontCmd = 0x3F,
    kVideoStart = 0x40,
    kVideoFrame = 0x41,
    kSync = 0x42,
    kSetBitmap = 0x43,
};

constexpr uint32_t kOptMono = 1;
constexpr uint32_t kOptNoDl = 2;
constexpr uint32_t kOptMediaFifo = 16;
constexpr uint32_t kOptSigned = 256;
constexpr uint32_t kOptCenterX = 512;
constexpr uint32_t kOptCenterY = 1024;
constexpr uint32_t kOptRightX = 2048;

// Parameter words after the opcode (-1: unknown) and whether a string follows.
int parameterWords(uint8_t command, bool& string)
{
    string = false;
    switch (command)
    {
        case kDlStart:
        case kSwap:
        case kStop:
        case kLoadIdentity:
        case kSetMatrix:
        case kScreenSaver:
        case kLogo:
        case kColdStart:
        case kVideoStart:
        case kSync: return 0;
        case kInterrupt:
        case kBgColor:
        case kFgColor:
        case kCalibrate:
        case kSnapshot:
        case kInflate:
        case kGetPtr:
        case kRotate:
        case kGradColor:
        case kSetRotate:
        case kSetBase:
        case kPlayVideo:
        case kSetScratch: return 1;
        case kSpinner:
        case kRegRead:
        case kMemWrite:
        case kMemZero:
        case kAppend:
        case kLoadImage:
        case kTranslate:
        case kScale:
        case kSetFont:
        case kMediaFifo:
        case kRomFontCmd:
        case kVideoFrame: return 2;
        case kText: string = true; return 2;
        case kButton:
        case kKeys:
        case kToggle: string = true; return 3;
        case kMemCrc:
        case kMemSet:
        case kMemCpy:
        case kGetProps:
        case kTrack:
        case kDial:
        case kNumber:
        case kSetFont2:
        case kSetBitmap: return 3;
        case kGradient:
        case kProgress:
        case kSlider:
        case kScrollbar:
        case kGauge:
        case kClock:
        case kSketch:
        case kCSketch:
        case kSnapshot2: return 4;
        case kGetMatrix: return 6;
        case kTouchTransform:
        case kBitmapTransform: return 13;
        default: return -1;
    }
}

uint32_t bitsPerPixel(uint32_t format)
{
    switch (format)
    {
        case 0:
        case 6:
        case 7: return 16;
        case 1: return 1;
        case 2: return 4;
        case 17: return 2;
        default: return 8;
    }
}

uint32_t crc32(const uint8_t* data, uint32_t size)
{
    uint32_t crc = 0xFFFFFFFF;
    for (uint32_t i = 0; i < size; i++)
    {
        crc ^= data[i];
        for (int k = 0; k < 8; k++)
        {
            crc = (crc >> 1) ^ (0xEDB88320 & (0u - (crc & 1)));
        }
    }
    return ~crc;
}

int16_t lo16(uint32_t v)
{
    return (int16_t)(v & 0xFFFF);
}
int16_t hi16(uint32_t v)
{
    return (int16_t)(v >> 16);
}
} // namespace

Coprocessor::Coprocessor(Chip& chip) : chip(chip)
{
    reset();
}

void Coprocessor::reset()
{
    const uint8_t* space = chip.space();
    const uint32_t table = space[kRomFontAddr] | (space[kRomFontAddr + 1] << 8) |
                           (space[kRomFontAddr + 2] << 16) | ((uint32_t)space[kRomFontAddr + 3] << 24);
    for (uint32_t i = 0; i < 32; i++)
    {
        fonts[i] = i >= 16 ? table + (i - 16) * 148 : 0;
    }
    numberBase = 10;
    matrix[0] = 65536;
    matrix[1] = 0;
    matrix[2] = 0;
    matrix[3] = 0;
    matrix[4] = 65536;
    matrix[5] = 0;
    mode = Stream::kNone;
    buffer.clear();
}

uint32_t Coprocessor::available() const
{
    return (chip.reg(reg::kCmdWrite) - chip.reg(reg::kCmdRead)) & kRingMask;
}

uint8_t Coprocessor::peek8(uint32_t offset) const
{
    return chip.commandRing()[(chip.reg(reg::kCmdRead) + offset) & kRingMask];
}

uint32_t Coprocessor::peek32(uint32_t offset) const
{
    return peek8(offset) | (peek8(offset + 1) << 8) | (peek8(offset + 2) << 16) | ((uint32_t)peek8(offset + 3) << 24);
}

void Coprocessor::poke32(uint32_t offset, uint32_t value)
{
    uint8_t* ring = chip.commandRing();
    const uint32_t at = chip.reg(reg::kCmdRead) + offset;
    for (int i = 0; i < 4; i++)
    {
        ring[(at + i) & kRingMask] = (uint8_t)(value >> (8 * i));
    }
}

void Coprocessor::advance(uint32_t bytes)
{
    chip.setReg(reg::kCmdRead, (chip.reg(reg::kCmdRead) + bytes) & kRingMask);
}

void Coprocessor::dl(uint32_t word)
{
    const uint32_t offset = chip.reg(reg::kCmdDl) & (kRamDlSize - 1);
    chip.backList()[offset >> 2] = word;
    chip.setReg(reg::kCmdDl, (offset + 4) & (kRamDlSize - 1));
}

void Coprocessor::run()
{
    for (;;)
    {
        if (mode != Stream::kNone)
        {
            if (!stream())
            {
                return;
            }
            continue;
        }
        const uint32_t avail = available();
        if (avail < 4)
        {
            return;
        }
        const uint32_t op = peek32(0);
        if ((op & 0xFFFFFF00) != kCmdBase)
        {
            dl(op);
            advance(4);
            continue;
        }
        bool hasString = false;
        const int words = parameterWords((uint8_t)op, hasString);
        if (words < 0)
        {
            chip.stats.faults++;
            advance(4);
            continue;
        }
        uint32_t size = 4 + 4 * words;
        if (avail < size)
        {
            return;
        }
        uint32_t params[13];
        for (int i = 0; i < words; i++)
        {
            params[i] = peek32(4 + 4 * i);
        }
        char textBuffer[kRamCmdSize];
        if (hasString)
        {
            uint32_t length = 0;
            while (size + length < avail && peek8(size + length) != 0)
            {
                textBuffer[length] = (char)peek8(size + length);
                length++;
            }
            if (size + length >= avail)
            {
                return; // the end of the string has not arrived
            }
            textBuffer[length] = 0;
            size += (length + 1 + 3) & ~3u;
            if (avail < size)
            {
                return;
            }
        }
        chip.stats.coprocessorCommands++;
        execute((uint8_t)op, params, textBuffer);
        advance(size);
    }
}

void Coprocessor::execute(uint32_t op, const uint32_t* p, const char* s)
{
    switch (op)
    {
        case kDlStart:
            chip.setReg(reg::kCmdDl, 0);
            break;
        case kSwap: chip.swap(); break;
        case kText: text(lo16(p[0]), hi16(p[0]), lo16(p[1]), (uint16_t)hi16(p[1]), s, 0); break;
        case kNumber: number(lo16(p[0]), hi16(p[0]), lo16(p[1]), (uint16_t)hi16(p[1]), (int32_t)p[2]); break;
        case kGradient: gradient(lo16(p[0]), hi16(p[0]), p[1], lo16(p[2]), hi16(p[2]), p[3]); break;
        case kSetBase: numberBase = p[0]; break;
        case kSetBitmap: setBitmap(p[0], p[1] & 0xFFFF, p[1] >> 16, p[2] & 0xFFFF); break;
        case kSetFont: fonts[p[0] & 31] = p[1]; break;
        case kSetFont2:
            fonts[p[0] & 31] = p[1];
            bindFont(p[0] & 31, p[2]);
            break;
        case kRomFontCmd:
        {
            const uint32_t slot = p[1];
            if (slot >= 16 && slot <= 34)
            {
                const uint8_t* space = chip.space();
                const uint32_t table = space[kRomFontAddr] | (space[kRomFontAddr + 1] << 8) |
                                       (space[kRomFontAddr + 2] << 16) |
                                       ((uint32_t)space[kRomFontAddr + 3] << 24);
                fonts[p[0] & 31] = table + (slot - 16) * 148;
                bindFont(p[0] & 31, 0);
            }
            break;
        }
        case kMemCpy:
        {
            uint8_t* space = chip.space();
            memmove(space + (p[0] & kSpaceMask), space + (p[1] & kSpaceMask),
                    std::min<uint32_t>(p[2], kSpaceSize - std::max(p[0] & kSpaceMask, p[1] & kSpaceMask)));
            break;
        }
        case kMemSet:
        case kMemZero:
        {
            const uint32_t ptr = p[0] & kSpaceMask;
            const uint32_t num = op == kMemSet ? p[2] : p[1];
            const uint8_t value = op == kMemSet ? (uint8_t)p[1] : 0;
            if (ptr < kRamGSize)
            {
                memset(chip.space() + ptr, value, std::min(num, kRamGSize - ptr));
            }
            break;
        }
        case kMemCrc: poke32(12, crc32(chip.space() + (p[0] & kSpaceMask), std::min(p[1], kSpaceSize - (p[0] & kSpaceMask)))); break;
        case kRegRead:
        {
            uint32_t value = 0;
            chip.read(p[0], (uint8_t*)&value, 4);
            poke32(8, value);
            break;
        }
        case kAppend:
        {
            const uint8_t* src = chip.space() + (p[0] & kSpaceMask);
            for (uint32_t i = 0; i + 4 <= p[1]; i += 4)
            {
                dl(src[i] | (src[i + 1] << 8) | (src[i + 2] << 16) | ((uint32_t)src[i + 3] << 24));
            }
            break;
        }
        case kGetPtr: poke32(4, lastPointer); break;
        case kGetProps:
            poke32(4, lastPointer);
            poke32(8, imageWidth);
            poke32(12, imageHeight);
            break;
        case kMemWrite:
            streamTarget = p[0];
            streamRemaining = p[1];
            mode = Stream::kMemWrite;
            buffer.clear();
            break;
        case kLoadImage:
            streamTarget = p[0] & kSpaceMask;
            streamOptions = p[1];
            if (streamOptions & kOptMediaFifo)
            {
                chip.stats.skippedCommands++;
                break;
            }
            mode = Stream::kImage;
            buffer.clear();
            break;
        case kInflate:
            streamTarget = p[0] & kSpaceMask;
            mode = Stream::kInflate;
            buffer.clear();
            break;
        case kSnapshot: snapshot(6, p[0], 0, 0, kWidth, kHeight); break;
        case kSnapshot2: snapshot(p[0], p[1], lo16(p[2]), hi16(p[2]), lo16(p[3]), hi16(p[3])); break;
        case kLoadIdentity:
            matrix[0] = 65536;
            matrix[1] = 0;
            matrix[2] = 0;
            matrix[3] = 0;
            matrix[4] = 65536;
            matrix[5] = 0;
            break;
        case kTranslate:
        {
            const int64_t tx = (int32_t)p[0];
            const int64_t ty = (int32_t)p[1];
            matrix[2] += (matrix[0] * tx + matrix[1] * ty) >> 16;
            matrix[5] += (matrix[3] * tx + matrix[4] * ty) >> 16;
            break;
        }
        case kScale:
        {
            const int64_t sx = (int32_t)p[0];
            const int64_t sy = (int32_t)p[1];
            matrix[0] = (matrix[0] * sx) >> 16;
            matrix[3] = (matrix[3] * sx) >> 16;
            matrix[1] = (matrix[1] * sy) >> 16;
            matrix[4] = (matrix[4] * sy) >> 16;
            break;
        }
        case kRotate:
        {
            const double angle = (double)p[0] * 2 * M_PI / 65536.0;
            const int64_t c = (int64_t)llround(cos(angle) * 65536);
            const int64_t sn = (int64_t)llround(sin(angle) * 65536);
            const int64_t a = matrix[0], b = matrix[1], d = matrix[3], e = matrix[4];
            matrix[0] = (a * c + b * sn) >> 16;
            matrix[1] = (-a * sn + b * c) >> 16;
            matrix[3] = (d * c + e * sn) >> 16;
            matrix[4] = (-d * sn + e * c) >> 16;
            break;
        }
        case kSetMatrix:
        {
            // The list wants screen-to-bitmap: the inverse.
            const double a = matrix[0] / 65536.0, b = matrix[1] / 65536.0, c = matrix[2] / 65536.0;
            const double d = matrix[3] / 65536.0, e = matrix[4] / 65536.0, f = matrix[5] / 65536.0;
            const double det = a * e - b * d;
            if (fabs(det) < 1e-9)
            {
                break;
            }
            const double ia = e / det, ib = -b / det, id = -d / det, ie = a / det;
            const double ic = -(ia * c + ib * f);
            const double iff = -(id * c + ie * f);
            dl(0x15000000 | ((uint32_t)lround(ia * 256) & 0x1FFFF));
            dl(0x16000000 | ((uint32_t)lround(ib * 256) & 0x1FFFF));
            dl(0x17000000 | ((uint32_t)lround(ic * 256) & 0xFFFFFF));
            dl(0x18000000 | ((uint32_t)lround(id * 256) & 0x1FFFF));
            dl(0x19000000 | ((uint32_t)lround(ie * 256) & 0x1FFFF));
            dl(0x1A000000 | ((uint32_t)lround(iff * 256) & 0xFFFFFF));
            break;
        }
        case kGetMatrix:
            for (int i = 0; i < 6; i++)
            {
                poke32(4 + 4 * i, (uint32_t)matrix[i]);
            }
            break;
        case kSetRotate: chip.setReg(reg::kRotate, p[0] & 7); break;
        case kColdStart: reset(); break;
        case kInterrupt:
        case kBgColor:
        case kFgColor:
        case kGradColor:
        case kSync:
        case kSetScratch:
        case kStop:
        case kTrack: break;
        default: chip.stats.skippedCommands++; break; // widgets, video, touch
    }
}

bool Coprocessor::stream()
{
    const uint32_t avail = available();
    if (avail == 0)
    {
        return false;
    }
    if (mode == Stream::kSkip)
    {
        const uint32_t n = std::min(avail, streamRemaining);
        advance(n);
        streamRemaining -= n;
        if (streamRemaining == 0)
        {
            mode = Stream::kNone;
        }
        return true;
    }
    if (mode == Stream::kMemWrite)
    {
        const uint32_t n = std::min(avail, streamRemaining);
        for (uint32_t i = 0; i < n; i++)
        {
            const uint8_t byte = peek8(i);
            chip.write(streamTarget + (uint32_t)buffer.size(), &byte, 1);
            buffer.push_back(0); // counts the bytes written
        }
        advance(n);
        streamRemaining -= n;
        if (streamRemaining == 0)
        {
            mode = Stream::kSkip;
            streamRemaining = (4 - (buffer.size() & 3)) & 3;
            if (streamRemaining == 0)
            {
                mode = Stream::kNone;
            }
        }
        return true;
    }

    const size_t before = buffer.size();
    for (uint32_t i = 0; i < avail; i++)
    {
        buffer.push_back(peek8(i));
    }
    if (mode == Stream::kImage)
    {
        const size_t length = imageLength(buffer);
        if (length == 0)
        {
            advance(avail);
            return false;
        }
        if (length == (size_t)-1)
        {
            // Not an image: the chip faults. Drop what came.
            chip.stats.imageErrors++;
            advance(avail);
            mode = Stream::kNone;
            return true;
        }
        const size_t padded = (length + 3) & ~(size_t)3;
        buffer.resize(length);
        const uint32_t take = (uint32_t)std::min<size_t>(avail, padded - before);
        advance(take);
        finishImage();
        const size_t taken = before + take;
        mode = taken < padded ? Stream::kSkip : Stream::kNone;
        streamRemaining = (uint32_t)(padded - taken);
        return true;
    }
    // Inflate: the stream ends where it decodes.
    advance(avail);
    std::vector<uint8_t> out;
    if (inflate(buffer, out))
    {
        const uint32_t n = std::min<uint32_t>((uint32_t)out.size(), kSpaceSize - streamTarget);
        memcpy(chip.space() + streamTarget, out.data(), n);
        lastPointer = streamTarget + n;
        mode = Stream::kNone;
        return true;
    }
    return false;
}

void Coprocessor::finishImage()
{
    DecodedImage image;
    if (!decodeImage(buffer, (streamOptions & kOptMono) != 0, image))
    {
        chip.stats.imageErrors++;
        return;
    }
    chip.stats.imagesDecoded++;
    const uint32_t n = std::min<uint32_t>((uint32_t)image.bytes.size(), kRamGSize - std::min(streamTarget, kRamGSize));
    memcpy(chip.space() + streamTarget, image.bytes.data(), n);
    lastPointer = streamTarget + (uint32_t)image.bytes.size();
    imageWidth = image.width;
    imageHeight = image.height;
    if (!(streamOptions & kOptNoDl))
    {
        setBitmap(streamTarget, image.format, image.width, image.height);
    }
}

void Coprocessor::setBitmap(uint32_t source, uint32_t format, uint32_t width, uint32_t height)
{
    const uint32_t stride = (width * bitsPerPixel(format) + 7) / 8;
    dl(0x01000000 | (source & 0x3FFFFF));
    dl(0x29000000 | ((width >> 9) << 2) | (height >> 9));
    dl(0x08000000 | ((width & 511) << 9) | (height & 511));
    dl(0x28000000 | ((stride >> 10) << 2) | (height >> 9));
    dl(0x07000000 | ((format & 31) << 19) | ((stride & 1023) << 9) | (height & 511));
}

void Coprocessor::bindFont(uint32_t font, uint32_t firstChar)
{
    const uint8_t* m = chip.space() + (fonts[font] & kSpaceMask);
    auto get = [&](int at) { return m[at] | (m[at + 1] << 8) | (m[at + 2] << 16) | ((uint32_t)m[at + 3] << 24); };
    const uint32_t format = get(128);
    const uint32_t stride = get(132);
    const uint32_t width = get(136);
    const uint32_t height = get(140);
    const uint32_t source = get(144) - firstChar * stride * height;
    dl(0x05000000 | font);
    dl(0x01000000 | (source & 0x3FFFFF));
    dl(0x28000000 | ((stride >> 10) << 2) | (height >> 9));
    dl(0x07000000 | ((format & 31) << 19) | ((stride & 1023) << 9) | (height & 511));
    dl(0x29000000 | ((width >> 9) << 2) | (height >> 9));
    dl(0x08000000 | ((width & 511) << 9) | (height & 511));
}

void Coprocessor::text(int32_t x, int32_t y, uint32_t font, uint32_t options, const char* s, uint32_t length)
{
    font &= 31;
    if (fonts[font] == 0)
    {
        chip.stats.skippedCommands++;
        return;
    }
    const uint8_t* metrics = chip.space() + (fonts[font] & kSpaceMask);
    const uint32_t count = length ? length : (uint32_t)strlen(s);
    const uint8_t* chars = (const uint8_t*)s;
    int32_t width = -1; // the chip aligns by the width less the last column
    for (uint32_t i = 0; i < count; i++)
    {
        width += metrics[chars[i]];
    }
    if (options & kOptCenterX)
    {
        x -= width >> 1;
    }
    if (options & kOptRightX)
    {
        x -= width;
    }
    if (options & kOptCenterY)
    {
        y -= metrics[140] / 2;
    }
    dl(0x22000000); // SAVE_CONTEXT
    dl(0x27000002); // VERTEX_FORMAT(2)
    dl(0x05000000 | font);
    dl(0x1F000001); // BEGIN(BITMAPS)
    for (uint32_t i = 0; i < count; i++)
    {
        const uint32_t cell = chars[i] & 127;
        if (x >= 0 && x < 512 && y >= 0 && y < 512)
        {
            dl(0x80000000 | ((uint32_t)x << 21) | ((uint32_t)y << 12) | (font << 7) | cell);
        }
        else
        {
            dl(0x06000000 | cell);
            dl(0x40000000 | (((uint32_t)(x * 4) & 0x7FFF) << 15) | ((uint32_t)(y * 4) & 0x7FFF));
        }
        x += metrics[chars[i]];
    }
    dl(0x23000000); // RESTORE_CONTEXT
}

void Coprocessor::number(int32_t x, int32_t y, uint32_t font, uint32_t options, int32_t n)
{
    static const char kDigits[] = "0123456789ABCDEF";
    char text[40];
    char* end = text + sizeof(text) - 1;
    char* out = end;
    *out = 0;
    uint32_t value = (uint32_t)n;
    const bool negative = (options & kOptSigned) && n < 0;
    if (negative)
    {
        value = 0u - value;
    }
    const uint32_t base = (numberBase >= 2 && numberBase <= 16) ? numberBase : 10;
    uint32_t wanted = std::min<uint32_t>(options & 255, 32);
    uint32_t produced = 0;
    do
    {
        *--out = kDigits[value % base];
        value /= base;
        produced++;
    } while (wanted ? produced < wanted : (value != 0 && produced < 32));
    if (negative)
    {
        *--out = '-';
    }
    this->text(x, y, font, options, out, (uint32_t)(end - out));
}

void Coprocessor::gradient(int32_t x0, int32_t y0, uint32_t rgb0, int32_t x1, int32_t y1, uint32_t rgb1)
{
    // The ramp bitmap in ROM stretched along the line, as the chip does it.
    const int32_t dx = x1 - x0;
    const int32_t dy = y1 - y0;
    const int32_t lengthSquared = dx * dx + dy * dy;
    dl(0x22000000);
    if (lengthSquared == 0)
    {
        dl(0x1501FFFF);
        dl(0x1601FFFF);
        dl(0x1801FFFF);
        dl(0x1901FFFF);
        dl(0x17FFFFFF);
        dl(0x1AFFFFFF);
    }
    else
    {
        const int32_t a = dx * 65536 / lengthSquared;
        const int32_t b = dy * 65536 / lengthSquared;
        const int64_t dot = (int64_t)x0 * dx + (int64_t)y0 * dy;
        const int32_t c = (int32_t)(((int64_t)0x8000 * lengthSquared - dot * 65536) / lengthSquared);
        dl(0x15000000 | ((uint32_t)a & 0x1FFFF));
        dl(0x16000000 | ((uint32_t)b & 0x1FFFF));
        dl(0x18000000);
        dl(0x19000000);
        dl(0x17000000 | ((uint32_t)c & 0xFFFFFF));
        dl(0x1A000000);
    }
    uint32_t low = 0, up = 0, down = 0;
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        const uint32_t v0 = (rgb0 >> shift) & 255;
        const uint32_t v1 = (rgb1 >> shift) & 255;
        low |= (v0 < v1 ? v0 : v1) << shift;
        up |= (v1 > v0 ? v1 - v0 : 0) << shift;
        down |= (v0 > v1 ? v0 - v1 : 0) << shift;
    }
    dl(0x0500000F);
    dl(0x01000000 | kRomGradientRamp);
    dl(0x28000000);
    dl(0x071C0001);
    dl(0x29000000);
    dl(0x08040000);
    dl(0x04000000 | (low & 0xFFFFFF));
    dl(0x100000FF);
    dl(0x0B000008);
    dl(0x2000000F);
    dl(0x1F000001);
    dl(0x80000780);
    dl(0x2000000E);
    if (up & 0xFFFFFF)
    {
        dl(0x04000000 | (up & 0xFFFFFF));
        dl(0x0B000019);
        dl(0x80000780);
    }
    if (down & 0xFFFFFF)
    {
        dl(0x04000000 | (down & 0xFFFFFF));
        dl(0x0B000029);
        dl(0x80000780);
    }
    dl(0x23000000);
}

void Coprocessor::snapshot(uint32_t format, uint32_t ptr, int32_t x, int32_t y, int32_t w, int32_t h)
{
    const uint32_t* fb = chip.framebuffer();
    uint8_t* space = chip.space();
    const bool argb8 = format == 0x20;
    const int32_t pixels = argb8 ? w / 2 : w;
    uint32_t at = ptr & kSpaceMask;
    for (int32_t row = 0; row < h; row++)
    {
        for (int32_t col = 0; col < pixels; col++)
        {
            const int32_t sx = x + col;
            const int32_t sy = y + row;
            const uint32_t p = (sx >= 0 && sx < kWidth && sy >= 0 && sy < kHeight) ? fb[sy * kWidth + sx] : 0;
            const uint32_t r = p & 255, g = (p >> 8) & 255, b = (p >> 16) & 255, a = p >> 24;
            if (argb8)
            {
                if (at + 4 <= kRamGSize)
                {
                    space[at] = (uint8_t)b;
                    space[at + 1] = (uint8_t)g;
                    space[at + 2] = (uint8_t)r;
                    space[at + 3] = (uint8_t)a;
                }
                at += 4;
                continue;
            }
            uint16_t v;
            if (format == 6)
            {
                v = (uint16_t)(((a >> 4) << 12) | ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4));
            }
            else
            {
                v = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            }
            if (at + 2 <= kRamGSize)
            {
                space[at] = (uint8_t)v;
                space[at + 1] = (uint8_t)(v >> 8);
            }
            at += 2;
        }
    }
}
} // namespace ft81x
