// hg::Display on the CardputerZero's panel.
//
// The core draws into an RGB565 framebuffer the port owns (here: plain memory,
// 320x170x2 = 106 KiB) and calls flush(y0, y1) for the rows it changed. The
// panel is a DRM panel-mipi-dbi device whose fbdev emulation (/dev/fb_lcd,
// /dev/fb0 on the device) takes RGB565 at 320x170, stride 640, rotate 0; the
// emulation pushes written pages to the panel itself. flush() copies the
// changed rows into the mmap'd device memory, converting when the device
// reports another layout (32 bpp, a rotated or larger virtual screen).
//
// Without a panel (tests, the arm64 emulation, a headless run) the same class
// keeps only the memory framebuffer: snapshot() still returns what the panel
// would show, which is what screenshots and golden images compare.
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "hg/hal.hpp"

namespace cz {

struct DisplayConfig {
  uint16_t width = 320, height = 170;
  // fbdev node; empty means headless (memory only). "auto" searches the
  // launcher's variables and the usual nodes (see find_framebuffer()).
  std::string device = "auto";
  int rotation = 0;  // 0, 90, 180, 270: how the picture is turned on the device
  uint8_t font_scale = 1;
  uint8_t corner_inset = 0;
};

// The framebuffer node the launcher would hand an app: $APPLAUNCH_LINUX_FBDEV_DEVICE,
// $LV_LINUX_FBDEV_DEVICE, /dev/fb_lcd, the /proc/fb entry of the panel driver, /dev/fb0.
// `root` prefixes every path (tests).
std::string find_framebuffer(const std::string& root = "");

class PanelDisplay final : public hg::Display {
 public:
  explicit PanelDisplay(DisplayConfig cfg);
  ~PanelDisplay() override;
  // Opens and maps the device (when one is configured). False with `error`
  // when it was asked for and could not be used; the display then stays
  // memory-only so the app still runs and can be driven over the control socket.
  bool open(std::string* error = nullptr);
  bool has_panel() const { return map_ != nullptr; }
  // Tests: use a caller-owned buffer as the device memory, with this geometry.
  void attach_memory(uint8_t* mem, int width, int height, int bpp, int stride) {
    map_ = mem;
    map_owned_ = false;
    dev_w_ = width, dev_h_ = height, dev_bpp_ = bpp, dev_stride_ = stride;
  }
  const std::string& device_path() const { return path_; }

  hg::DisplayInfo info() const override;
  uint16_t* framebuffer() override { return fb_.data(); }
  void flush(uint16_t y0, uint16_t y1) override;
  void set_backlight(uint8_t percent) override;

  // Backlight hook (sysfs writer); the display reports has_backlight when set.
  void set_backlight_hook(std::function<void(uint8_t)> hook) { backlight_ = std::move(hook); }
  uint8_t backlight() const { return backlight_percent_; }

  // A copy of the picture (RGB565, native byte order), safe from any thread.
  std::vector<uint16_t> snapshot() const;
  // Reads back what the device memory holds now (the panel's actual content),
  // converted to the logical 320x170 RGB565 picture. False without a panel.
  bool read_panel(std::vector<uint16_t>& out) const;
  uint64_t flushes() const { return flushes_; }

  // Repaints the panel from the memory framebuffer (after another program
  // drew on it, e.g. the launcher before the app started).
  void repaint() { flush(0, cfg_.height); }

 private:
  void copy_rows(int y0, int y1);
  DisplayConfig cfg_;
  std::vector<uint16_t> fb_;
  mutable std::mutex mu_;  // fb_ snapshot vs. the app thread
  std::string path_;
  int fd_ = -1;
  uint8_t* map_ = nullptr;
  size_t map_len_ = 0;
  bool map_owned_ = true;
  int dev_w_ = 0, dev_h_ = 0, dev_bpp_ = 0, dev_stride_ = 0;
  int dev_xoff_ = 0, dev_yoff_ = 0;
  std::function<void(uint8_t)> backlight_;
  uint8_t backlight_percent_ = 100;
  uint64_t flushes_ = 0;
};

}  // namespace cz
