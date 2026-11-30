// Minimal PNG encoding of an RGB565 framebuffer (8-bit RGB, zlib), for
// screenshots from the control socket and for the golden-image tests.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cz {

// `pixels` is width*height RGB565; `swapped` when stored big-endian (byte-swapped).
std::vector<uint8_t> encode_png_rgb565(const uint16_t* pixels, int width, int height, bool swapped);
bool write_png_rgb565(const std::string& path, const uint16_t* pixels, int width, int height, bool swapped,
                      std::string* error = nullptr);
// Decodes a PNG this module wrote (8-bit RGB, no interlace) back to RGB888, for
// golden comparisons. False for anything else.
bool read_png_rgb(const std::string& path, std::vector<uint8_t>& rgb, int& width, int& height,
                  std::string* error = nullptr);

}  // namespace cz
