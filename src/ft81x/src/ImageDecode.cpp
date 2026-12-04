// JPEG/PNG and zlib decoding for CMD_LOADIMAGE and CMD_INFLATE, by
// stb_image (public domain / MIT). The copy in third_party comes from the
// SDL tree; the macros below stand in for the SDL functions it calls.

#include "ImageDecode.h"

#include <stdlib.h>
#include <string.h>

#define SDL_TARGETING(x)
#define SDL_HasSSE2() 0
#define SDL_HasNEON() 1
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_SUPPORT_ZLIB
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#define STBI_NEON
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wnull-conversion"
#endif
#include "../third_party/stb_image.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace ft81x
{
namespace
{
uint32_t be32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}
} // namespace

size_t imageLength(const std::vector<uint8_t>& data)
{
    const size_t n = data.size();
    const uint8_t* p = data.data();
    if (n >= 2 && p[0] == 0xFF && p[1] == 0xD8)
    {
        // JPEG: marker segments; after SOS, entropy-coded data up to the
        // next marker that is neither a stuffed zero nor a restart.
        size_t i = 2;
        while (i + 1 < n)
        {
            if (p[i] != 0xFF)
            {
                return 0; // broken; let the decoder judge at the end
            }
            const uint8_t marker = p[i + 1];
            if (marker == 0xFF)
            {
                i++;
                continue;
            }
            if (marker == 0xD9)
            {
                return i + 2;
            }
            if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7))
            {
                i += 2;
                continue;
            }
            if (i + 3 >= n)
            {
                return 0;
            }
            const size_t length = (p[i + 2] << 8) | p[i + 3];
            i += 2 + length;
            if (marker == 0xDA)
            {
                while (i + 1 < n)
                {
                    if (p[i] == 0xFF && p[i + 1] != 0x00 && !(p[i + 1] >= 0xD0 && p[i + 1] <= 0xD7))
                    {
                        break;
                    }
                    i++;
                }
                if (i + 1 >= n)
                {
                    return 0;
                }
            }
        }
        return 0;
    }
    static const uint8_t kPng[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    if (n >= 8 && memcmp(p, kPng, 8) == 0)
    {
        size_t i = 8;
        while (i + 8 <= n)
        {
            const size_t length = be32(p + i);
            const bool end = memcmp(p + i + 4, "IEND", 4) == 0;
            i += 12 + length;
            if (end)
            {
                return i <= n ? i : 0;
            }
        }
        return 0;
    }
    if (n >= 2)
    {
        return (size_t)-1; // neither: the chip would fault
    }
    return 0;
}

bool decodeImage(const std::vector<uint8_t>& data, bool mono, DecodedImage& out)
{
    const bool jpeg = data.size() >= 2 && data[0] == 0xFF && data[1] == 0xD8;
    int w = 0;
    int h = 0;
    int channels = 0;
    stbi_uc* pixels = nullptr;
    if (jpeg)
    {
        pixels = stbi_load_from_memory(data.data(), (int)data.size(), &w, &h, &channels, mono ? 1 : 3);
        channels = mono ? 1 : 3;
    }
    else
    {
        if (!stbi_info_from_memory(data.data(), (int)data.size(), &w, &h, &channels))
        {
            return false;
        }
        const int want = channels == 2 ? 4 : channels;
        pixels = stbi_load_from_memory(data.data(), (int)data.size(), &w, &h, &channels, want);
        channels = want;
    }
    if (pixels == nullptr)
    {
        return false;
    }
    out.width = (uint32_t)w;
    out.height = (uint32_t)h;
    const size_t count = (size_t)w * h;
    if (channels == 1)
    {
        out.format = 3; // L8
        out.bytes.assign(pixels, pixels + count);
    }
    else if (channels == 3)
    {
        out.format = 7; // RGB565
        out.bytes.resize(count * 2);
        for (size_t i = 0; i < count; i++)
        {
            const stbi_uc* s = pixels + i * 3;
            const uint16_t v = (uint16_t)(((s[0] >> 3) << 11) | ((s[1] >> 2) << 5) | (s[2] >> 3));
            out.bytes[2 * i] = (uint8_t)v;
            out.bytes[2 * i + 1] = (uint8_t)(v >> 8);
        }
    }
    else
    {
        out.format = 6; // ARGB4
        out.bytes.resize(count * 2);
        for (size_t i = 0; i < count; i++)
        {
            const stbi_uc* s = pixels + i * 4;
            const uint16_t v = (uint16_t)(((s[3] >> 4) << 12) | ((s[0] >> 4) << 8) | ((s[1] >> 4) << 4) | (s[2] >> 4));
            out.bytes[2 * i] = (uint8_t)v;
            out.bytes[2 * i + 1] = (uint8_t)(v >> 8);
        }
    }
    stbi_image_free(pixels);
    return true;
}

bool inflate(const std::vector<uint8_t>& data, std::vector<uint8_t>& out)
{
    int length = 0;
    char* result = stbi_zlib_decode_malloc((const char*)data.data(), (int)data.size(), &length);
    if (result == nullptr)
    {
        return false;
    }
    out.assign(result, result + length);
    free(result);
    return true;
}
} // namespace ft81x
