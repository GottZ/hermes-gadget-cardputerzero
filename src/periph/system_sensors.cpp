#include "periph/system_sensors.hpp"

#include <sstream>
#include <string_view>
#include <vector>

namespace cz::periph {

namespace {

// "52." → 52; the trailing dot marks a value updated since the last read.
std::optional<int64_t> parse_wireless_number(std::string token) {
  while (!token.empty() && (token.back() == '.' || token.back() == '*')) token.pop_back();
  return parse_int(token);
}

}  // namespace

SystemSensors::SystemSensors(SystemSensorsConfig cfg) : cfg_(std::move(cfg)) {
  const std::string base = path_join(cfg_.root, "sys/class/thermal");
  std::string first;
  for (const auto& e : list_dir(base)) {
    if (e.rfind("thermal_zone", 0) != 0) continue;
    const std::string dir = base + "/" + e;
    if (first.empty()) first = dir;
    auto type = read_line(dir + "/type");
    if (type && *type == cfg_.thermal_type) {
      thermal_dir_ = dir;
      break;
    }
  }
  if (thermal_dir_.empty()) thermal_dir_ = first;
}

std::optional<WifiSignal> SystemSensors::parse_wireless(const std::string& text, const std::string& iface) {
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    std::string_view v = trim(line);
    if (v.size() <= iface.size() || v.substr(0, iface.size()) != iface || v[iface.size()] != ':') continue;
    std::istringstream fields(std::string(v.substr(iface.size() + 1)));
    std::vector<std::string> tok;
    std::string t;
    while (fields >> t) tok.push_back(t);
    if (tok.size() < 3) return std::nullopt;
    WifiSignal s;
    if (auto q = parse_wireless_number(tok[1])) s.link_quality = static_cast<int>(*q);
    if (auto l = parse_wireless_number(tok[2])) {
      int level = static_cast<int>(*l);
      // Old drivers report dBm as an unsigned byte (e.g. 198 for -58).
      if (level > 63 && level <= 255) level -= 256;
      if (level < 0 && level > -150) s.level_dbm = level;
    }
    return s;
  }
  return std::nullopt;
}

std::optional<double> SystemSensors::parse_meminfo_available_mb(const std::string& text) {
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    if (line.rfind("MemAvailable:", 0) != 0) continue;
    std::istringstream f(line.substr(13));
    long long kb = -1;
    std::string unit;
    if (!(f >> kb) || kb < 0) return std::nullopt;
    f >> unit;
    if (!unit.empty() && unit != "kB") return std::nullopt;
    return static_cast<double>(kb) / 1024.0;
  }
  return std::nullopt;
}

std::optional<double> SystemSensors::parse_uptime(const std::string& text) {
  std::string_view v = trim(text);
  const size_t sp = v.find(' ');
  return parse_double(v.substr(0, sp));
}

SystemReading SystemSensors::read() const {
  SystemReading r;
  if (!thermal_dir_.empty())
    if (auto mc = read_int(thermal_dir_ + "/temp")) r.cpu_temp_c = static_cast<double>(*mc) / 1000.0;
  if (auto w = read_text(path_join(cfg_.root, "proc/net/wireless"))) {
    if (auto s = parse_wireless(*w, cfg_.wifi_interface)) {
      r.wifi_rssi_dbm = s->level_dbm;
      r.wifi_link_quality = s->link_quality;
    }
  }
  if (auto u = read_text(path_join(cfg_.root, "proc/uptime"))) r.uptime_s = parse_uptime(*u);
  if (auto m = read_text(path_join(cfg_.root, "proc/meminfo"))) r.mem_available_mb = parse_meminfo_available_mb(*m);
  return r;
}

}  // namespace cz::periph
