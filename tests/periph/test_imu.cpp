#include <atomic>
#include <cmath>
#include <vector>

#include "check.hpp"
#include "fake_fs.hpp"
#include "periph/imu.hpp"

using cz::periph::AxisMap;
using cz::periph::ImuConfig;
using cz::periph::ImuReader;
using cz::periph::Vec3;

namespace {

constexpr double kPi = 3.14159265358979323846;

// A rotation as three columns: the device's x, y and z axes expressed in the
// world frame (x east, y north, z up).
struct Rot {
  Vec3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
};

Vec3 rotate_about(const Vec3& v, const Vec3& axis, double deg) {
  const double a = deg * kPi / 180.0, c = std::cos(a), s = std::sin(a);
  const double d = axis.x * v.x + axis.y * v.y + axis.z * v.z;
  const Vec3 cr{axis.y * v.z - axis.z * v.y, axis.z * v.x - axis.x * v.z, axis.x * v.y - axis.y * v.x};
  return {v.x * c + cr.x * s + axis.x * d * (1 - c), v.y * c + cr.y * s + axis.y * d * (1 - c),
          v.z * c + cr.z * s + axis.z * d * (1 - c)};
}

// Turns the whole device about a world axis.
Rot turn(const Rot& r, const Vec3& axis, double deg) {
  return {rotate_about(r.x, axis, deg), rotate_about(r.y, axis, deg), rotate_about(r.z, axis, deg)};
}

// A world vector in device coordinates.
Vec3 to_device(const Rot& r, const Vec3& w) {
  return {r.x.x * w.x + r.x.y * w.y + r.x.z * w.z, r.y.x * w.x + r.y.y * w.y + r.y.z * w.z,
          r.z.x * w.x + r.z.y * w.y + r.z.z * w.z};
}

// Heading of a device in orientation r: gravity-opposing accel (up) and a field
// pointing north and down (inclination ~63 degrees, as in central Europe).
std::optional<double> heading_for(const Rot& r) {
  const Vec3 up = to_device(r, {0, 0, 9.81});
  const Vec3 field = to_device(r, {0, 0.2, -0.4});
  return cz::periph::tilt_compensated_heading(up, field);
}

bool near_deg(std::optional<double> h, double want, double tol = 0.5) {
  if (!h) return false;
  double d = std::fmod(std::fabs(*h - want), 360.0);
  if (d > 180) d = 360 - d;
  return d <= tol;
}

// Yaw: positive turns the picture's top from north towards east (clockwise seen from above).
Rot yawed(double deg) { return turn(Rot{}, {0, 0, 1}, -deg); }

std::string imu_tree(const std::string& name, bool with_mag) {
  const std::string root = fakefs::fresh_root(name);
  const std::string a = "sys/bus/iio/devices/iio:device1/";
  fakefs::put(root, "sys/bus/iio/devices/iio:device0/name", "m5ioe1\n");
  fakefs::put(root, a + "name", "bmi270\n");
  fakefs::put(root, a + "in_accel_scale", "0.002394\n");
  fakefs::put(root, a + "in_accel_x_raw", "-281\n");
  fakefs::put(root, a + "in_accel_y_raw", "16\n");
  fakefs::put(root, a + "in_accel_z_raw", "4110\n");
  fakefs::put(root, a + "in_temp_raw", "1536\n");
  fakefs::put(root, a + "in_temp_offset", "11776\n");
  fakefs::put(root, a + "in_temp_scale", "1.953125\n");
  if (with_mag) {
    const std::string m = "sys/bus/iio/devices/iio:device2/";
    fakefs::put(root, m + "name", "bmm150\n");
    fakefs::put(root, m + "in_magn_scale", "0.000625\n");
    // Flat, picture top to the north: field north and down.
    fakefs::put(root, m + "in_magn_x_raw", "0\n");
    fakefs::put(root, m + "in_magn_y_raw", "320\n");
    fakefs::put(root, m + "in_magn_z_raw", "-640\n");
  }
  return root;
}

}  // namespace

TEST("imu: axis maps permute and flip chip axes") {
  const Vec3 chip{1, 2, 3};
  AxisMap id;
  const Vec3 a = id.apply(chip);
  CHECK(a.x == 1 && a.y == 2 && a.z == 3);
  AxisMap m{1, -1, 0, 1, 2, -1};  // device x = -chip y, device y = chip x, device z = -chip z
  const Vec3 b = m.apply(chip);
  CHECK(b.x == -2 && b.y == 1 && b.z == -3);
  CHECK(id.valid());
  CHECK(m.valid());
  const AxisMap twice{0, 1, 0, 1, 2, 1}, bad_sign{0, 2, 1, 1, 2, 1}, bad_axis{3, 1, 1, 1, 2, 1};
  CHECK(!twice.valid());     // chip x feeds two device axes
  CHECK(!bad_sign.valid());  // sign 2
  CHECK(!bad_axis.valid());  // no chip axis 3
}

TEST("imu: m/s^2 to milli-g") {
  CHECK_EQ(cz::periph::ms2_to_mg(9.80665), static_cast<int16_t>(1000));
  CHECK_EQ(cz::periph::ms2_to_mg(-2 * 9.80665), static_cast<int16_t>(-2000));
  CHECK_EQ(cz::periph::ms2_to_mg(0.0), static_cast<int16_t>(0));
  CHECK_EQ(cz::periph::ms2_to_mg(1e9), static_cast<int16_t>(32767));
  CHECK_EQ(cz::periph::ms2_to_mg(-1e9), static_cast<int16_t>(-32767));
  // The device's measured "flat on the table" raw z: 4110 LSB at 0.002394 m/s^2 per LSB.
  CHECK_EQ(cz::periph::ms2_to_mg(4110 * 0.002394), static_cast<int16_t>(1003));
}

TEST("imu: heading of known orientations, flat and tilted") {
  CHECK(near_deg(heading_for(Rot{}), 0));
  CHECK(near_deg(heading_for(yawed(90)), 90));
  CHECK(near_deg(heading_for(yawed(180)), 180));
  CHECK(near_deg(heading_for(yawed(270)), 270));
  CHECK(near_deg(heading_for(yawed(37.5)), 37.5));
  // Tilts about the device's own axes must not move the heading.
  const Rot north = Rot{};
  CHECK(near_deg(heading_for(turn(north, north.x, 30)), 0));   // picture top raised
  CHECK(near_deg(heading_for(turn(north, north.y, -25)), 0));  // rolled
  Rot r = yawed(135);
  r = turn(r, r.x, 25);
  r = turn(r, r.y, -15);
  CHECK(near_deg(heading_for(r), 135));
  // Held up like a camera (picture top up, back facing north): the back gives the heading.
  Rot upright = turn(Rot{}, {1, 0, 0}, 90);  // y up, z (screen) to the south, back to the north
  CHECK(near_deg(heading_for(upright), 0));
  Rot upright_east = turn(yawed(90), yawed(90).x, 90);
  CHECK(near_deg(heading_for(upright_east), 90));
  // Degenerate input.
  CHECK(!cz::periph::tilt_compensated_heading({0, 0, 0}, {0, 1, 0}).has_value());
  CHECK(!cz::periph::tilt_compensated_heading({0, 0, 9.81}, {0, 0, -0.5}).has_value());  // field vertical
}

TEST("imu: reads bmi270 and bmm150 by name and reports motion and heading") {
  const std::string root = imu_tree("imu_read", true);
  ImuConfig c;
  c.root = root;
  c.smoothing = 1.0;
  ImuReader imu(c);
  CHECK(imu.open());
  CHECK(imu.has_accel());
  CHECK(imu.has_mag());
  int16_t mx = 0, my = 0, mz = 0;
  int motions = 0;
  std::optional<double> heading;
  imu.set_on_motion([&](int16_t x, int16_t y, int16_t z) {
    mx = x;
    my = y;
    mz = z;
    ++motions;
  });
  imu.set_on_heading([&](double d) { heading = d; });
  CHECK(imu.sample_once());
  CHECK_EQ(motions, 1);
  CHECK_EQ(mx, static_cast<int16_t>(-69));  // -281 * 0.002394 m/s^2
  CHECK_EQ(my, static_cast<int16_t>(4));
  CHECK(mz > 995 && mz < 1010);
  CHECK(heading.has_value());
  auto t = imu.imu_temp_c();
  CHECK(t.has_value() && std::fabs(*t - 26.0) < 1e-6);

  // Exactly level (the measured sample above is tilted by ~4 degrees, which the
  // fake field does not follow): picture top to the north.
  fakefs::put(root, "sys/bus/iio/devices/iio:device1/in_accel_x_raw", "0\n");
  fakefs::put(root, "sys/bus/iio/devices/iio:device1/in_accel_y_raw", "0\n");
  CHECK(imu.sample_once());
  CHECK(near_deg(heading, 0, 0.5));

  // Turned to face east: the field now comes from the device's left.
  fakefs::put(root, "sys/bus/iio/devices/iio:device2/in_magn_x_raw", "-320\n");
  fakefs::put(root, "sys/bus/iio/devices/iio:device2/in_magn_y_raw", "0\n");
  CHECK(imu.sample_once());
  CHECK(near_deg(heading, 90, 3.0));
}

TEST("imu: axis map and smoothing apply to samples") {
  const std::string root = imu_tree("imu_map", false);
  ImuConfig c;
  c.root = root;
  c.smoothing = 0.5;
  c.accel_map = AxisMap{0, 1, 1, 1, 2, -1};  // z flipped: this chip would sit upside down
  ImuReader imu(c);
  CHECK(imu.open());
  CHECK(!imu.has_mag());
  std::vector<int16_t> zs;
  bool any_heading = false;
  imu.set_on_motion([&](int16_t, int16_t, int16_t z) { zs.push_back(z); });
  imu.set_on_heading([&](double) { any_heading = true; });
  CHECK(imu.sample_once());
  fakefs::put(root, "sys/bus/iio/devices/iio:device1/in_accel_z_raw", "0\n");
  CHECK(imu.sample_once());
  CHECK_EQ(zs.size(), static_cast<size_t>(2));
  if (zs.size() == 2) {
    CHECK(zs[0] < -995 && zs[0] > -1010);
    CHECK(zs[1] < -495 && zs[1] > -510);  // halfway towards 0
  }
  CHECK(!any_heading);
  // A failed read gives no callback (no stale value).
  fakefs::remove(root, "sys/bus/iio/devices/iio:device1/in_accel_x_raw");
  CHECK(!imu.sample_once());
  CHECK_EQ(zs.size(), static_cast<size_t>(2));
}

TEST("imu: the thread samples at its rate, pauses and stops") {
  const std::string root = imu_tree("imu_thread", true);
  ImuConfig c;
  c.root = root;
  c.rate_hz = 50;
  ImuReader imu(c);
  std::atomic<int> motions{0}, headings{0};
  imu.set_on_motion([&](int16_t, int16_t, int16_t) { ++motions; });
  imu.set_on_heading([&](double) { ++headings; });
  CHECK(imu.start());
  CHECK(fakefs::wait_for([&] { return motions.load() >= 5; }, 2000));
  CHECK(headings.load() >= 1);
  imu.pause();
  std::this_thread::sleep_for(std::chrono::milliseconds(60));
  const int at_pause = motions.load();
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  CHECK(motions.load() <= at_pause + 1);
  imu.set_rate_hz(100);
  imu.resume();
  CHECK(fakefs::wait_for([&] { return motions.load() >= at_pause + 5; }, 2000));
  imu.stop();
  CHECK(!imu.running());
  const int at_stop = motions.load();
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  CHECK_EQ(motions.load(), at_stop);
}

TEST("imu: no accelerometer") {
  ImuConfig c;
  c.root = fakefs::fresh_root("imu_none");
  ImuReader imu(c);
  CHECK(!imu.open());
  CHECK(!imu.start());
  CHECK(!imu.sample_once());
  CHECK(!imu.imu_temp_c().has_value());
}
