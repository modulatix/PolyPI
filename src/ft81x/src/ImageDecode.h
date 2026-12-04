#ifndef FT81X_IMAGEDECODE_H_
#define FT81X_IMAGEDECODE_H_

#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace ft81x
{
struct DecodedImage
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t format = 0; // bitmap format of the chip
    std::vector<uint8_t> bytes;
};

// Length of the JPEG or PNG file at the start of `data`, 0 while it is not
// complete yet, SIZE_MAX if it is neither format.
size_t imageLength(const std::vector<uint8_t>& data);
// JPEG -> RGB565 (L8 with `mono`); PNG -> L8, RGB565 or ARGB4.
bool decodeImage(const std::vector<uint8_t>& data, bool mono, DecodedImage& out);
// zlib stream -> bytes; false while incomplete or broken.
bool inflate(const std::vector<uint8_t>& data, std::vector<uint8_t>& out);
} // namespace ft81x

#endif
