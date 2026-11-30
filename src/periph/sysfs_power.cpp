#include "periph/sysfs_power.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

#include "periph/subprocess.hpp"

namespace cz::periph {

namespace {

// A missing battery is looked for again at most this often.
constexpr uint64_t kRelocateMs = 5000;

void log_to(const LogFn& log, hg::LogLevel level, std::string msg) {
  if (log) log(level, "power: " + std::move(msg));
}

}  // namespace

SysfsPower::SysfsPower(PowerConfig cfg) : cfg_(std::move(cfg)) {
  std::lock_guard<std::mutex> lock(mu_);
  locate();
  if (battery_dir_.empty()) log_to(cfg_.log, hg::LogLevel::Warn, "no battery found under /sys/class/power_supply");
  else log_to(cfg_.log, hg::LogLevel::Info, "battery at " + battery_dir_);
}

void SysfsPower::locate() {
  locate_at_ms_ = mono_ms();
  const std::string base = path_join(cfg_.root, "sys/class/power_supply");
  battery_dir_.clear();
  supply_dir_.clear();
  if (!cfg_.battery_name.empty()) {
    const std::string dir = base + "/" + cfg_.battery_name;
    if (read_text(dir + "/uevent", 16)) battery_dir_ = dir;
  }
  std::string any_battery;
  for (const auto& name : list_dir(base)) {
    const std::string dir = base + "/" + name;
    const auto type = read_line(dir + "/type");
    if (!type) continue;
    if (*type == "Battery") {
      if (any_battery.empty()) any_battery = dir;
      if (battery_dir_.empty() && cfg_.battery_name.empty() && name.rfind("bq27", 0) == 0) battery_dir_ = dir;
    } else if ((*type == "Mains" || *type == "USB" || type->rfind("USB_", 0) == 0) && supply_dir_.empty()) {
      if (read_text(dir + "/online", 16)) supply_dir_ = dir;
    }
  }
  if (battery_dir_.empty() && cfg_.battery_name.empty()) battery_dir_ = any_battery;
}

bool SysfsPower::found() const {
  std::lock_guard<std::mutex> lock(mu_);
  return !battery_dir_.empty();
}

std::string SysfsPower::battery_path() const {
  std::lock_guard<std::mutex> lock(mu_);
  return battery_dir_;
}

std::optional<bool> SysfsPower::status_charging(const std::string& status) {
  if (status == "Charging") return true;
  if (status == "Discharging" || status == "Full" || status == "Not charging") return false;
  return std::nullopt;
}

std::optional<bool> SysfsPower::status_external(const std::string& status) {
  if (status == "Charging" || status == "Full" || status == "Not charging") return true;
  if (status == "Discharging") return false;
  return std::nullopt;
}

std::optional<BatteryReading> SysfsPower::parse_uevent(const std::string& text) {
  BatteryReading r;
  bool any = false;
  std::optional<std::string> status;
  std::optional<int64_t> present, voltage_uv, capacity, current_ua, temp_dc, ttf_s;
  std::string_view rest(text);
  while (!rest.empty()) {
    const size_t nl = rest.find('\n');
    std::string_view line = rest.substr(0, nl);
    rest = nl == std::string_view::npos ? std::string_view() : rest.substr(nl + 1);
    line = trim(line);
    constexpr std::string_view kPrefix = "POWER_SUPPLY_";
    if (line.rfind(kPrefix, 0) != 0) continue;
    line.remove_prefix(kPrefix.size());
    const size_t eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    any = true;
    const std::string_view key = line.substr(0, eq), value = line.substr(eq + 1);
    if (key == "STATUS") status = std::string(trim(value));
    else if (key == "PRESENT") present = parse_int(value);
    else if (key == "VOLTAGE_NOW") voltage_uv = parse_int(value);
    else if (key == "CAPACITY") capacity = parse_int(value);
    else if (key == "CURRENT_NOW") current_ua = parse_int(value);
    else if (key == "TEMP") temp_dc = parse_int(value);
    else if (key == "TIME_TO_FULL_NOW") ttf_s = parse_int(value);
  }
  if (!any) return std::nullopt;
  if (present) r.status.battery_present = *present != 0;
  // An absent cell has no voltage, charge or temperature worth reporting.
  const bool battery_there = !present || *present != 0;
  if (battery_there) {
    if (voltage_uv && *voltage_uv > 0 && *voltage_uv / 1000 <= 65535)
      r.status.battery_mv = static_cast<uint16_t>(*voltage_uv / 1000);
    if (capacity && *capacity >= 0) r.status.battery_percent = static_cast<uint8_t>(std::min<int64_t>(*capacity, 100));
    if (current_ua) r.extra.current_ma = static_cast<int32_t>(*current_ua / 1000);
    if (temp_dc) r.extra.temperature_c = static_cast<double>(*temp_dc) / 10.0;
    if (ttf_s && *ttf_s >= 0) r.extra.time_to_full_min = static_cast<int32_t>((*ttf_s + 30) / 60);
  }
  if (status) {
    r.status.charging = status_charging(*status);
    r.status.external_power = status_external(*status);
    if (!battery_there) r.status.charging = std::nullopt;
  }
  return r;
}

std::optional<bool> SysfsPower::read_external_supply() {
  if (supply_dir_.empty()) return std::nullopt;
  auto online = read_int(supply_dir_ + "/online");
  if (!online) return std::nullopt;
  return *online != 0;
}

std::optional<BatteryReading> SysfsPower::read_all() {
  std::lock_guard<std::mutex> lock(mu_);
  if (battery_dir_.empty() && mono_ms() - locate_at_ms_ >= kRelocateMs) locate();
  if (battery_dir_.empty()) return std::nullopt;
  auto text = read_text(battery_dir_ + "/uevent");
  if (!text) {
    // The gauge went away (driver unbound, I2C error): look for it again later.
    battery_dir_.clear();
    locate_at_ms_ = mono_ms();
    ext_valid_ = false;
    return std::nullopt;
  }
  auto r = parse_uevent(*text);
  if (!r) return std::nullopt;
  if (auto supply = read_external_supply()) r->status.external_power = supply;
  ext_cached_ = r->status.external_power;
  ext_at_ms_ = mono_ms();
  ext_valid_ = true;
  return r;
}

std::optional<hg::PowerStatus> SysfsPower::read() {
  auto r = read_all();
  if (!r) return std::nullopt;
  return r->status;
}

std::optional<PowerExtra> SysfsPower::extra() {
  auto r = read_all();
  if (!r) return std::nullopt;
  return r->extra;
}

std::optional<bool> SysfsPower::external_power() {
  std::lock_guard<std::mutex> lock(mu_);
  const uint64_t now = mono_ms();
  if (ext_valid_ && now - ext_at_ms_ < cfg_.external_cache_ms) return ext_cached_;
  if (battery_dir_.empty() && supply_dir_.empty()) {
    if (now - locate_at_ms_ < kRelocateMs) return std::nullopt;
    locate();
  }
  std::optional<bool> ext = read_external_supply();
  if (!ext && !battery_dir_.empty()) {
    // One attribute only: `status` costs less than the whole uevent.
    if (auto st = read_line(battery_dir_ + "/status")) ext = status_external(*st);
  }
  ext_cached_ = ext;
  ext_at_ms_ = now;
  ext_valid_ = true;
  return ext;
}

bool SysfsPower::power_off() {
  if (!cfg_.can_power_off || cfg_.poweroff_argv.empty()) return false;
  std::string error;
  log_to(cfg_.log, hg::LogLevel::Info, "power off requested");
  if (!run_command(cfg_.poweroff_argv, cfg_.poweroff_timeout_ms, error)) {
    log_to(cfg_.log, hg::LogLevel::Error, "power off failed: " + error);
    return false;
  }
  return true;
}

}  // namespace cz::periph
