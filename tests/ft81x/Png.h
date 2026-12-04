#ifndef FT81X_TESTS_PNG_H_
#define FT81X_TESTS_PNG_H_

// Minimal PNG writer for test output: RGB, uncompressed deflate blocks.

#include <stdint.h>
#include <stdio.h>

#include <string>
#include <vector>

namespace png
{
inline uint32_t crc(const uint8_t* data, size_t size, uint32_t c = 0xFFFFFFFF)
{
    for (size_t i = 0; i < size; i++)
    {
        c ^= data[i];
        for (int k = 0; k < 8; k++)
        {
            c = (c >> 1) ^ (0xEDB88320 & (0u - (c & 1)));
        }
    }
    return c;
}

inline void be32(std::vector<uint8_t>& out, uint32_t v)
{
    out.push_back((uint8_t)(v >> 24));
    out.push_back((uint8_t)(v >> 16));
    out.push_back((uint8_t)(v >> 8));
    out.push_back((uint8_t)v);
}

inline void chunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data)
{
    be32(out, (uint32_t)data.size());
    const size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    be32(out, ~crc(out.data() + start, out.size() - start));
}

// `pixels`: width*height words, bytes R, G, B, A in memory. With `alpha`
// the alpha byte is written too (RGBA), else RGB.
inline std::vector<uint8_t> encode(const uint32_t* pixels, int width, int height, bool alpha = false)
{
    const int channels = alpha ? 4 : 3;
    std::vector<uint8_t> raw;
    raw.reserve((size_t)height * (width * channels + 1));
    for (int y = 0; y < height; y++)
    {
        raw.push_back(0);
        for (int x = 0; x < width; x++)
        {
            const uint32_t p = pixels[y * width + x];
            raw.push_back((uint8_t)p);
            raw.push_back((uint8_t)(p >> 8));
            raw.push_back((uint8_t)(p >> 16));
            if (alpha)
                raw.push_back((uint8_t)(p >> 24));
        }
    }
    std::vector<uint8_t> z = { 0x78, 0x01 };
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw)
    {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    for (size_t pos = 0; pos < raw.size() || raw.empty();)
    {
        const size_t n = std::min<size_t>(65535, raw.size() - pos);
        const bool last = pos + n == raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back((uint8_t)n);
        z.push_back((uint8_t)(n >> 8));
        z.push_back((uint8_t)~n);
        z.push_back((uint8_t)(~n >> 8));
        z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
        pos += n;
        if (last)
            break;
    }
    be32(z, (b << 16) | a);

    std::vector<uint8_t> out = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    std::vector<uint8_t> header;
    be32(header, width);
    be32(header, height);
    header.push_back(8);
    header.push_back(alpha ? 6 : 2);
    header.push_back(0);
    header.push_back(0);
    header.push_back(0);
    chunk(out, "IHDR", header);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    return out;
}

inline bool write(const std::string& path, const uint32_t* pixels, int width, int height)
{
    const std::vector<uint8_t> data = encode(pixels, width, height);
    FILE* f = fopen(path.c_str(), "wb");
    if (!f)
        return false;
    const bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    fclose(f);
    return ok;
}
} // namespace png

#endif
