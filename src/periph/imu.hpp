// Motion and heading from the CardputerZero's IIO sensors: the BMI270
// accelerometer/gyro (`bmi270`, in_accel_{x,y,z}_raw × in_accel_scale in m/s²)
// and the BMM150 magnetometer (`bmm150`, in_magn_{x,y,z}_raw × in_magn_scale,
// Gauss per IIO). Devices are found by their `name` file: the iio:deviceN
// numbers are not stable across boots.
//
// A thread samples at a settable rate (10 Hz by default) and reports
// - on_motion(x_mg, y_mg, z_mg): lightly smoothed acceleration in the SDK's
//   device frame (+x towards the picture's right, +y towards its top, +z out of
//   the screen; flat with the screen up reads about (0, 0, +1000)), for
//   App::on_motion. Chip axes reach the device frame through AxisMap;
// - on_heading(deg): a tilt-compensated magnetic compass heading, 0..360,
//   0 = magnetic north, only when the magnetometer is there.
// Callbacks run on the IMU thread: hand them to the app thread (MainLoop::post).
//
// Both axis maps default to identity and must be confirmed on the device (see
// docs/porting.md "Motion": face down z ≈ -1000, screen up z ≈ +1000, picture
// top up y ≈ +1000). The magnetometer needs its own map: it is a separate chip
// that may sit rotated on the board.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "periph/common.hpp"

namespace cz::periph {

struct Vec3 {
  double x = 0, y = 0, z = 0;
};

// Device axis = sign × chip axis `from` (0 = x, 1 = y, 2 = z).
struct AxisMap {
  uint8_t x_from = 0;
  int8_t x_sign = 1;
  uint8_t y_from = 1;
  int8_t y_sign = 1;
  uint8_t z_from = 2;
  int8_t z_sign = 1;

  Vec3 apply(const Vec3& chip) const;
  // A permutation of the three axes with signs of ±1.
  bool valid() const;
};

constexpr double kStandardGravity = 9.80665;  // m/s² per g

// m/s² to milli-g, rounded and clamped to the int16 range.
int16_t ms2_to_mg(double ms2);

// Heading in degrees [0, 360) of the device's forward direction from a
// gravity-opposing acceleration vector (the accelerometer at rest) and the
// magnetic field, both in the device frame. Forward is the picture's top (+y)
// while the device lies closer to flat than upright, and the device's back (-z)
// once it stands more upright, so the heading stays defined when held up like a
// camera. nullopt when either vector is too small or they are parallel.
std::optional<double> tilt_compensated_heading(const Vec3& accel, const Vec3& mag);

struct ImuConfig {
  std::string root = "/";
  std::string accel_name = "bmi270";
  std::string mag_name = "bmm150";
  double rate_hz = 10.0;
  AxisMap accel_map;  // identity: to verify on the device
  AxisMap mag_map;    // identity: to verify on the device
  // Hard-iron offset in the magnetometer's unit (after scale), subtracted before
  // the axis map. Zero until someone calibrates the device.
  Vec3 mag_offset;
  // Weight of the newest sample in the exponential smoothing (1: none).
  double smoothing = 0.5;
  LogFn log;
};

class ImuReader {
 public:
  using MotionFn = std::function<void(int16_t x_mg, int16_t y_mg, int16_t z_mg)>;
  using HeadingFn = std::function<void(double deg)>;

  explicit ImuReader(ImuConfig cfg = {});
  ~ImuReader();
  ImuReader(const ImuReader&) = delete;
  ImuReader& operator=(const ImuReader&) = delete;

  // Finds the sensors. False when there is no accelerometer.
  bool open();
  bool has_accel() const { return !accel_dir_.empty(); }
  bool has_mag() const { return !mag_dir_.empty(); }

  // Set before start().
  void set_on_motion(MotionFn fn) { on_motion_ = std::move(fn); }
  void set_on_heading(HeadingFn fn) { on_heading_ = std::move(fn); }

  bool start();
  void stop();
  bool running() const { return thread_.joinable(); }

  // Sampling rate, clamped to 0.2..100 Hz; takes effect at the next sample.
  // While dozing keep it at 1 Hz or more: the core ignores motion older than 2 s.
  void set_rate_hz(double hz);
  double rate_hz() const;
  void pause();
  void resume();
  bool paused() const;

  // One read and the callbacks, on the calling thread (tests, or a port that
  // drives its own loop). Not to be mixed with a running thread.
  bool sample_once();

  // The last smoothed motion sample, the last heading.
  std::optional<Vec3> last_motion_mg() const;
  std::optional<double> last_heading() const;
  // The BMI270's die temperature, read now: (raw + offset) × scale / 1000.
  std::optional<double> imu_temp_c() const;

 private:
  void run();
  std::optional<Vec3> read_vec(const std::string& dir, const char* kind, double scale) const;
  void log(hg::LogLevel level, const std::string& msg) const;

  ImuConfig cfg_;
  std::string accel_dir_, mag_dir_;
  double accel_scale_ = 0, mag_scale_ = 0;
  MotionFn on_motion_;
  HeadingFn on_heading_;

  std::thread thread_;
  mutable std::mutex mu_;
  std::condition_variable cv_;
  bool quit_ = false;
  bool paused_ = false;
  double rate_hz_ = 10.0;

  // Smoothing state and the latest results (sample thread; read under mu_).
  bool have_ema_ = false;
  std::atomic<bool> reset_ema_{false};  // set by resume(), taken by the sampler
  Vec3 ema_ms2_;
  std::optional<Vec3> last_mg_;
  std::optional<double> last_heading_;
  int accel_failures_ = 0;
  bool accel_failing_logged_ = false;
};

}  // namespace cz::periph
