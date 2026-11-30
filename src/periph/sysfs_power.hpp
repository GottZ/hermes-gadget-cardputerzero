// hg::Power from the kernel's power_supply class: the CardputerZero's BQ27220
// fuel gauge appears as /sys/class/power_supply/bq27220-0 (type Battery). Its
// `uevent` carries every property in one read (STATUS, PRESENT, VOLTAGE_NOW in
// µV, CURRENT_NOW in µA, CAPACITY in %, TEMP in 0.1 °C, TIME_TO_FULL_NOW in s).
//
// No separate USB/Mains supply was seen on the device, so external power is
// derived from the battery STATUS: Charging, Full and "Not charging" mean a
// supply is connected, Discharging means none, anything else is unknown. Should
// a Mains/USB supply with an `online` attribute exist, it is used instead.
//
// power_off() runs a configurable command (default `systemctl poweroff`).
#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "hg/hal.hpp"
#include "periph/common.hpp"

namespace cz::periph {

struct PowerConfig {
  std::string root = "/";
  // Battery directory name under /sys/class/power_supply; empty finds it (type
  // Battery, a name starting with "bq27" preferred).
  std::string battery_name;
  std::vector<std::string> poweroff_argv = {"systemctl", "poweroff"};
  bool can_power_off = true;
  int poweroff_timeout_ms = 15000;
  // external_power() is polled every 100 ms while the screen is dark; a read of
  // the gauge costs I2C transfers, so the answer is reused for this long.
  uint32_t external_cache_ms = 1000;
  LogFn log;
};

// Readings that hg::PowerStatus has no field for, for App::set_sensor.
struct PowerExtra {
  std::optional<int32_t> current_ma;   // positive while charging (the driver's sign)
  std::optional<double> temperature_c; // the gauge's battery temperature
  std::optional<int32_t> time_to_full_min;
};

struct BatteryReading {
  hg::PowerStatus status;
  PowerExtra extra;
};

class SysfsPower final : public hg::Power {
 public:
  explicit SysfsPower(PowerConfig cfg = {});

  // True when a battery directory was found (or is configured and exists).
  bool found() const;
  std::string battery_path() const;

  std::optional<hg::PowerStatus> read() override;
  bool can_power_off() const override { return cfg_.can_power_off; }
  bool power_off() override;
  std::optional<bool> external_power() override;

  // The extra readings, from a fresh read; nullopt when the read failed.
  std::optional<PowerExtra> extra();
  // Status and extras from one read of the gauge.
  std::optional<BatteryReading> read_all();

  // STATUS text → (charging, external power). Exposed for tests.
  static std::optional<bool> status_charging(const std::string& status);
  static std::optional<bool> status_external(const std::string& status);
  // Parses a power_supply uevent into a reading (no I/O). nullopt when it is
  // not a battery uevent at all (no POWER_SUPPLY_ keys).
  static std::optional<BatteryReading> parse_uevent(const std::string& text);

 private:
  void locate();
  std::optional<bool> read_external_supply();
  PowerConfig cfg_;
  mutable std::mutex mu_;
  std::string battery_dir_;   // empty: not found
  std::string supply_dir_;    // a Mains/USB supply with `online`, if any
  uint64_t locate_at_ms_ = 0;
  std::optional<bool> ext_cached_;
  uint64_t ext_at_ms_ = 0;
  bool ext_valid_ = false;
};

}  // namespace cz::periph
