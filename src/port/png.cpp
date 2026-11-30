#include "png.hpp"

#include <zlib.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>

namespace cz {
namespace {

void put_u32(std::vector<uint8_t>& out, uint32_t v) {
  out.push_back(static_cast<uint8_t>(v >> 24));
  out.push_back(static_cast<uint8_t>(v >> 16));
  out.push_back(static_cast<uint8_t>(v >> 8));
  out.push_back(static_cast<uint8_t>(v));
}

uint32_t get_u32(const uint8_t* p) {
  return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | uint32_t{p[3]};
}

void chunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
  put_u32(out, static_cast<uint32_t>(data.size()));
  const size_t start = out.size();
  out.insert(out.end(), type, type + 4);
  out.insert(out.end(), data.begin(), data.end());
  uLong crc = crc32(0L, Z_NULL, 0);
  crc = crc32(crc, out.data() + start, static_cast<uInt>(out.size() - start));
  put_u32(out, static_cast<uint32_t>(crc));
}

}  // namespace

std::vector<uint8_t> encode_png_rgb565(const uint16_t* pixels, int width, int height, bool swapped) {
  std::vector<uint8_t> raw;
  raw.reserve(static_cast<size_t>(height) * (static_cast<size_t>(width) * 3 + 1));
  for (int y = 0; y < height; ++y) {
    raw.push_back(0);  // filter: none
    for (int x = 0; x < width; ++x) {
      uint16_t p = pixels[static_cast<size_t>(y) * width + x];
      if (swapped) p = static_cast<uint16_t>((p >> 8) | (p << 8));
      const uint8_t r = static_cast<uint8_t>((p >> 11) & 0x1f), g = static_cast<uint8_t>((p >> 5) & 0x3f),
                    b = static_cast<uint8_t>(p & 0x1f);
      raw.push_back(static_cast<uint8_t>((r << 3) | (r >> 2)));
      raw.push_back(static_cast<uint8_t>((g << 2) | (g >> 4)));
      raw.push_back(static_cast<uint8_t>((b << 3) | (b >> 2)));
    }
  }
  uLongf zlen = compressBound(static_cast<uLong>(raw.size()));
  std::vector<uint8_t> z(zlen);
  if (compress2(z.data(), &zlen, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK) return {};
  z.resize(zlen);

  std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  std::vector<uint8_t> ihdr;
  put_u32(ihdr, static_cast<uint32_t>(width));
  put_u32(ihdr, static_cast<uint32_t>(height));
  ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});  // 8-bit, truecolour, deflate, no filter set, no interlace
  chunk(out, "IHDR", ihdr);
  chunk(out, "IDAT", z);
  chunk(out, "IEND", {});
  return out;
}

bool write_png_rgb565(const std::string& path, const uint16_t* pixels, int width, int height, bool swapped,
                      std::string* error) {
  const auto png = encode_png_rgb565(pixels, width, height, swapped);
  if (png.empty()) {
    if (error) *error = "compression failed";
    return false;
  }
  const std::string tmp = path + ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) {
      if (error) *error = "cannot write " + path;
      return false;
    }
    f.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    if (!f) {
      if (error) *error = "short write to " + path;
      return false;
    }
  }
  if (std::rename(tmp.c_str(), path.c_str()) != 0) {
    if (error) *error = "cannot rename onto " + path;
    return false;
  }
  return true;
}

bool read_png_rgb(const std::string& path, std::vector<uint8_t>& rgb, int& width, int& height,
                  std::string* error) {
  std::ifstream f(path, std::ios::binary);
  std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  auto fail = [&](const char* why) {
    if (error) *error = std::string(path) + ": " + why;
    return false;
  };
  static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  if (data.size() < 8 || std::memcmp(data.data(), sig, 8) != 0) return fail("not a PNG");
  size_t pos = 8;
  std::vector<uint8_t> z;
  width = height = 0;
  while (pos + 12 <= data.size()) {
    const uint32_t len = get_u32(&data[pos]);
    if (pos + 12 + len > data.size()) return fail("truncated chunk");
    const char* type = reinterpret_cast<const char*>(&data[pos + 4]);
    const uint8_t* body = &data[pos + 8];
    if (std::memcmp(type, "IHDR", 4) == 0) {
      if (len < 13) return fail("short IHDR");
      width = static_cast<int>(get_u32(body));
      height = static_cast<int>(get_u32(body + 4));
      if (body[8] != 8 || body[9] != 2 || body[12] != 0) return fail("only 8-bit RGB, non-interlaced");
    } else if (std::memcmp(type, "IDAT", 4) == 0) {
      z.insert(z.end(), body, body + len);
    } else if (std::memcmp(type, "IEND", 4) == 0) {
      break;
    }
    pos += 12 + len;
  }
  if (width <= 0 || height <= 0 || width > 4096 || height > 4096) return fail("bad size");
  const size_t stride = static_cast<size_t>(width) * 3;
  std::vector<uint8_t> raw((stride + 1) * static_cast<size_t>(height));
  uLongf rawlen = static_cast<uLongf>(raw.size());
  if (uncompress(raw.data(), &rawlen, z.data(), static_cast<uLong>(z.size())) != Z_OK || rawlen != raw.size())
    return fail("bad image data");
  rgb.assign(stride * static_cast<size_t>(height), 0);
  std::vector<uint8_t> prev(stride, 0);
  for (int y = 0; y < height; ++y) {
    const uint8_t filter = raw[static_cast<size_t>(y) * (stride + 1)];
    uint8_t* cur = &raw[static_cast<size_t>(y) * (stride + 1) + 1];
    for (size_t i = 0; i < stride; ++i) {
      const int a = i >= 3 ? cur[i - 3] : 0, b = prev[i], c = i >= 3 ? prev[i - 3] : 0;
      int v = cur[i];
      switch (filter) {
        case 0: break;
        case 1: v += a; break;
        case 2: v += b; break;
        case 3: v += (a + b) / 2; break;
        case 4: {
          const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
          v += (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
          break;
        }
        default: return fail("unknown filter");
      }
      cur[i] = static_cast<uint8_t>(v);
    }
    std::memcpy(&rgb[static_cast<size_t>(y) * stride], cur, stride);
    std::memcpy(prev.data(), cur, stride);
  }
  return true;
}

}  // namespace cz
