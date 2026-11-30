#include <cmath>

#include "check.hpp"
#include "fake_fs.hpp"
#include "periph/system_sensors.hpp"

using cz::periph::SystemSensors;
using cz::periph::SystemSensorsConfig;

namespace {

const char* kWireless =
    "Inter-| sta-|   Quality        |   Discarded packets               | Missed | WE\n"
    " face | tus | link level noise |  nwid  crypt   frag  retry   misc | beacon | 22\n"
    " wlan0: 0000   52.  -58.  -256        0      0      0      0     12        0\n";

}  // namespace

TEST("system: /proc/net/wireless parsing") {
  auto s = SystemSensors::parse_wireless(kWireless, "wlan0");
  CHECK(s.has_value());
  if (!s) return;
  CHECK(s->level_dbm == std::optional<int>(-58));
  CHECK(s->link_quality == std::optional<int>(52));
  CHECK(!SystemSensors::parse_wireless(kWireless, "wlan1").has_value());
  CHECK(!SystemSensors::parse_wireless(kWireless, "wlan").has_value());
  // Old drivers give the level as an unsigned byte.
  auto old = SystemSensors::parse_wireless(" wlan0: 0000   40   198   0\n", "wlan0");
  CHECK(old.has_value() && old->level_dbm == std::optional<int>(-58));
  auto none = SystemSensors::parse_wireless(" wlan0: 0000   0   0   0\n", "wlan0");
  CHECK(none.has_value() && !none->level_dbm.has_value());
}

TEST("system: meminfo and uptime parsing") {
  auto m = SystemSensors::parse_meminfo_available_mb("MemTotal: 360448 kB\nMemFree: 20000 kB\nMemAvailable: 141312 kB\n");
  CHECK(m.has_value() && std::fabs(*m - 138.0) < 1e-9);
  CHECK(!SystemSensors::parse_meminfo_available_mb("MemTotal: 1 kB\n").has_value());
  auto u = SystemSensors::parse_uptime("12345.67 4567.89\n");
  CHECK(u.has_value() && std::fabs(*u - 12345.67) < 1e-9);
  CHECK(!SystemSensors::parse_uptime("x y").has_value());
}

TEST("system: one read of a fake /sys and /proc") {
  const std::string root = fakefs::fresh_root("system");
  fakefs::put(root, "sys/class/thermal/thermal_zone0/type", "gpu-thermal\n");
  fakefs::put(root, "sys/class/thermal/thermal_zone0/temp", "99000\n");
  fakefs::put(root, "sys/class/thermal/thermal_zone1/type", "cpu-thermal\n");
  fakefs::put(root, "sys/class/thermal/thermal_zone1/temp", "48312\n");
  fakefs::put(root, "proc/net/wireless", kWireless);
  fakefs::put(root, "proc/uptime", "3600.50 7000.00\n");
  fakefs::put(root, "proc/meminfo", "MemTotal: 360448 kB\nMemAvailable: 141312 kB\n");
  SystemSensorsConfig c;
  c.root = root;
  const auto r = SystemSensors(c).read();
  CHECK(r.cpu_temp_c.has_value() && std::fabs(*r.cpu_temp_c - 48.312) < 1e-9);
  CHECK(r.wifi_rssi_dbm == std::optional<int>(-58));
  CHECK(r.wifi_link_quality == std::optional<int>(52));
  CHECK(r.uptime_s.has_value() && std::fabs(*r.uptime_s - 3600.5) < 1e-9);
  CHECK(r.mem_available_mb.has_value() && std::fabs(*r.mem_available_mb - 138.0) < 1e-9);

  SystemSensorsConfig empty;
  empty.root = fakefs::fresh_root("system_empty");
  const auto e = SystemSensors(empty).read();
  CHECK(!e.cpu_temp_c.has_value());
  CHECK(!e.wifi_rssi_dbm.has_value());
  CHECK(!e.uptime_s.has_value());
  CHECK(!e.mem_available_mb.has_value());
}
