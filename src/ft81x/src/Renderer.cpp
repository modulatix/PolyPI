// Display-list interpreter and rasterizer.
//
// Conventions (chosen to match how the Tracker UI uses the chip):
// - A pixel's centre is at integer coordinates: pixel (x, y) is sampled at
//   (x, y) in vertex space.
// - LINE_WIDTH and POINT_SIZE are radii (the chip's definition). Lines are
//   capsules, points discs, rectangles the box between the two vertices grown
//   by the radius, with round corners. Coverage of a pixel at distance d from
//   the shape's core is clamp(r + 0.5 - d, 0, 1).
// - Radii below half a pixel are taken as half a pixel, so that the thin
//   separators the UI draws with LINE_WIDTH(1) stay visible as one pixel.

#include "Chip.h"

#include <math.h>
#include <string.h>

#include <algorithm>

namespace ft81x
{
namespace
{
enum Primitive : uint8_t
{
    kBitmaps = 1,
    kPoints = 2,
    kLines = 3,
    kLineStrip = 4,
    kEdgeStripR = 5,
    kEdgeStripL = 6,
    kEdgeStripA = 7,
    kEdgeStripB = 8,
    kRects = 9,
};

enum Format : uint8_t
{
    kARGB1555 = 0,
    kL1 = 1,
    kL4 = 2,
    kL8 = 3,
    kRGB332 = 4,
    kARGB2 = 5,
    kARGB4 = 6,
    kRGB565 = 7,
    kPaletted = 8,
    kPaletted565 = 14,
    kPaletted4444 = 15,
    kPaletted8 = 16,
    kL2 = 17,
};

inline uint32_t bitsPerPixel(uint8_t format)
{
    switch (format)
    {
        case kL1: return 1;
        case kL2: return 2;
        case kL4: return 4;
        case kARGB1555:
        case kARGB4:
        case kRGB565: return 16;
        default: return 8;
    }
}

inline uint32_t div255(uint32_t v)
{
    return (v + 128 + ((v + 128) >> 8)) >> 8;
}

inline int32_t signExtend(uint32_t value, int bits)
{
    const uint32_t shift = 32 - bits;
    return (int32_t)(value << shift) >> shift;
}

inline bool compare(uint8_t func, uint32_t a, uint32_t b)
{
    switch (func)
    {
        case 0: return false;
        case 1: return a < b;
        case 2: return a <= b;
        case 3: return a > b;
        case 4: return a >= b;
        case 5: return a == b;
        case 6: return a != b;
        default: return true;
    }
}

inline uint32_t blendFactor(uint8_t f, uint32_t sa, uint32_t da)
{
    switch (f)
    {
        case 0: return 0;
        case 1: return 255;
        case 2: return sa;
        case 3: return da;
        case 4: return 255 - sa;
        case 5: return 255 - da;
        default: return 0;
    }
}

// Default blend (SRC_ALPHA, ONE_MINUS_SRC_ALPHA) of a colour into a pixel.
inline void blendOver(uint32_t& d, uint32_t r, uint32_t g, uint32_t b, uint32_t a)
{
    const uint32_t ia = 255 - a;
    const uint32_t nr = div255(r * a + (d & 255) * ia);
    const uint32_t ng = div255(g * a + ((d >> 8) & 255) * ia);
    const uint32_t nb = div255(b * a + ((d >> 16) & 255) * ia);
    const uint32_t na = div255(a * a + (d >> 24) * ia);
    d = nr | (ng << 8) | (nb << 16) | (na << 24);
}

inline uint32_t expand5(uint32_t v)
{
    return (v << 3) | (v >> 2);
}
inline uint32_t expand6(uint32_t v)
{
    return (v << 2) | (v >> 4);
}

inline uint32_t argb(uint32_t a, uint32_t r, uint32_t g, uint32_t b)
{
    return (a << 24) | (r << 16) | (g << 8) | b;
}

inline uint32_t read16(const uint8_t* p)
{
    return p[0] | (p[1] << 8);
}

// One texel as 0xAARRGGBB. `row` is the address of the texel row.
inline uint32_t fetch(const uint8_t* space, uint8_t format, uint32_t row, uint32_t u, uint32_t palette)
{
    switch (format)
    {
        case kL1:
        {
            const uint8_t byte = space[(row + (u >> 3)) & kSpaceMask];
            return ((byte >> (7 - (u & 7))) & 1) ? 0xFFFFFFFF : 0x00FFFFFF;
        }
        case kL2:
        {
            const uint8_t byte = space[(row + (u >> 2)) & kSpaceMask];
            return ((((byte >> (6 - 2 * (u & 3))) & 3) * 85) << 24) | 0xFFFFFF;
        }
        case kL4:
        {
            const uint8_t byte = space[(row + (u >> 1)) & kSpaceMask];
            const uint32_t v = (u & 1) ? (byte & 15) : (byte >> 4);
            return ((v * 17) << 24) | 0xFFFFFF;
        }
        case kL8: return ((uint32_t)space[(row + u) & kSpaceMask] << 24) | 0xFFFFFF;
        case kRGB332:
        {
            const uint32_t v = space[(row + u) & kSpaceMask];
            return argb(255, ((v >> 5) & 7) * 255 / 7, ((v >> 2) & 7) * 255 / 7, (v & 3) * 85);
        }
        case kARGB2:
        {
            const uint32_t v = space[(row + u) & kSpaceMask];
            return argb((v >> 6) * 85, ((v >> 4) & 3) * 85, ((v >> 2) & 3) * 85, (v & 3) * 85);
        }
        case kARGB4:
        {
            const uint32_t v = read16(space + ((row + 2 * u) & kSpaceMask));
            return argb((v >> 12) * 17, ((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17);
        }
        case kRGB565:
        {
            const uint32_t v = read16(space + ((row + 2 * u) & kSpaceMask));
            return argb(255, expand5(v >> 11), expand6((v >> 5) & 63), expand5(v & 31));
        }
        case kARGB1555:
        {
            const uint32_t v = read16(space + ((row + 2 * u) & kSpaceMask));
            return argb((v & 0x8000) ? 255 : 0,
                        expand5((v >> 10) & 31),
                        expand5((v >> 5) & 31),
                        expand5(v & 31));
        }
        case kPaletted:
        {
            const uint32_t i = space[(row + u) & kSpaceMask];
            const uint8_t* p = space + ((palette + 4 * i) & kSpaceMask);
            return argb(p[3], p[2], p[1], p[0]);
        }
        case kPaletted565:
        {
            const uint32_t i = space[(row + u) & kSpaceMask];
            const uint32_t v = read16(space + ((palette + 2 * i) & kSpaceMask));
            return argb(255, expand5(v >> 11), expand6((v >> 5) & 63), expand5(v & 31));
        }
        case kPaletted4444:
        {
            const uint32_t i = space[(row + u) & kSpaceMask];
            const uint32_t v = read16(space + ((palette + 2 * i) & kSpaceMask));
            return argb((v >> 12) * 17, ((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17);
        }
        case kPaletted8:
        {
            // The chip looks up one byte; drawing all channels takes one pass
            // per channel with PALETTE_SOURCE moved by one byte each time.
            const uint32_t i = space[(row + u) & kSpaceMask];
            const uint32_t v = space[(palette + 4 * i) & kSpaceMask];
            return argb(v, v, v, v);
        }
        default: return 0; // TEXT8X8, TEXTVGA, BARGRAPH: not supported
    }
}

// Interval of x where a horizontal line at `y` is within `radius` of the
// segment a-b. Returns false when it misses.
bool capsuleRow(float ax, float ay, float bx, float by, float radius, float y, float& lo, float& hi)
{
    if (radius <= 0)
    {
        return false;
    }
    lo = 1e30f;
    hi = -1e30f;
    auto disc = [&](float cx, float cy) {
        const float dy = y - cy;
        if (fabsf(dy) <= radius)
        {
            const float h = sqrtf(radius * radius - dy * dy);
            lo = std::min(lo, cx - h);
            hi = std::max(hi, cx + h);
        }
    };
    disc(ax, ay);
    disc(bx, by);

    const float dx = bx - ax;
    const float dy = by - ay;
    const float length = sqrtf(dx * dx + dy * dy);
    if (length > 1e-6f)
    {
        const float ux = dx / length;
        const float uy = dy / length;
        // Points a + t*u + s*n, n = (-uy, ux), 0 <= t <= length, |s| <= radius.
        float t0 = 0;
        float t1 = length;
        bool inside = true;
        if (fabsf(uy) > 1e-6f)
        {
            float ta = (y - ay - radius * fabsf(ux)) / uy;
            float tb = (y - ay + radius * fabsf(ux)) / uy;
            if (ta > tb)
            {
                std::swap(ta, tb);
            }
            t0 = std::max(t0, ta);
            t1 = std::min(t1, tb);
            inside = t0 <= t1;
        }
        else if (fabsf(y - ay) > radius)
        {
            inside = false;
        }
        if (inside)
        {
            if (fabsf(ux) > 1e-6f)
            {
                for (float t : { t0, t1 })
                {
                    const float s = (y - ay - t * uy) / ux;
                    const float x = ax + t * ux - s * uy;
                    lo = std::min(lo, x);
                    hi = std::max(hi, x);
                }
            }
            else
            {
                lo = std::min(lo, ax - radius);
                hi = std::max(hi, ax + radius);
            }
        }
    }
    return lo <= hi;
}

inline float segmentDistance(float px, float py, float ax, float ay, float bx, float by)
{
    const float dx = bx - ax;
    const float dy = by - ay;
    const float lengthSquared = dx * dx + dy * dy;
    float t = lengthSquared > 0 ? ((px - ax) * dx + (py - ay) * dy) / lengthSquared : 0;
    t = std::clamp(t, 0.0f, 1.0f);
    const float ex = ax + t * dx - px;
    const float ey = ay + t * dy - py;
    return sqrtf(ex * ex + ey * ey);
}

inline uint32_t coverage(float radius, float distance)
{
    const float c = radius + 0.5f - distance;
    if (c <= 0)
    {
        return 0;
    }
    if (c >= 1)
    {
        return 255;
    }
    return (uint32_t)(c * 255 + 0.5f);
}
} // namespace

Renderer::Renderer(const uint8_t* space, const uint32_t* registers)
    : space(space), registers(registers), stencil(kWidth * kHeight)
{
    resetHandles();
}

void Renderer::resetHandles()
{
    for (int i = 0; i < 32; i++)
    {
        handles[i] = BitmapHandle();
    }
}

void Renderer::copyHandles(const Renderer& other)
{
    memcpy(handles, other.handles, sizeof(handles));
}

void Renderer::run(const uint32_t* words, uint32_t count, uint32_t* out)
{
    runBand(words, count, out, 0, kHeight);
}

void Renderer::runBand(const uint32_t* words, uint32_t count, uint32_t* out, int y0, int y1)
{
    fb = out;
    bandY0 = std::max(0, y0);
    bandY1 = std::min(kHeight, y1);
    ctx = Context();
    stackDepth = 0;
    primitive = 0;
    havePrevious = false;
    fbPending = true;
    stencilPending = true;
    updateClip();
    updateFastPath();

    uint32_t callStack[4];
    int callDepth = 0;
    uint32_t pc = 0;
    // A JUMP back would run forever on the chip too; stop after a while.
    for (uint32_t executed = 0; pc < count && executed < 65536; executed++)
    {
        const uint32_t word = words[pc++];
        const uint32_t op = word >> 24;
        if ((word >> 30) == 0)
        {
            if (op == 0x00) // DISPLAY
            {
                break;
            }
            if (op == 0x1D) // CALL
            {
                if (callDepth < 4)
                {
                    callStack[callDepth++] = pc;
                }
                pc = word & 0xFFFF;
                continue;
            }
            if (op == 0x1E) // JUMP
            {
                pc = word & 0xFFFF;
                continue;
            }
            if (op == 0x24) // RETURN
            {
                if (callDepth > 0)
                {
                    pc = callStack[--callDepth];
                }
                continue;
            }
            if (op == 0x25) // MACRO
            {
                const uint32_t macro = registers[(((word & 1) ? reg::kMacro1 : reg::kMacro0) - kRamReg) >> 2];
                execute(macro);
                continue;
            }
        }
        execute(word);
    }
    touchFb(); // an empty list still shows black
    fb = nullptr;
}

void Renderer::touchFb()
{
    if (fbPending)
    {
        fbPending = false;
        memset(fb + bandY0 * kWidth, 0, sizeof(uint32_t) * kWidth * (bandY1 - bandY0));
    }
}

void Renderer::touchStencil()
{
    if (stencilPending)
    {
        stencilPending = false;
        memset(stencil.data() + bandY0 * kWidth, 0, (size_t)kWidth * (bandY1 - bandY0));
    }
}

void Renderer::updateClip()
{
    clipX0 = std::max(0, ctx.scissorX);
    clipY0 = std::max(bandY0, ctx.scissorY);
    clipX1 = std::min(kWidth, ctx.scissorX + ctx.scissorW);
    clipY1 = std::min(bandY1, ctx.scissorY + ctx.scissorH);
}

void Renderer::updateFastPath()
{
    noTests = ctx.alphaFunc == 7 && ctx.stencilFunc == 7 && ctx.stencilFail == 1 && ctx.stencilPass == 1;
    if (ctx.blendSrc == 2 && ctx.blendDst == 4 && ctx.colorMask == 0xF)
        blendMode = 1;
    else if (ctx.blendSrc == 1 && ctx.blendDst == 0 && ctx.colorMask == 0xF)
        blendMode = 2;
    else if (ctx.blendSrc == 5 && ctx.blendDst == 1 && ctx.colorMask == 0xE)
        blendMode = 3;
    else
        blendMode = 0;
    fastPath = ctx.blendSrc == 2 && ctx.blendDst == 4 && ctx.alphaFunc == 7 && ctx.colorMask == 0xF &&
               ctx.stencilFunc == 7 && ctx.stencilFail == 1 && ctx.stencilPass == 1;
}

void Renderer::execute(uint32_t word)
{
    switch (word >> 30)
    {
        case 1: // VERTEX2F
        {
            const int shift = 4 - std::min<int>(ctx.vertexFormat, 4);
            Vertex v;
            v.x = (signExtend((word >> 15) & 0x7FFF, 15) << shift) + ctx.translateX;
            v.y = (signExtend(word & 0x7FFF, 15) << shift) + ctx.translateY;
            v.handle = ctx.handle;
            v.cell = ctx.cell;
            vertex(v);
            return;
        }
        case 2: // VERTEX2II
        {
            Vertex v;
            v.x = (int32_t)((word >> 21) & 511) * 16 + ctx.translateX;
            v.y = (int32_t)((word >> 12) & 511) * 16 + ctx.translateY;
            v.handle = (word >> 7) & 31;
            v.cell = word & 127;
            vertex(v);
            return;
        }
        case 3: return;
        default: break;
    }

    BitmapHandle& h = handles[ctx.handle];
    switch (word >> 24)
    {
        case 0x01: h.source = word & 0x3FFFFF; break;
        case 0x02: ctx.clearColor = (ctx.clearColor & 0xFF000000) | (word & 0xFFFFFF); break;
        case 0x03: ctx.tag = word & 255; break;
        case 0x04: ctx.color = (ctx.color & 0xFF000000) | (word & 0xFFFFFF); break;
        case 0x05: ctx.handle = word & 31; break;
        case 0x06: ctx.cell = word & 127; break;
        case 0x07:
            h.format = (word >> 19) & 31;
            h.stride = (word >> 9) & 1023;
            h.layoutHeight = word & 511;
            break;
        case 0x08:
            h.filter = (word >> 20) & 1;
            h.wrapX = (word >> 19) & 1;
            h.wrapY = (word >> 18) & 1;
            h.width = (word >> 9) & 511;
            h.height = word & 511;
            break;
        case 0x09:
            ctx.alphaFunc = (word >> 8) & 7;
            ctx.alphaRef = word & 255;
            updateFastPath();
            break;
        case 0x0A:
            ctx.stencilFunc = (word >> 16) & 15;
            ctx.stencilRef = (word >> 8) & 255;
            ctx.stencilFuncMask = word & 255;
            updateFastPath();
            break;
        case 0x0B:
            ctx.blendSrc = (word >> 3) & 7;
            ctx.blendDst = word & 7;
            updateFastPath();
            break;
        case 0x0C:
            ctx.stencilFail = (word >> 3) & 7;
            ctx.stencilPass = word & 7;
            updateFastPath();
            break;
        case 0x0D: ctx.pointSize = word & 0x1FFF; break;
        case 0x0E: ctx.lineWidth = word & 0xFFF; break;
        case 0x0F: ctx.clearColor = (ctx.clearColor & 0xFFFFFF) | ((word & 255) << 24); break;
        case 0x10: ctx.color = (ctx.color & 0xFFFFFF) | ((word & 255) << 24); break;
        case 0x11: ctx.clearStencil = word & 255; break;
        case 0x12: ctx.clearTag = word & 255; break;
        case 0x13: ctx.stencilWriteMask = word & 255; break;
        case 0x14: ctx.tagMask = word & 1; break;
        case 0x15: ctx.transform[0] = signExtend(word & 0x1FFFF, 17); break;
        case 0x16: ctx.transform[1] = signExtend(word & 0x1FFFF, 17); break;
        case 0x17: ctx.transform[2] = signExtend(word & 0xFFFFFF, 24); break;
        case 0x18: ctx.transform[3] = signExtend(word & 0x1FFFF, 17); break;
        case 0x19: ctx.transform[4] = signExtend(word & 0x1FFFF, 17); break;
        case 0x1A: ctx.transform[5] = signExtend(word & 0xFFFFFF, 24); break;
        case 0x1B:
            ctx.scissorX = (word >> 11) & 2047;
            ctx.scissorY = word & 2047;
            updateClip();
            break;
        case 0x1C:
            ctx.scissorW = (word >> 12) & 4095;
            ctx.scissorH = word & 4095;
            updateClip();
            break;
        case 0x1F:
            primitive = word & 15;
            havePrevious = false;
            break;
        case 0x20:
            ctx.colorMask = word & 15;
            updateFastPath();
            break;
        case 0x21:
            primitive = 0;
            havePrevious = false;
            break;
        case 0x22:
            if (stackDepth < 4)
            {
                stack[stackDepth++] = ctx;
            }
            break;
        case 0x23:
            if (stackDepth > 0)
            {
                ctx = stack[--stackDepth];
                updateClip();
                updateFastPath();
            }
            break;
        case 0x26: clear((word >> 2) & 1, (word >> 1) & 1); break;
        case 0x27: ctx.vertexFormat = word & 7; break;
        case 0x28:
            h.strideHigh = (word >> 2) & 3;
            h.layoutHeightHigh = word & 3;
            break;
        case 0x29:
            h.widthHigh = (word >> 2) & 3;
            h.heightHigh = word & 3;
            break;
        case 0x2A: ctx.paletteSource = word & 0x3FFFFF; break;
        case 0x2B: ctx.translateX = signExtend(word & 0x1FFFF, 17); break;
        case 0x2C: ctx.translateY = signExtend(word & 0x1FFFF, 17); break;
        default: break; // NOP and unknown
    }
}

void Renderer::vertex(const Vertex& v)
{
    touchFb();
    switch (primitive)
    {
        case kBitmaps: drawBitmap(v); return;
        case kPoints: drawPoint(v); return;
        case kLines:
        case kRects:
            if (!havePrevious)
            {
                previous = v;
                havePrevious = true;
                return;
            }
            havePrevious = false;
            if (primitive == kLines)
            {
                drawLine(previous, v);
            }
            else
            {
                drawRect(previous, v);
            }
            return;
        case kLineStrip:
        case kEdgeStripR:
        case kEdgeStripL:
        case kEdgeStripA:
        case kEdgeStripB:
            if (havePrevious)
            {
                if (primitive == kLineStrip)
                {
                    drawLine(previous, v);
                }
                else
                {
                    drawEdge(previous, v);
                }
            }
            previous = v;
            havePrevious = true;
            return;
        default: return;
    }
}

void Renderer::clear(bool color, bool stencilToo)
{
    if (clipX0 >= clipX1 || clipY0 >= clipY1)
    {
        return;
    }
    const bool wholeBand = clipX0 == 0 && clipX1 == kWidth && clipY0 == bandY0 && clipY1 == bandY1;
    if (color && ctx.colorMask == 0xF && wholeBand)
        fbPending = false; // the fill below writes every pixel of the band
    touchFb();
    if (stencilToo && wholeBand)
        stencilPending = false;
    if (stencilToo)
        touchStencil();
    if (color && ctx.colorMask != 0)
    {
        const uint32_t c = ctx.clearColor;
        const uint32_t value = ((c >> 16) & 255) | (c & 0xFF00) | ((c & 255) << 16) | (c & 0xFF000000);
        uint32_t keep = 0;
        if (!(ctx.colorMask & 8)) keep |= 0x000000FF;
        if (!(ctx.colorMask & 4)) keep |= 0x0000FF00;
        if (!(ctx.colorMask & 2)) keep |= 0x00FF0000;
        if (!(ctx.colorMask & 1)) keep |= 0xFF000000;
        for (int y = clipY0; y < clipY1; y++)
        {
            uint32_t* p = fb + y * kWidth;
            if (keep == 0)
            {
                std::fill(p + clipX0, p + clipX1, value);
            }
            else
            {
                for (int x = clipX0; x < clipX1; x++)
                {
                    p[x] = (p[x] & keep) | (value & ~keep);
                }
            }
        }
    }
    if (stencilToo)
    {
        for (int y = clipY0; y < clipY1; y++)
        {
            memset(&stencil[y * kWidth + clipX0], ctx.clearStencil, clipX1 - clipX0);
        }
    }
}

void Renderer::fragment(int x, int y, uint32_t r, uint32_t g, uint32_t b, uint32_t a)
{
    if (noTests && blendMode != 0)
    {
        // The same arithmetic as the generic path below, without its per-pixel switches.
        uint32_t& d = fb[y * kWidth + x];
        if (blendMode == 1)
        {
            blendOver(d, r, g, b, a);
        }
        else if (blendMode == 2)
        {
            d = r | (g << 8) | (b << 16) | (a << 24); // div255(v * 255) == v
        }
        else
        {
            const uint32_t fs = 255 - (d >> 24);
            const uint32_t nr = std::min<uint32_t>(255, div255(r * fs + (d & 255) * 255));
            const uint32_t ng = std::min<uint32_t>(255, div255(g * fs + ((d >> 8) & 255) * 255));
            const uint32_t nb = std::min<uint32_t>(255, div255(b * fs + ((d >> 16) & 255) * 255));
            d = nr | (ng << 8) | (nb << 16) | (d & 0xFF000000);
        }
        return;
    }
    if (ctx.alphaFunc != 7 && !compare(ctx.alphaFunc, a, ctx.alphaRef))
    {
        return;
    }
    if (ctx.stencilFunc != 7 || ctx.stencilFail != 1 || ctx.stencilPass != 1)
    {
        touchStencil();
        uint8_t& s = stencil[y * kWidth + x];
        const bool pass = compare(ctx.stencilFunc, ctx.stencilRef & ctx.stencilFuncMask, s & ctx.stencilFuncMask);
        const uint8_t op = pass ? ctx.stencilPass : ctx.stencilFail;
        uint32_t value = s;
        switch (op)
        {
            case 0: value = 0; break;
            case 2: value = ctx.stencilRef; break;
            case 3: value = value < 255 ? value + 1 : 255; break;
            case 4: value = value > 0 ? value - 1 : 0; break;
            case 5: value = ~value & 255; break;
            default: break;
        }
        s = (uint8_t)((s & ~ctx.stencilWriteMask) | (value & ctx.stencilWriteMask));
        if (!pass)
        {
            return;
        }
    }

    uint32_t& d = fb[y * kWidth + x];
    if (ctx.blendSrc == 2 && ctx.blendDst == 4 && ctx.colorMask == 0xF)
    {
        blendOver(d, r, g, b, a);
        return;
    }
    const uint32_t dr = d & 255;
    const uint32_t dg = (d >> 8) & 255;
    const uint32_t db = (d >> 16) & 255;
    const uint32_t da = d >> 24;
    const uint32_t fs = blendFactor(ctx.blendSrc, a, da);
    const uint32_t fd = blendFactor(ctx.blendDst, a, da);
    const uint32_t nr = std::min<uint32_t>(255, div255(r * fs + dr * fd));
    const uint32_t ng = std::min<uint32_t>(255, div255(g * fs + dg * fd));
    const uint32_t nb = std::min<uint32_t>(255, div255(b * fs + db * fd));
    const uint32_t na = std::min<uint32_t>(255, div255(a * fs + da * fd));
    d = ((ctx.colorMask & 8) ? nr : dr) | (((ctx.colorMask & 4) ? ng : dg) << 8) |
        (((ctx.colorMask & 2) ? nb : db) << 16) | (((ctx.colorMask & 1) ? na : da) << 24);
}

void Renderer::span(int y, int x0, int x1, uint32_t color, uint32_t cov)
{
    if (y < clipY0 || y >= clipY1)
    {
        return;
    }
    x0 = std::max(x0, clipX0);
    x1 = std::min(x1, clipX1);
    if (x0 >= x1)
    {
        return;
    }
    const uint32_t a = cov == 255 ? (color >> 24) : div255((color >> 24) * cov);
    const uint32_t r = (color >> 16) & 255;
    const uint32_t g = (color >> 8) & 255;
    const uint32_t b = color & 255;
    uint32_t* p = fb + y * kWidth;
    if (fastPath)
    {
        if (a == 0)
        {
            return;
        }
        if (a == 255)
        {
            std::fill(p + x0, p + x1, r | (g << 8) | (b << 16) | 0xFF000000);
            return;
        }
        for (int x = x0; x < x1; x++)
        {
            blendOver(p[x], r, g, b, a);
        }
        return;
    }
    for (int x = x0; x < x1; x++)
    {
        fragment(x, y, r, g, b, a);
    }
}

void Renderer::drawPoint(const Vertex& v)
{
    const float cx = v.x / 16.0f;
    const float cy = v.y / 16.0f;
    const float r = std::max(ctx.pointSize / 16.0f, 0.5f);
    const int y0 = std::max(clipY0, (int)ceilf(cy - r - 0.5f));
    const int y1 = std::min(clipY1 - 1, (int)floorf(cy + r + 0.5f));
    const float outer = r + 0.5f;
    const float inner = r - 0.5f;
    for (int y = y0; y <= y1; y++)
    {
        const float dy = y - cy;
        if (fabsf(dy) >= outer)
        {
            continue;
        }
        const float ho = sqrtf(outer * outer - dy * dy);
        const int xa = (int)ceilf(cx - ho);
        const int xb = (int)floorf(cx + ho);
        int ia = 1;
        int ib = 0;
        if (inner > 0 && fabsf(dy) <= inner)
        {
            const float hi = sqrtf(inner * inner - dy * dy);
            ia = (int)ceilf(cx - hi);
            ib = (int)floorf(cx + hi);
        }
        for (int x = xa; x <= xb; x++)
        {
            if (x == ia && ia <= ib)
            {
                span(y, ia, ib + 1, ctx.color, 255);
                x = ib;
                continue;
            }
            const float dx = x - cx;
            const uint32_t c = coverage(r, sqrtf(dx * dx + dy * dy));
            if (c)
            {
                span(y, x, x + 1, ctx.color, c);
            }
        }
    }
}

void Renderer::drawLine(const Vertex& va, const Vertex& vb)
{
    const float ax = va.x / 16.0f;
    const float ay = va.y / 16.0f;
    const float bx = vb.x / 16.0f;
    const float by = vb.y / 16.0f;
    const float r = std::max(ctx.lineWidth / 16.0f, 0.5f);
    const int y0 = std::max(clipY0, (int)ceilf(std::min(ay, by) - r - 0.5f));
    const int y1 = std::min(clipY1 - 1, (int)floorf(std::max(ay, by) + r + 0.5f));
    for (int y = y0; y <= y1; y++)
    {
        float lo, hi;
        if (!capsuleRow(ax, ay, bx, by, r + 0.5f, (float)y, lo, hi))
        {
            continue;
        }
        const int xa = std::max(clipX0, (int)ceilf(lo));
        const int xb = std::min(clipX1 - 1, (int)floorf(hi));
        int ia = 1;
        int ib = 0;
        float ilo, ihi;
        if (capsuleRow(ax, ay, bx, by, r - 0.5f, (float)y, ilo, ihi))
        {
            ia = (int)ceilf(ilo);
            ib = (int)floorf(ihi);
        }
        for (int x = xa; x <= xb; x++)
        {
            if (x >= ia && x <= ib)
            {
                span(y, x, ib + 1, ctx.color, 255);
                x = ib;
                continue;
            }
            const uint32_t c = coverage(r, segmentDistance((float)x, (float)y, ax, ay, bx, by));
            if (c)
            {
                span(y, x, x + 1, ctx.color, c);
            }
        }
    }
}

void Renderer::drawRect(const Vertex& va, const Vertex& vb)
{
    const float x0 = std::min(va.x, vb.x) / 16.0f;
    const float x1 = std::max(va.x, vb.x) / 16.0f;
    const float y0f = std::min(va.y, vb.y) / 16.0f;
    const float y1f = std::max(va.y, vb.y) / 16.0f;
    const float r = std::max(ctx.lineWidth / 16.0f, 0.5f);
    const float outer = r + 0.5f;
    const float inner = r - 0.5f;
    const int ya = std::max(clipY0, (int)ceilf(y0f - outer));
    const int yb = std::min(clipY1 - 1, (int)floorf(y1f + outer));
    for (int y = ya; y <= yb; y++)
    {
        const float dy = std::max({ y0f - y, 0.0f, y - y1f });
        if (dy >= outer)
        {
            continue;
        }
        const float eo = sqrtf(outer * outer - dy * dy);
        const int xa = std::max(clipX0, (int)ceilf(x0 - eo));
        const int xb = std::min(clipX1 - 1, (int)floorf(x1 + eo));
        int ia = 1;
        int ib = 0;
        if (inner >= 0 && dy <= inner)
        {
            const float ei = sqrtf(inner * inner - dy * dy);
            ia = (int)ceilf(x0 - ei);
            ib = (int)floorf(x1 + ei);
        }
        for (int x = xa; x <= xb; x++)
        {
            if (x >= ia && x <= ib)
            {
                span(y, x, ib + 1, ctx.color, 255);
                x = ib;
                continue;
            }
            const float dx = std::max({ x0 - x, 0.0f, x - x1 });
            const uint32_t c = coverage(r, sqrtf(dx * dx + dy * dy));
            if (c)
            {
                span(y, x, x + 1, ctx.color, c);
            }
        }
    }
}

// Edge strips fill the screen to one side of a polyline, without
// antialiasing.
void Renderer::drawEdge(const Vertex& va, const Vertex& vb)
{
    const float ax = va.x / 16.0f;
    const float ay = va.y / 16.0f;
    const float bx = vb.x / 16.0f;
    const float by = vb.y / 16.0f;
    if (primitive == kEdgeStripR || primitive == kEdgeStripL)
    {
        if (ay == by)
        {
            return;
        }
        const float top = std::min(ay, by);
        const float bottom = std::max(ay, by);
        for (int y = std::max(clipY0, (int)ceilf(top)); y < std::min<float>(clipY1, bottom); y++)
        {
            const float x = ax + (bx - ax) * (y - ay) / (by - ay);
            if (primitive == kEdgeStripR)
            {
                span(y, (int)ceilf(x), clipX1, ctx.color, 255);
            }
            else
            {
                span(y, clipX0, (int)ceilf(x), ctx.color, 255);
            }
        }
        return;
    }
    if (ax == bx)
    {
        return;
    }
    const float left = std::min(ax, bx);
    const float right = std::max(ax, bx);
    for (int x = std::max(clipX0, (int)ceilf(left)); x < std::min<float>(clipX1, right); x++)
    {
        const float yl = ay + (by - ay) * (x - ax) / (bx - ax);
        const int from = primitive == kEdgeStripA ? clipY0 : (int)ceilf(yl);
        const int to = primitive == kEdgeStripA ? (int)ceilf(yl) : clipY1;
        for (int y = std::max(from, clipY0); y < std::min(to, clipY1); y++)
        {
            span(y, x, x + 1, ctx.color, 255);
        }
    }
}

void Renderer::drawBitmap(const Vertex& v)
{
    const BitmapHandle& h = handles[v.handle];
    const int x = v.x >> 4;
    const int y = v.y >> 4;
    const int w = (int)h.fullWidth();
    const int hh = (int)h.fullHeight();
    const int xa = std::max(clipX0, x);
    const int xb = std::min(clipX1, x + w);
    const int ya = std::max(clipY0, y);
    const int yb = std::min(clipY1, y + hh);
    if (xa >= xb || ya >= yb)
    {
        return;
    }
    const uint32_t stride = h.fullStride();
    const uint32_t base = (h.source + (uint32_t)v.cell * stride * h.fullLayoutHeight()) & kSpaceMask;
    const uint8_t format = h.format;
    const uint32_t palette = ctx.paletteSource;
    const uint32_t cr = (ctx.color >> 16) & 255;
    const uint32_t cg = (ctx.color >> 8) & 255;
    const uint32_t cb = ctx.color & 255;
    const uint32_t ca = ctx.color >> 24;
    const int32_t* t = ctx.transform;
    // The texture is what BITMAP_LAYOUT describes; BITMAP_SIZE is only the
    // rectangle drawn. Wrapping works on the texture.
    const uint32_t bpp = bitsPerPixel(format);
    const int32_t texW = (int32_t)std::max<uint32_t>(1, stride * 8 / bpp);
    const int32_t texH = h.fullLayoutHeight() ? (int32_t)h.fullLayoutHeight() : 2048;
    const bool identity = t[0] == 256 && t[1] == 0 && t[2] == 0 && t[3] == 0 && t[4] == 256 && t[5] == 0 &&
                          w <= texW && hh <= texH;

    auto shade = [&](int px, int py, uint32_t texel) {
        const uint32_t a = div255((texel >> 24) * ca);
        uint32_t r = (texel >> 16) & 255;
        uint32_t g = (texel >> 8) & 255;
        uint32_t b = texel & 255;
        r = r == 255 ? cr : div255(r * cr);
        g = g == 255 ? cg : div255(g * cg);
        b = b == 255 ? cb : div255(b * cb);
        if (fastPath)
        {
            if (a == 0)
            {
                return;
            }
            uint32_t& d = fb[py * kWidth + px];
            if (a == 255)
            {
                d = r | (g << 8) | (b << 16) | 0xFF000000;
            }
            else
            {
                blendOver(d, r, g, b, a);
            }
            return;
        }
        fragment(px, py, r, g, b, a);
    };

    if (identity)
    {
        if (format == kL4 && fastPath)
        {
            // Glyphs: the bulk of what the UI draws.
            for (int py = ya; py < yb; py++)
            {
                const uint32_t row = base + (uint32_t)(py - y) * stride;
                uint32_t* d = fb + py * kWidth;
                for (int px = xa; px < xb; px++)
                {
                    const uint32_t u = px - x;
                    const uint8_t byte = space[(row + (u >> 1)) & kSpaceMask];
                    const uint32_t l = (u & 1) ? (byte & 15) : (byte >> 4);
                    if (l == 0)
                    {
                        continue;
                    }
                    const uint32_t a = div255(l * 17 * ca);
                    if (a == 255)
                    {
                        d[px] = cr | (cg << 8) | (cb << 16) | 0xFF000000;
                    }
                    else
                    {
                        blendOver(d[px], cr, cg, cb, a);
                    }
                }
            }
            return;
        }
        for (int py = ya; py < yb; py++)
        {
            const uint32_t row = base + (uint32_t)(py - y) * stride;
            for (int px = xa; px < xb; px++)
            {
                shade(px, py, fetch(space, format, row, px - x, palette));
            }
        }
        return;
    }

    // Transformed, or larger than the texture: the chip maps each pixel
    // centre through the matrix (A..F, 8.8 fixed point) into the texture.
    auto sample = [&](int32_t u, int32_t vv) -> uint32_t {
        if (h.wrapX)
        {
            u %= texW;
            if (u < 0)
                u += texW;
        }
        else if (u < 0 || u >= texW)
        {
            return 0;
        }
        if (h.wrapY)
        {
            vv %= texH;
            if (vv < 0)
                vv += texH;
        }
        else if (vv < 0 || vv >= texH)
        {
            return 0;
        }
        return fetch(space, format, base + (uint32_t)vv * stride, (uint32_t)u, palette);
    };
    // Coordinates in 1/512 texel, stepped along the row.
    for (int py = ya; py < yb; py++)
    {
        const int64_t ly2 = 2 * (py - y) + 1;
        const int64_t lx2 = 2 * (xa - x) + 1;
        int64_t u2 = (int64_t)t[0] * lx2 + (int64_t)t[1] * ly2 + 2 * (int64_t)t[2];
        int64_t v2 = (int64_t)t[3] * lx2 + (int64_t)t[4] * ly2 + 2 * (int64_t)t[5];
        const int64_t du = 2 * (int64_t)t[0];
        const int64_t dv = 2 * (int64_t)t[3];
        for (int px = xa; px < xb; px++, u2 += du, v2 += dv)
        {
            const int64_t u8 = u2 >> 1;
            const int64_t v8 = v2 >> 1;
            uint32_t texel;
            if (h.filter == 0)
            {
                texel = sample((int32_t)(u8 >> 8), (int32_t)(v8 >> 8));
            }
            else
            {
                const int64_t us = u8 - 128;
                const int64_t vs = v8 - 128;
                const int32_t u0 = (int32_t)(us >> 8);
                const int32_t v0 = (int32_t)(vs >> 8);
                const uint32_t fu = (uint32_t)(us & 255);
                const uint32_t fv = (uint32_t)(vs & 255);
                const uint32_t s00 = sample(u0, v0);
                const uint32_t s10 = sample(u0 + 1, v0);
                const uint32_t s01 = sample(u0, v0 + 1);
                const uint32_t s11 = sample(u0 + 1, v0 + 1);
                texel = 0;
                for (int shift = 0; shift < 32; shift += 8)
                {
                    const uint32_t c00 = (s00 >> shift) & 255;
                    const uint32_t c10 = (s10 >> shift) & 255;
                    const uint32_t c01 = (s01 >> shift) & 255;
                    const uint32_t c11 = (s11 >> shift) & 255;
                    const uint32_t top = c00 * (256 - fu) + c10 * fu;
                    const uint32_t bottom = c01 * (256 - fu) + c11 * fu;
                    const uint32_t c = (top * (256 - fv) + bottom * fv + 32768) >> 16;
                    texel |= std::min<uint32_t>(c, 255) << shift;
                }
            }
            shade(px, py, texel);
        }
    }
}
} // namespace ft81x
