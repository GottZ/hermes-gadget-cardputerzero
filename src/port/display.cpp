#include "display.hpp"

#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

namespace cz {
namespace {

bool exists(const std::string& p) {
  struct stat st{};
  return stat(p.c_str(), &st) == 0;
}

}  // namespace

std::string find_framebuffer(const std::string& root) {
  for (const char* var : {"APPLAUNCH_LINUX_FBDEV_DEVICE", "LV_LINUX_FBDEV_DEVICE"}) {
    const char* v = std::getenv(var);
    if (v && *v && exists(root + v)) return root + v;
  }
  if (exists(root + "/dev/fb_lcd")) return root + "/dev/fb_lcd";
  std::ifstream proc(root + "/proc/fb");
  std::string line;
  while (std::getline(proc, line)) {
    std::istringstream ss(line);
    int index = -1;
    std::string name;
    ss >> index;
    std::getline(ss, name);
    if (index >= 0 && (name.find("mipi-dbi") != std::string::npos || name.find("st7789") != std::string::npos)) {
      const std::string node = root + "/dev/fb" + std::to_string(index);
      if (exists(node)) return node;
    }
  }
  if (exists(root + "/dev/fb0")) return root + "/dev/fb0";
  return {};
}

PanelDisplay::PanelDisplay(DisplayConfig cfg)
    : cfg_(std::move(cfg)), fb_(static_cast<size_t>(cfg_.width) * cfg_.height, 0) {}

PanelDisplay::~PanelDisplay() {
  if (map_ && map_owned_) munmap(map_, map_len_);
  if (fd_ >= 0) ::close(fd_);
}

bool PanelDisplay::open(std::string* error) {
  if (cfg_.device.empty()) return true;  // headless by request
  path_ = cfg_.device == "auto" ? find_framebuffer() : cfg_.device;
  auto fail = [&](const std::string& why) {
    if (error) *error = (path_.empty() ? std::string("no framebuffer") : path_) + ": " + why;
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    return false;
  };
  if (path_.empty()) return fail("not found");
  fd_ = ::open(path_.c_str(), O_RDWR | O_CLOEXEC);
  if (fd_ < 0) return fail(std::strerror(errno));
  fb_var_screeninfo var{};
  fb_fix_screeninfo fix{};
  if (ioctl(fd_, FBIOGET_VSCREENINFO, &var) != 0 || ioctl(fd_, FBIOGET_FSCREENINFO, &fix) != 0)
    return fail("not a framebuffer device");
  dev_w_ = static_cast<int>(var.xres);
  dev_h_ = static_cast<int>(var.yres);
  dev_bpp_ = static_cast<int>(var.bits_per_pixel);
  dev_stride_ = static_cast<int>(fix.line_length);
  dev_xoff_ = static_cast<int>(var.xoffset);
  dev_yoff_ = static_cast<int>(var.yoffset);
  if (dev_bpp_ != 16 && dev_bpp_ != 32) return fail("unsupported depth " + std::to_string(dev_bpp_));
  const bool turned = cfg_.rotation == 90 || cfg_.rotation == 270;
  const int need_w = turned ? cfg_.height : cfg_.width, need_h = turned ? cfg_.width : cfg_.height;
  if (dev_w_ < need_w || dev_h_ < need_h)
    return fail("panel is " + std::to_string(dev_w_) + "x" + std::to_string(dev_h_) + ", too small");
  map_len_ = static_cast<size_t>(fix.smem_len);
  if (map_len_ == 0) map_len_ = static_cast<size_t>(dev_stride_) * (var.yres_virtual ? var.yres_virtual : var.yres);
  void* p = mmap(nullptr, map_len_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
  if (p == MAP_FAILED) {
    map_ = nullptr;
    return fail(std::string("mmap: ") + std::strerror(errno));
  }
  map_ = static_cast<uint8_t*>(p);
  return true;
}

hg::DisplayInfo PanelDisplay::info() const {
  hg::DisplayInfo di;
  di.width = cfg_.width;
  di.height = cfg_.height;
  di.swap_bytes = false;  // the memory framebuffer is native RGB565; flush converts
  di.has_backlight = static_cast<bool>(backlight_);
  di.font_scale = cfg_.font_scale;
  di.corner_inset = cfg_.corner_inset;
  return di;
}

void PanelDisplay::flush(uint16_t y0, uint16_t y1) {
  if (y1 > cfg_.height) y1 = cfg_.height;
  if (y0 >= y1) return;
  ++flushes_;
  if (map_) copy_rows(y0, y1);
}

void PanelDisplay::copy_rows(int y0, int y1) {
  const int W = cfg_.width, H = cfg_.height;
  auto put = [&](int dx, int dy, uint16_t c) {
    uint8_t* row = map_ + static_cast<size_t>(dy + dev_yoff_) * dev_stride_;
    if (dev_bpp_ == 16) {
      std::memcpy(row + static_cast<size_t>(dx + dev_xoff_) * 2, &c, 2);
    } else {
      const uint32_t r = (c >> 11) & 0x1f, g = (c >> 5) & 0x3f, b = c & 0x1f;
      const uint32_t px = 0xff000000u | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
      std::memcpy(row + static_cast<size_t>(dx + dev_xoff_) * 4, &px, 4);
    }
  };
  if (cfg_.rotation == 0 && dev_bpp_ == 16) {
    for (int y = y0; y < y1; ++y)
      std::memcpy(map_ + static_cast<size_t>(y + dev_yoff_) * dev_stride_ + static_cast<size_t>(dev_xoff_) * 2,
                  &fb_[static_cast<size_t>(y) * W], static_cast<size_t>(W) * 2);
    return;
  }
  for (int y = y0; y < y1; ++y) {
    for (int x = 0; x < W; ++x) {
      const uint16_t c = fb_[static_cast<size_t>(y) * W + x];
      switch (cfg_.rotation) {
        case 90: put(H - 1 - y, x, c); break;
        case 180: put(W - 1 - x, H - 1 - y, c); break;
        case 270: put(y, W - 1 - x, c); break;
        default: put(x, y, c); break;
      }
    }
  }
}

void PanelDisplay::set_backlight(uint8_t percent) {
  backlight_percent_ = percent;
  if (backlight_) backlight_(percent);
}

std::vector<uint16_t> PanelDisplay::snapshot() const {
  std::lock_guard<std::mutex> lock(mu_);
  return fb_;
}

bool PanelDisplay::read_panel(std::vector<uint16_t>& out) const {
  if (!map_) return false;
  const int W = cfg_.width, H = cfg_.height;
  out.assign(static_cast<size_t>(W) * H, 0);
  auto get = [&](int dx, int dy) -> uint16_t {
    const uint8_t* row = map_ + static_cast<size_t>(dy + dev_yoff_) * dev_stride_;
    if (dev_bpp_ == 16) {
      uint16_t c;
      std::memcpy(&c, row + static_cast<size_t>(dx + dev_xoff_) * 2, 2);
      return c;
    }
    uint32_t px;
    std::memcpy(&px, row + static_cast<size_t>(dx + dev_xoff_) * 4, 4);
    return static_cast<uint16_t>((((px >> 16) & 0xf8) << 8) | (((px >> 8) & 0xfc) << 3) | ((px & 0xf8) >> 3));
  };
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) {
      uint16_t c;
      switch (cfg_.rotation) {
        case 90: c = get(H - 1 - y, x); break;
        case 180: c = get(W - 1 - x, H - 1 - y); break;
        case 270: c = get(y, W - 1 - x); break;
        default: c = get(x, y); break;
      }
      out[static_cast<size_t>(y) * W + x] = c;
    }
  return true;
}

}  // namespace cz
