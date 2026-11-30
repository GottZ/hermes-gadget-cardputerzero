// YUV 4:2:0 planar (I420) to RGB565, as pure functions: the colour conversion
// (BT.601 matrix, full or limited range), a whole frame to tightly packed
// little-endian RGB565 (the camera.capture format), and a nearest-neighbour
// blit of a frame into a window of the panel's framebuffer.
//
// Which range rpicam delivers: rpicam-vid with --codec yuv420 and rpicam-still
// both configure libcamera's ColorSpace::Sycc (rpicam-apps v1.15.0,
// apps/rpicam_vid.cpp get_colourspace_flags → FLAG_VIDEO_JPEG_COLOURSPACE,
// core/rpicam_app.cpp ConfigureVideo/ConfigureStill), i.e. BT.601 with full
// range, as JPEG uses. The camera driver therefore converts with Full by
// default; Limited stays available for other sources.
#pragma once

#include <cstddef>
#include <cstdint>

namespace cz::periph {

enum class YuvRange : uint8_t { Full, Limited };

// One pixel to RGB565 (native value, red in the high bits).
uint16_t yuv_to_rgb565(uint8_t y, uint8_t u, uint8_t v, YuvRange range);

// An I420 frame in memory: the Y plane (stride bytes per row, height rows),
// then U and V, each stride/2 bytes per row and height/2 rows. rpicam-vid's
// raw output keeps the ISP's row stride; rpicam-still's --encoding yuv420
// strips it (stride == width).
struct I420View {
  const uint8_t* data = nullptr;
  int width = 0;
  int height = 0;
  int stride = 0;  // 0 means width
  int y_stride() const { return stride > 0 ? stride : width; }
  const uint8_t* y_plane() const { return data; }
  const uint8_t* u_plane() const { return data + static_cast<size_t>(y_stride()) * height; }
  const uint8_t* v_plane() const {
    return u_plane() + static_cast<size_t>(y_stride() / 2) * (height / 2);
  }
};

// Bytes of one I420 frame of that size and row stride (0: width).
size_t i420_frame_bytes(int width, int height, int stride = 0);

// The whole frame as tightly packed little-endian RGB565: width*height*2 bytes.
void i420_to_rgb565le(const I420View& src, YuvRange range, uint8_t* out);

enum class FitMode : uint8_t {
  Fit,      // the whole frame, shape kept, centred; the rest of the window is filled
  Fill,     // the window filled, shape kept, the frame's overhang cut off evenly
  Stretch,  // the frame scaled to the window, shape not kept
};

struct BlitTarget {
  uint16_t* framebuffer = nullptr;
  int fb_width = 0;   // pixels per framebuffer row
  int fb_height = 0;
  bool swap_bytes = false;  // the panel takes byte-swapped RGB565 (hg::DisplayInfo::swap_bytes)
};

// Draws `src` into the window (x, y, w, h) of the framebuffer, nearest
// neighbour (cheap on a Cortex-A53: one lookup and one conversion per window
// pixel). `background` fills what Fit leaves free. False when the window does
// not lie inside the framebuffer or the frame is empty.
bool i420_blit(const I420View& src, YuvRange range, FitMode mode, bool mirror, const BlitTarget& dst, int x,
               int y, int w, int h, uint16_t background = 0);

}  // namespace cz::periph
