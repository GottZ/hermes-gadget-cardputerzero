#include "check.hpp"
#include "fake_fs.hpp"
#include "periph/backlight.hpp"

using cz::periph::Backlight;
using cz::periph::BacklightConfig;

TEST("backlight: percent maps onto max_brightness and back") {
  CHECK_EQ(Backlight::percent_to_raw(0, 100), 0);
  CHECK_EQ(Backlight::percent_to_raw(100, 100), 100);
  CHECK_EQ(Backlight::percent_to_raw(37, 100), 37);
  CHECK_EQ(Backlight::percent_to_raw(50, 255), 128);
  CHECK_EQ(Backlight::percent_to_raw(1, 255), 3);
  CHECK_EQ(Backlight::percent_to_raw(1, 10), 1);  // any lit percentage keeps the lowest step
  CHECK_EQ(Backlight::percent_to_raw(150, 100), 100);
  CHECK_EQ(Backlight::percent_to_raw(-5, 100), 0);
  CHECK_EQ(Backlight::percent_to_raw(50, 0), 0);
  CHECK_EQ(Backlight::raw_to_percent(0, 255), 0);
  CHECK_EQ(Backlight::raw_to_percent(255, 255), 100);
  CHECK_EQ(Backlight::raw_to_percent(128, 255), 50);
  CHECK_EQ(Backlight::raw_to_percent(1, 255), 1);
  for (int p = 0; p <= 100; ++p) CHECK_EQ(Backlight::raw_to_percent(Backlight::percent_to_raw(p, 100), 100), p);
}

TEST("backlight: writes and reads the sysfs device") {
  const std::string root = fakefs::fresh_root("backlight");
  fakefs::put(root, "sys/class/backlight/backlight/max_brightness", "100\n");
  fakefs::put(root, "sys/class/backlight/backlight/brightness", "100\n");
  BacklightConfig c;
  c.root = root;
  Backlight b(c);
  CHECK(b.available());
  CHECK_EQ(b.max_brightness(), 100);
  CHECK(b.get_percent() == std::optional<uint8_t>(100));
  CHECK(b.set_percent(40));
  CHECK_EQ(fakefs::get(root, "sys/class/backlight/backlight/brightness"), std::string("40"));
  CHECK(b.get_percent() == std::optional<uint8_t>(40));
  CHECK(b.set_percent(0));
  CHECK_EQ(fakefs::get(root, "sys/class/backlight/backlight/brightness"), std::string("0"));
  CHECK(b.set_percent(200));
  CHECK_EQ(fakefs::get(root, "sys/class/backlight/backlight/brightness"), std::string("100"));
}

TEST("backlight: another range and a missing device") {
  const std::string root = fakefs::fresh_root("backlight_255");
  fakefs::put(root, "sys/class/backlight/panel0/max_brightness", "255\n");
  fakefs::put(root, "sys/class/backlight/panel0/brightness", "0\n");
  BacklightConfig c;
  c.root = root;
  Backlight b(c);  // no "backlight" entry: the first one is taken
  CHECK(b.available());
  CHECK(b.set_percent(50));
  CHECK_EQ(fakefs::get(root, "sys/class/backlight/panel0/brightness"), std::string("128"));
  CHECK(b.get_percent() == std::optional<uint8_t>(50));

  BacklightConfig none;
  none.root = fakefs::fresh_root("backlight_none");
  Backlight missing(none);
  CHECK(!missing.available());
  CHECK(!missing.set_percent(50));
  CHECK(!missing.get_percent().has_value());
}
