// The panel backlight through /sys/class/backlight (on the CardputerZero:
// .../backlight/backlight, max_brightness 100, writable by group video).
// Percent maps linearly onto 0..max_brightness; 0 is off, and any other
// percentage keeps at least the lowest lit step. Thread-safe.
#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

#include "periph/common.hpp"

namespace cz::periph {

struct BacklightConfig {
  std::string root = "/";
  // Directory name under /sys/class/backlight; empty takes "backlight", else the first one.
  std::string name;
  LogFn log;
};

class Backlight {
 public:
  explicit Backlight(BacklightConfig cfg = {});

  bool available() const;
  int max_brightness() const;
  // 0..100 (clamped). False when the write failed.
  bool set_percent(uint8_t percent);
  // The current level in percent, read back from the device.
  std::optional<uint8_t> get_percent() const;

  // The mapping both ways (no I/O), exposed for tests.
  static int percent_to_raw(int percent, int max_raw);
  static int raw_to_percent(int raw, int max_raw);

 private:
  BacklightConfig cfg_;
  std::string dir_;
  int max_ = 0;
  mutable std::mutex mu_;
  bool warned_ = false;
};

}  // namespace cz::periph
