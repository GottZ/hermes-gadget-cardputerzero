// System readings for App::set_sensor, read on demand (the caller polls, e.g.
// every 30 s): CPU temperature (thermal zone "cpu-thermal", milli-°C), Wi-Fi
// signal from /proc/net/wireless, uptime and available memory.
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "periph/common.hpp"

namespace cz::periph {

struct SystemReading {
  std::optional<double> cpu_temp_c;
  std::optional<int> wifi_rssi_dbm;
  // The driver's link quality as /proc/net/wireless gives it (0..70 on most drivers).
  std::optional<int> wifi_link_quality;
  std::optional<double> uptime_s;
  std::optional<double> mem_available_mb;
};

struct SystemSensorsConfig {
  std::string root = "/";
  std::string wifi_interface = "wlan0";
  std::string thermal_type = "cpu-thermal";
};

struct WifiSignal {
  std::optional<int> level_dbm;
  std::optional<int> link_quality;
};

class SystemSensors {
 public:
  explicit SystemSensors(SystemSensorsConfig cfg = {});
  SystemReading read() const;

  // Parsers (no I/O), exposed for tests.
  static std::optional<WifiSignal> parse_wireless(const std::string& text, const std::string& iface);
  static std::optional<double> parse_meminfo_available_mb(const std::string& text);
  static std::optional<double> parse_uptime(const std::string& text);

 private:
  SystemSensorsConfig cfg_;
  std::string thermal_dir_;
};

}  // namespace cz::periph
