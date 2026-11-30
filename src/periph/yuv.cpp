#include "periph/yuv.hpp"

#include <algorithm>
#include <vector>

namespace cz::periph {

namespace {

// BT.601 coefficients in 16.16 fixed point.
// Full range (JPEG/sYCC): R = Y + 1.402 V', G = Y - 0.344136 U' - 0.714136 V', B = Y + 1.772 U'.
// Limited range: Y scaled by 255/219 after -16, chroma by 255/224.
struct Coeffs {
  int32_t y_mul, y_off, rv, gu, gv, bu;
};
constexpr Coeffs kFull{65536, 0, 91881, 22554, 46802, 116130};
constexpr Coeffs kLimited{76309, 16, 104597, 25675, 53279, 132201};

inline uint8_t clamp8(int32_t v) { return static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v); }

inline uint16_t convert(uint8_t y, uint8_t u, uint8_t v, const Coeffs& c) {
  const int32_t yy = (static_cast<int32_t>(y) - c.y_off) * c.y_mul + 32768;
  const int32_t uu = static_cast<int32_t>(u) - 128, vv = static_cast<int32_t>(v) - 128;
  const uint8_t r = clamp8((yy + c.rv * vv) >> 16);
  const uint8_t g = clamp8((yy - c.gu * uu - c.gv * vv) >> 16);
  const uint8_t b = clamp8((yy + c.bu * uu) >> 16);
  return static_cast<uint16_t>((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);
}

inline const Coeffs& coeffs(YuvRange r) { return r == YuvRange::Full ? kFull : kLimited; }

}  // namespace

uint16_t yuv_to_rgb565(uint8_t y, uint8_t u, uint8_t v, YuvRange range) { return convert(y, u, v, coeffs(range)); }

size_t i420_frame_bytes(int width, int height, int stride) {
  if (width <= 0 || height <= 0) return 0;
  const size_t s = static_cast<size_t>(stride > 0 ? stride : width);
  return s * static_cast<size_t>(height) + 2 * (s / 2) * static_cast<size_t>(height / 2);
}

void i420_to_rgb565le(const I420View& src, YuvRange range, uint8_t* out) {
  const Coeffs& c = coeffs(range);
  const int ys = src.y_stride(), cs = ys / 2;
  const uint8_t *yp = src.y_plane(), *up = src.u_plane(), *vp = src.v_plane();
  for (int row = 0; row < src.height; ++row) {
    const uint8_t* yr = yp + static_cast<size_t>(row) * ys;
    const uint8_t* ur = up + static_cast<size_t>(row / 2) * cs;
    const uint8_t* vr = vp + static_cast<size_t>(row / 2) * cs;
    for (int col = 0; col < src.width; ++col) {
      const uint16_t px = convert(yr[col], ur[col / 2], vr[col / 2], c);
      *out++ = static_cast<uint8_t>(px & 0xFF);
      *out++ = static_cast<uint8_t>(px >> 8);
    }
  }
}

bool i420_blit(const I420View& src, YuvRange range, FitMode mode, bool mirror, const BlitTarget& dst, int x, int y,
               int w, int h, uint16_t background) {
  if (!src.data || src.width <= 0 || src.height <= 0 || !dst.framebuffer || w <= 0 || h <= 0) return false;
  if (x < 0 || y < 0 || x + w > dst.fb_width || y + h > dst.fb_height) return false;
  const Coeffs& c = coeffs(range);
  auto out_px = [&](uint16_t px) {
    return dst.swap_bytes ? static_cast<uint16_t>(px << 8 | px >> 8) : px;
  };

  // The part of the window the frame covers (dx, dy, dw, dh) and the part of
  // the frame it shows (sx, sy, sw, sh).
  int dx = 0, dy = 0, dw = w, dh = h;
  int sx = 0, sy = 0, sw = src.width, sh = src.height;
  const int64_t win_ar = static_cast<int64_t>(w) * src.height, src_ar = static_cast<int64_t>(src.width) * h;
  if (mode == FitMode::Fit) {
    if (src_ar > win_ar) dh = std::max<int>(1, static_cast<int>(static_cast<int64_t>(w) * src.height / src.width));
    else dw = std::max<int>(1, static_cast<int>(static_cast<int64_t>(h) * src.width / src.height));
    dx = (w - dw) / 2;
    dy = (h - dh) / 2;
  } else if (mode == FitMode::Fill) {
    if (src_ar > win_ar) sw = std::max<int>(1, static_cast<int>(static_cast<int64_t>(src.height) * w / h));
    else sh = std::max<int>(1, static_cast<int>(static_cast<int64_t>(src.width) * h / w));
    sx = (src.width - sw) / 2;
    sy = (src.height - sh) / 2;
  }

  const uint16_t bg = out_px(background);
  std::vector<int> col_src(static_cast<size_t>(dw));
  for (int i = 0; i < dw; ++i) {
    int s = sx + static_cast<int>(static_cast<int64_t>(i) * sw / dw);
    if (mirror) s = sx + sw - 1 - (s - sx);
    col_src[static_cast<size_t>(i)] = s;
  }
  const int ys = src.y_stride(), cs = ys / 2;
  for (int row = 0; row < h; ++row) {
    uint16_t* line = dst.framebuffer + static_cast<size_t>(y + row) * dst.fb_width + x;
    if (row < dy || row >= dy + dh) {
      std::fill(line, line + w, bg);
      continue;
    }
    std::fill(line, line + dx, bg);
    std::fill(line + dx + dw, line + w, bg);
    const int srow = sy + static_cast<int>(static_cast<int64_t>(row - dy) * sh / dh);
    const uint8_t* yr = src.y_plane() + static_cast<size_t>(srow) * ys;
    const uint8_t* ur = src.u_plane() + static_cast<size_t>(srow / 2) * cs;
    const uint8_t* vr = src.v_plane() + static_cast<size_t>(srow / 2) * cs;
    uint16_t* o = line + dx;
    for (int i = 0; i < dw; ++i) {
      const int s = col_src[static_cast<size_t>(i)];
      o[i] = out_px(convert(yr[s], ur[s / 2], vr[s / 2], c));
    }
  }
  return true;
}

}  // namespace cz::periph
