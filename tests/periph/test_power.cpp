#include <unistd.h>

#include "check.hpp"
#include "fake_fs.hpp"
#include "periph/sysfs_power.hpp"

using cz::periph::PowerConfig;
using cz::periph::SysfsPower;

namespace {

const char* kChargingUevent =
    "POWER_SUPPLY_NAME=bq27220-0\n"
    "POWER_SUPPLY_TYPE=Battery\n"
    "POWER_SUPPLY_STATUS=Charging\n"
    "POWER_SUPPLY_PRESENT=1\n"
    "POWER_SUPPLY_VOLTAGE_NOW=3912000\n"
    "POWER_SUPPLY_CURRENT_NOW=250000\n"
    "POWER_SUPPLY_CAPACITY=76\n"
    "POWER_SUPPLY_TEMP=234\n"
    "POWER_SUPPLY_TIME_TO_FULL_NOW=2520\n"
    "POWER_SUPPLY_CHARGE_FULL=1500000\n";

std::string battery_tree(const std::string& name, const std::string& uevent) {
  const std::string root = fakefs::fresh_root(name);
  fakefs::put(root, "sys/class/power_supply/bq27220-0/type", "Battery\n");
  fakefs::put(root, "sys/class/power_supply/bq27220-0/uevent", uevent);
  fakefs::put(root, "sys/class/power_supply/bq27220-0/status", "Charging\n");
  return root;
}

PowerConfig cfg_for(const std::string& root) {
  PowerConfig c;
  c.root = root;
  return c;
}

}  // namespace

TEST("power: reads the bq27220 uevent") {
  const std::string root = battery_tree("power_read", kChargingUevent);
  SysfsPower p(cfg_for(root));
  CHECK(p.found());
  auto st = p.read();
  CHECK(st.has_value());
  if (!st) return;
  CHECK(st->battery_present == std::optional<bool>(true));
  CHECK(st->battery_mv == std::optional<uint16_t>(3912));
  CHECK(st->battery_percent == std::optional<uint8_t>(76));
  CHECK(st->charging == std::optional<bool>(true));
  CHECK(st->external_power == std::optional<bool>(true));
  auto ex = p.extra();
  CHECK(ex.has_value());
  if (!ex) return;
  CHECK(ex->current_ma == std::optional<int32_t>(250));
  CHECK(ex->temperature_c.has_value() && *ex->temperature_c > 23.39 && *ex->temperature_c < 23.41);
  CHECK(ex->time_to_full_min == std::optional<int32_t>(42));
}

TEST("power: status texts map to charging and external power") {
  CHECK(SysfsPower::status_charging("Charging") == std::optional<bool>(true));
  CHECK(SysfsPower::status_external("Charging") == std::optional<bool>(true));
  CHECK(SysfsPower::status_charging("Discharging") == std::optional<bool>(false));
  CHECK(SysfsPower::status_external("Discharging") == std::optional<bool>(false));
  CHECK(SysfsPower::status_charging("Full") == std::optional<bool>(false));
  CHECK(SysfsPower::status_external("Full") == std::optional<bool>(true));
  CHECK(SysfsPower::status_charging("Not charging") == std::optional<bool>(false));
  CHECK(SysfsPower::status_external("Not charging") == std::optional<bool>(true));
  CHECK(!SysfsPower::status_charging("Unknown").has_value());
  CHECK(!SysfsPower::status_external("Unknown").has_value());
  CHECK(!SysfsPower::status_external("").has_value());

  auto r = SysfsPower::parse_uevent("POWER_SUPPLY_STATUS=Discharging\nPOWER_SUPPLY_CAPACITY=140\n");
  CHECK(r.has_value());
  if (!r) return;
  CHECK(r->status.charging == std::optional<bool>(false));
  CHECK(r->status.external_power == std::optional<bool>(false));
  CHECK(r->status.battery_percent == std::optional<uint8_t>(100));  // clamped
  CHECK(!r->status.battery_mv.has_value());
  CHECK(!SysfsPower::parse_uevent("garbage\n").has_value());
}

TEST("power: a failed read is nullopt, never the previous reading") {
  const std::string root = battery_tree("power_fail", kChargingUevent);
  SysfsPower p(cfg_for(root));
  CHECK(p.read().has_value());
  fakefs::remove(root, "sys/class/power_supply/bq27220-0/uevent");
  CHECK(!p.read().has_value());
  CHECK(!p.extra().has_value());
  // A field the gauge stops reporting is missing, not stale.
  fakefs::put(root, "sys/class/power_supply/bq27220-0/uevent",
              "POWER_SUPPLY_STATUS=Discharging\nPOWER_SUPPLY_PRESENT=1\nPOWER_SUPPLY_CAPACITY=75\n");
  SysfsPower p2(cfg_for(root));
  auto st = p2.read();
  CHECK(st.has_value());
  if (!st) return;
  CHECK(!st->battery_mv.has_value());
  CHECK(st->battery_percent == std::optional<uint8_t>(75));
  CHECK(st->external_power == std::optional<bool>(false));
}

TEST("power: an absent cell reports present=false and no cell values") {
  const std::string root = battery_tree(
      "power_absent", "POWER_SUPPLY_STATUS=Unknown\nPOWER_SUPPLY_PRESENT=0\nPOWER_SUPPLY_VOLTAGE_NOW=0\n");
  SysfsPower p(cfg_for(root));
  auto st = p.read();
  CHECK(st.has_value());
  if (!st) return;
  CHECK(st->battery_present == std::optional<bool>(false));
  CHECK(!st->battery_mv.has_value());
  CHECK(!st->battery_percent.has_value());
  CHECK(!st->charging.has_value());
  CHECK(!st->external_power.has_value());
}

TEST("power: prefers a bq27 battery and a Mains supply's online flag") {
  const std::string root = fakefs::fresh_root("power_pick");
  fakefs::put(root, "sys/class/power_supply/aaa-battery/type", "Battery\n");
  fakefs::put(root, "sys/class/power_supply/aaa-battery/uevent", "POWER_SUPPLY_CAPACITY=1\n");
  fakefs::put(root, "sys/class/power_supply/bq27220-0/type", "Battery\n");
  fakefs::put(root, "sys/class/power_supply/bq27220-0/uevent",
              "POWER_SUPPLY_STATUS=Discharging\nPOWER_SUPPLY_CAPACITY=50\n");
  fakefs::put(root, "sys/class/power_supply/bq27220-0/status", "Discharging\n");
  fakefs::put(root, "sys/class/power_supply/usb/type", "USB\n");
  fakefs::put(root, "sys/class/power_supply/usb/online", "1\n");
  PowerConfig c = cfg_for(root);
  c.external_cache_ms = 0;
  SysfsPower p(c);
  CHECK(p.battery_path().size() > 9 && p.battery_path().substr(p.battery_path().size() - 9) == "bq27220-0");
  auto st = p.read();
  CHECK(st.has_value() && st->battery_percent == std::optional<uint8_t>(50));
  CHECK(st.has_value() && st->external_power == std::optional<bool>(true));  // the supply wins over the status
  CHECK(p.external_power() == std::optional<bool>(true));
  fakefs::put(root, "sys/class/power_supply/usb/online", "0\n");
  CHECK(p.external_power() == std::optional<bool>(false));
}

TEST("power: no battery at all") {
  const std::string root = fakefs::fresh_root("power_none");
  SysfsPower p(cfg_for(root));
  CHECK(!p.found());
  CHECK(!p.read().has_value());
  CHECK(!p.external_power().has_value());
}

TEST("power: external_power reads status only and caches") {
  const std::string root = battery_tree("power_ext", kChargingUevent);
  PowerConfig c = cfg_for(root);
  c.external_cache_ms = 0;
  SysfsPower p(c);
  CHECK(p.external_power() == std::optional<bool>(true));
  fakefs::put(root, "sys/class/power_supply/bq27220-0/status", "Discharging\n");
  CHECK(p.external_power() == std::optional<bool>(false));
  fakefs::put(root, "sys/class/power_supply/bq27220-0/status", "Full\n");
  CHECK(p.external_power() == std::optional<bool>(true));

  PowerConfig c2 = cfg_for(root);
  c2.external_cache_ms = 60000;
  SysfsPower cached(c2);
  CHECK(cached.external_power() == std::optional<bool>(true));
  fakefs::put(root, "sys/class/power_supply/bq27220-0/status", "Discharging\n");
  CHECK(cached.external_power() == std::optional<bool>(true));  // within the cache time
}

TEST("power: power_off runs the configured command without a shell") {
  const std::string root = battery_tree("power_off", kChargingUevent);
  const std::string marker = root + "/powered-off";
  PowerConfig c = cfg_for(root);
  c.poweroff_argv = {"touch", marker};  // looked up in PATH
  SysfsPower p(c);
  CHECK(p.can_power_off());
  CHECK(p.power_off());
  CHECK(::access(marker.c_str(), F_OK) == 0);

  PowerConfig failing = cfg_for(root);
  failing.poweroff_argv = {"false"};
  CHECK(!SysfsPower(failing).power_off());

  PowerConfig missing = cfg_for(root);
  missing.poweroff_argv = {root + "/no-such-program"};
  CHECK(!SysfsPower(missing).power_off());

  PowerConfig off = cfg_for(root);
  off.can_power_off = false;
  off.poweroff_argv = {"touch", root + "/must-not-exist"};
  SysfsPower p_off(off);
  CHECK(!p_off.can_power_off());
  CHECK(!p_off.power_off());
  CHECK(::access((root + "/must-not-exist").c_str(), F_OK) != 0);
}
