#include <vector>

#include "check.hpp"
#include "periph/yuv.hpp"

using cz::periph::BlitTarget;
using cz::periph::FitMode;
using cz::periph::I420View;
using cz::periph::YuvRange;
using cz::periph::yuv_to_rgb565;

namespace {

constexpr uint16_t kRed = 0xF800, kGreen = 0x07E0, kBlue = 0x001F, kWhite = 0xFFFF, kBlack = 0x0000;

struct Yuv {
  uint8_t y, u, v;
};
// Full-range BT.601 primaries.
constexpr Yuv kFRed{76, 85, 255}, kFBlue{29, 255, 107};

// An I420 frame, left half `left`, right half `right`, rows padded to `stride`.
std::vector<uint8_t> two_tone(int w, int h, int stride, Yuv left, Yuv right) {
  std::vector<uint8_t> f(cz::periph::i420_frame_bytes(w, h, stride), 0);
  for (int r = 0; r < h; ++r)
    for (int c = 0; c < w; ++c) f[static_cast<size_t>(r) * stride + c] = c < w / 2 ? left.y : right.y;
  const size_t u0 = static_cast<size_t>(stride) * h, v0 = u0 + static_cast<size_t>(stride / 2) * (h / 2);
  for (int r = 0; r < h / 2; ++r)
    for (int c = 0; c < w / 2; ++c) {
      const bool l = c < w / 4;
      f[u0 + static_cast<size_t>(r) * (stride / 2) + c] = l ? left.u : right.u;
      f[v0 + static_cast<size_t>(r) * (stride / 2) + c] = l ? left.v : right.v;
    }
  return f;
}

}  // namespace

TEST("yuv: known colours, full range (rpicam's sYCC)") {
  CHECK_EQ(yuv_to_rgb565(255, 128, 128, YuvRange::Full), kWhite);
  CHECK_EQ(yuv_to_rgb565(0, 128, 128, YuvRange::Full), kBlack);
  CHECK_EQ(yuv_to_rgb565(76, 85, 255, YuvRange::Full), kRed);
  CHECK_EQ(yuv_to_rgb565(150, 44, 21, YuvRange::Full), kGreen);
  CHECK_EQ(yuv_to_rgb565(29, 255, 107, YuvRange::Full), kBlue);
  CHECK_EQ(yuv_to_rgb565(128, 128, 128, YuvRange::Full), static_cast<uint16_t>(0x8410));
}

TEST("yuv: known colours, limited range (BT.601 studio swing)") {
  CHECK_EQ(yuv_to_rgb565(235, 128, 128, YuvRange::Limited), kWhite);
  CHECK_EQ(yuv_to_rgb565(16, 128, 128, YuvRange::Limited), kBlack);
  CHECK_EQ(yuv_to_rgb565(0, 128, 128, YuvRange::Limited), kBlack);  // below black clamps
  CHECK_EQ(yuv_to_rgb565(255, 128, 128, YuvRange::Limited), kWhite);
  CHECK_EQ(yuv_to_rgb565(81, 90, 240, YuvRange::Limited), kRed);
  CHECK_EQ(yuv_to_rgb565(145, 54, 34, YuvRange::Limited), kGreen);
  CHECK_EQ(yuv_to_rgb565(41, 240, 110, YuvRange::Limited), kBlue);
}

TEST("yuv: a whole frame to little-endian RGB565, with and without row padding") {
  const auto packed = two_tone(8, 4, 8, kFRed, kFBlue);
  std::vector<uint8_t> out(8 * 4 * 2);
  cz::periph::i420_to_rgb565le(I420View{packed.data(), 8, 4, 8}, YuvRange::Full, out.data());
  CHECK_EQ(out[0], static_cast<uint8_t>(kRed & 0xFF));
  CHECK_EQ(out[1], static_cast<uint8_t>(kRed >> 8));
  CHECK_EQ(out[2 * 7], static_cast<uint8_t>(kBlue & 0xFF));
  CHECK_EQ(out[2 * 7 + 1], static_cast<uint8_t>(kBlue >> 8));
  const size_t last_row = 3 * 8 * 2;
  CHECK_EQ(out[last_row + 2 * 3 + 1], static_cast<uint8_t>(kRed >> 8));
  CHECK_EQ(out[last_row + 2 * 4], static_cast<uint8_t>(kBlue & 0xFF));

  const auto padded = two_tone(8, 4, 64, kFRed, kFBlue);
  CHECK_EQ(padded.size(), static_cast<size_t>(64 * 4 * 3 / 2));
  std::vector<uint8_t> out2(8 * 4 * 2);
  cz::periph::i420_to_rgb565le(I420View{padded.data(), 8, 4, 64}, YuvRange::Full, out2.data());
  CHECK(out == out2);
  CHECK_EQ(cz::periph::i420_frame_bytes(640, 480), static_cast<size_t>(460800));
  CHECK_EQ(cz::periph::i420_frame_bytes(200, 150, 256), static_cast<size_t>(256 * 150 + 2 * 128 * 75));
}

TEST("yuv: blit fits, fills, stretches, mirrors and swaps bytes") {
  const auto f = two_tone(8, 6, 8, kFRed, kFBlue);  // 4:3
  const I420View view{f.data(), 8, 6, 8};
  std::vector<uint16_t> fb(20 * 10, 0x1234);
  BlitTarget t{fb.data(), 20, 10, false};
  auto at = [&](int x, int y) { return fb[static_cast<size_t>(y) * 20 + x]; };

  // Fit: a 16x6 window gets an 8x6 picture centred, background either side.
  CHECK(cz::periph::i420_blit(view, YuvRange::Full, FitMode::Fit, false, t, 2, 2, 16, 6, 0x0841));
  CHECK_EQ(at(2, 3), static_cast<uint16_t>(0x0841));
  CHECK_EQ(at(5, 3), static_cast<uint16_t>(0x0841));
  CHECK_EQ(at(6, 3), kRed);
  CHECK_EQ(at(9, 3), kRed);
  CHECK_EQ(at(10, 3), kBlue);
  CHECK_EQ(at(13, 3), kBlue);
  CHECK_EQ(at(14, 3), static_cast<uint16_t>(0x0841));
  CHECK_EQ(at(17, 7), static_cast<uint16_t>(0x0841));
  CHECK_EQ(at(1, 3), static_cast<uint16_t>(0x1234));  // outside the window: untouched
  CHECK_EQ(at(2, 1), static_cast<uint16_t>(0x1234));
  CHECK_EQ(at(2, 8), static_cast<uint16_t>(0x1234));

  // Stretch: the halves fill the window's halves.
  CHECK(cz::periph::i420_blit(view, YuvRange::Full, FitMode::Stretch, false, t, 0, 0, 20, 10));
  CHECK_EQ(at(0, 0), kRed);
  CHECK_EQ(at(9, 9), kRed);
  CHECK_EQ(at(10, 0), kBlue);
  CHECK_EQ(at(19, 9), kBlue);

  // Mirror: blue on the left.
  CHECK(cz::periph::i420_blit(view, YuvRange::Full, FitMode::Stretch, true, t, 0, 0, 20, 10));
  CHECK_EQ(at(0, 0), kBlue);
  CHECK_EQ(at(19, 0), kRed);

  // Fill: a wide window crops the frame's top and bottom, still red | blue.
  CHECK(cz::periph::i420_blit(view, YuvRange::Full, FitMode::Fill, false, t, 0, 0, 20, 4));
  CHECK_EQ(at(0, 0), kRed);
  CHECK_EQ(at(19, 3), kBlue);

  // A byte-swapping panel gets swapped values.
  BlitTarget swapped{fb.data(), 20, 10, true};
  CHECK(cz::periph::i420_blit(view, YuvRange::Full, FitMode::Stretch, false, swapped, 0, 0, 20, 10));
  CHECK_EQ(at(0, 0), static_cast<uint16_t>(0x00F8));
  CHECK_EQ(at(19, 0), static_cast<uint16_t>(0x1F00));

  // Windows outside the framebuffer and empty frames are refused.
  CHECK(!cz::periph::i420_blit(view, YuvRange::Full, FitMode::Fit, false, t, 10, 0, 20, 10));
  CHECK(!cz::periph::i420_blit(view, YuvRange::Full, FitMode::Fit, false, t, 0, 0, 0, 10));
  CHECK(!cz::periph::i420_blit(I420View{}, YuvRange::Full, FitMode::Fit, false, t, 0, 0, 20, 10));
}
