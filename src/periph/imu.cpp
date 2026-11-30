#include "periph/imu.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace cz::periph {

namespace {

constexpr double kPi = 3.14159265358979323846;
// After this many failed accelerometer reads in a row the devices are looked up
// again by name (the driver may have been rebound under a new number).
constexpr int kRelocateAfterFailures = 20;

double component(const Vec3& v, uint8_t axis) { return axis == 0 ? v.x : axis == 1 ? v.y : v.z; }

Vec3 cross(const Vec3& a, const Vec3& b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double norm(const Vec3& a) { return std::sqrt(dot(a, a)); }
Vec3 scale(const Vec3& a, double s) { return {a.x * s, a.y * s, a.z * s}; }

}  // namespace

Vec3 AxisMap::apply(const Vec3& chip) const {
  return {x_sign * component(chip, x_from), y_sign * component(chip, y_from), z_sign * component(chip, z_from)};
}

bool AxisMap::valid() const {
  if (x_from > 2 || y_from > 2 || z_from > 2) return false;
  if (x_from == y_from || y_from == z_from || x_from == z_from) return false;
  for (int8_t s : {x_sign, y_sign, z_sign})
    if (s != 1 && s != -1) return false;
  return true;
}

int16_t ms2_to_mg(double ms2) {
  const double mg = std::round(ms2 / kStandardGravity * 1000.0);
  return static_cast<int16_t>(std::clamp(mg, -32767.0, 32767.0));
}

std::optional<double> tilt_compensated_heading(const Vec3& accel, const Vec3& mag) {
  const double an = norm(accel), mn = norm(mag);
  if (an < 1e-6 || mn < 1e-12) return std::nullopt;
  const Vec3 up = scale(accel, 1.0 / an);
  // East is horizontal and perpendicular to the field's north-pointing
  // horizontal part: m × up. North completes the right-handed set.
  Vec3 east = cross(mag, up);
  const double en = norm(east);
  if (en < 1e-3 * mn) return std::nullopt;  // the field is (nearly) vertical here
  east = scale(east, 1.0 / en);
  const Vec3 north = cross(up, east);
  // Forward: the picture's top while the device lies flatter than upright, its back otherwise.
  const Vec3 forward = std::fabs(up.y) <= std::fabs(up.z) ? Vec3{0, 1, 0} : Vec3{0, 0, -1};
  const double fe = dot(forward, east), fn = dot(forward, north);
  if (std::hypot(fe, fn) < 1e-6) return std::nullopt;
  double deg = std::atan2(fe, fn) * 180.0 / kPi;
  if (deg < 0) deg += 360.0;
  if (deg >= 360.0) deg -= 360.0;
  return deg;
}

ImuReader::ImuReader(ImuConfig cfg) : cfg_(std::move(cfg)) {
  rate_hz_ = std::clamp(cfg_.rate_hz, 0.2, 100.0);
  if (!cfg_.accel_map.valid()) {
    log(hg::LogLevel::Warn, "accel axis map is not a signed permutation; using identity");
    cfg_.accel_map = AxisMap{};
  }
  if (!cfg_.mag_map.valid()) {
    log(hg::LogLevel::Warn, "magnetometer axis map is not a signed permutation; using identity");
    cfg_.mag_map = AxisMap{};
  }
  cfg_.smoothing = std::clamp(cfg_.smoothing, 0.01, 1.0);
}

ImuReader::~ImuReader() { stop(); }

void ImuReader::log(hg::LogLevel level, const std::string& msg) const {
  if (cfg_.log) cfg_.log(level, "imu: " + msg);
}

bool ImuReader::open() {
  accel_dir_ = find_iio_device(cfg_.root, cfg_.accel_name);
  mag_dir_ = find_iio_device(cfg_.root, cfg_.mag_name);
  accel_scale_ = 0;
  mag_scale_ = 0;
  if (!accel_dir_.empty()) {
    auto s = read_double(accel_dir_ + "/in_accel_scale");
    if (s && *s > 0) accel_scale_ = *s;
    else {
      log(hg::LogLevel::Warn, accel_dir_ + ": no in_accel_scale");
      accel_dir_.clear();
    }
  }
  if (!mag_dir_.empty()) {
    auto s = read_double(mag_dir_ + "/in_magn_scale");
    mag_scale_ = s && *s > 0 ? *s : 1.0;  // the heading needs only the direction
  }
  if (accel_dir_.empty()) log(hg::LogLevel::Warn, "no " + cfg_.accel_name + " accelerometer found");
  else log(hg::LogLevel::Info, cfg_.accel_name + " at " + accel_dir_ + (mag_dir_.empty() ? "" : ", " + cfg_.mag_name + " at " + mag_dir_));
  return !accel_dir_.empty();
}

std::optional<Vec3> ImuReader::read_vec(const std::string& dir, const char* kind, double scale_factor) const {
  const std::string prefix = dir + "/in_" + kind + "_";
  auto x = read_int(prefix + "x_raw");
  auto y = read_int(prefix + "y_raw");
  auto z = read_int(prefix + "z_raw");
  if (!x || !y || !z) return std::nullopt;
  return Vec3{static_cast<double>(*x) * scale_factor, static_cast<double>(*y) * scale_factor,
              static_cast<double>(*z) * scale_factor};
}

bool ImuReader::sample_once() {
  if (accel_dir_.empty()) return false;
  auto chip = read_vec(accel_dir_, "accel", accel_scale_);
  if (!chip) {
    if (++accel_failures_ >= kRelocateAfterFailures) {
      accel_failures_ = 0;
      if (!accel_failing_logged_) log(hg::LogLevel::Warn, "accelerometer reads fail; looking for the devices again");
      accel_failing_logged_ = true;
      open();
    }
    return false;
  }
  accel_failures_ = 0;
  if (accel_failing_logged_) log(hg::LogLevel::Info, "accelerometer reads again");
  accel_failing_logged_ = false;

  const Vec3 dev = cfg_.accel_map.apply(*chip);
  if (reset_ema_.exchange(false)) have_ema_ = false;
  if (!have_ema_) {
    ema_ms2_ = dev;
    have_ema_ = true;
  } else {
    const double a = cfg_.smoothing;
    ema_ms2_ = {ema_ms2_.x + a * (dev.x - ema_ms2_.x), ema_ms2_.y + a * (dev.y - ema_ms2_.y),
                ema_ms2_.z + a * (dev.z - ema_ms2_.z)};
  }
  const int16_t x = ms2_to_mg(ema_ms2_.x), y = ms2_to_mg(ema_ms2_.y), z = ms2_to_mg(ema_ms2_.z);

  std::optional<double> heading;
  if (!mag_dir_.empty()) {
    if (auto m = read_vec(mag_dir_, "magn", mag_scale_)) {
      const Vec3 corrected{m->x - cfg_.mag_offset.x, m->y - cfg_.mag_offset.y, m->z - cfg_.mag_offset.z};
      heading = tilt_compensated_heading(ema_ms2_, cfg_.mag_map.apply(corrected));
    }
  }
  {
    std::lock_guard<std::mutex> lock(mu_);
    last_mg_ = Vec3{static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)};
    if (heading) last_heading_ = heading;
  }
  if (on_motion_) on_motion_(x, y, z);
  if (heading && on_heading_) on_heading_(*heading);
  return true;
}

std::optional<Vec3> ImuReader::last_motion_mg() const {
  std::lock_guard<std::mutex> lock(mu_);
  return last_mg_;
}

std::optional<double> ImuReader::last_heading() const {
  std::lock_guard<std::mutex> lock(mu_);
  return last_heading_;
}

std::optional<double> ImuReader::imu_temp_c() const {
  if (accel_dir_.empty()) return std::nullopt;
  auto raw = read_double(accel_dir_ + "/in_temp_raw");
  if (!raw) return std::nullopt;
  const double offset = read_double(accel_dir_ + "/in_temp_offset").value_or(0.0);
  const double sc = read_double(accel_dir_ + "/in_temp_scale").value_or(1.0);
  return (*raw + offset) * sc / 1000.0;
}

bool ImuReader::start() {
  if (thread_.joinable()) return true;
  if (accel_dir_.empty() && !open()) return false;
  {
    std::lock_guard<std::mutex> lock(mu_);
    quit_ = false;
  }
  thread_ = std::thread([this] { run(); });
  return true;
}

void ImuReader::stop() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    quit_ = true;
  }
  cv_.notify_all();
  if (thread_.joinable()) thread_.join();
}

void ImuReader::set_rate_hz(double hz) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    rate_hz_ = std::clamp(hz, 0.2, 100.0);
  }
  cv_.notify_all();
}

double ImuReader::rate_hz() const {
  std::lock_guard<std::mutex> lock(mu_);
  return rate_hz_;
}

void ImuReader::pause() {
  std::lock_guard<std::mutex> lock(mu_);
  paused_ = true;
}

void ImuReader::resume() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    paused_ = false;
    reset_ema_ = true;  // a fresh start: no smoothing towards a stale value
  }
  cv_.notify_all();
}

bool ImuReader::paused() const {
  std::lock_guard<std::mutex> lock(mu_);
  return paused_;
}

void ImuReader::run() {
  auto next = std::chrono::steady_clock::now();
  while (true) {
    {
      std::unique_lock<std::mutex> lock(mu_);
      if (quit_) return;
      if (paused_) {
        cv_.wait(lock, [&] { return quit_ || !paused_; });
        if (quit_) return;
        next = std::chrono::steady_clock::now();
      }
    }
    sample_once();
    std::unique_lock<std::mutex> lock(mu_);
    const auto period = std::chrono::microseconds(static_cast<int64_t>(1e6 / rate_hz_));
    next += period;
    const auto now = std::chrono::steady_clock::now();
    if (next < now) next = now;  // late (a slow read): no burst to catch up
    const double rate_at_wait = rate_hz_;
    cv_.wait_until(lock, next, [&] { return quit_ || paused_ || rate_hz_ != rate_at_wait; });
    if (rate_hz_ != rate_at_wait) next = std::chrono::steady_clock::now();
  }
}

}  // namespace cz::periph
