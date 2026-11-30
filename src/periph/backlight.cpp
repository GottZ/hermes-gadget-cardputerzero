#include "periph/backlight.hpp"

#include <algorithm>

namespace cz::periph {

Backlight::Backlight(BacklightConfig cfg) : cfg_(std::move(cfg)) {
  const std::string base = path_join(cfg_.root, "sys/class/backlight");
  std::string name = cfg_.name;
  if (name.empty()) {
    const auto entries = list_dir(base);
    if (std::find(entries.begin(), entries.end(), "backlight") != entries.end()) name = "backlight";
    else if (!entries.empty()) name = entries.front();
  }
  if (!name.empty()) {
    const std::string dir = base + "/" + name;
    if (auto m = read_int(dir + "/max_brightness"); m && *m > 0 && *m <= 1000000) {
      dir_ = dir;
      max_ = static_cast<int>(*m);
    }
  }
  if (cfg_.log) {
    if (dir_.empty()) cfg_.log(hg::LogLevel::Warn, "backlight: none found under /sys/class/backlight");
    else cfg_.log(hg::LogLevel::Info, "backlight: " + dir_ + " (max " + std::to_string(max_) + ")");
  }
}

bool Backlight::available() const { return !dir_.empty(); }

int Backlight::max_brightness() const { return max_; }

int Backlight::percent_to_raw(int percent, int max_raw) {
  if (max_raw <= 0) return 0;
  percent = std::clamp(percent, 0, 100);
  if (percent == 0) return 0;
  const int raw = static_cast<int>((static_cast<int64_t>(percent) * max_raw + 50) / 100);
  return std::clamp(raw, 1, max_raw);
}

int Backlight::raw_to_percent(int raw, int max_raw) {
  if (max_raw <= 0 || raw <= 0) return 0;
  raw = std::min(raw, max_raw);
  const int p = static_cast<int>((static_cast<int64_t>(raw) * 100 + max_raw / 2) / max_raw);
  return std::clamp(p, 1, 100);
}

bool Backlight::set_percent(uint8_t percent) {
  if (dir_.empty()) return false;
  const int raw = percent_to_raw(percent, max_);
  std::lock_guard<std::mutex> lock(mu_);
  if (write_text(dir_ + "/brightness", std::to_string(raw))) return true;
  if (!warned_ && cfg_.log) cfg_.log(hg::LogLevel::Warn, "backlight: cannot write " + dir_ + "/brightness");
  warned_ = true;
  return false;
}

std::optional<uint8_t> Backlight::get_percent() const {
  if (dir_.empty()) return std::nullopt;
  std::lock_guard<std::mutex> lock(mu_);
  auto raw = read_int(dir_ + "/brightness");
  if (!raw) return std::nullopt;
  return static_cast<uint8_t>(raw_to_percent(static_cast<int>(std::clamp<int64_t>(*raw, 0, max_)), max_));
}

}  // namespace cz::periph
