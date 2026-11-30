// The headphone jack switch: the ES8389 codec's evdev device "ES8389-Audio
// Headphones" reports SW_HEADPHONE_INSERT. The node number (event4 today) is
// not stable, so the device is found by name through /sys/class/input. The
// state at start comes from EVIOCGSW; a reader thread follows the changes.
//
// The callback runs on the reader thread: hand it to the app thread.
#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "periph/common.hpp"

namespace cz::periph {

struct HeadphoneConfig {
  std::string root = "/";
  std::string device_name = "ES8389-Audio Headphones";
  // Overrides the lookup (a node path); empty finds the device by name.
  std::string device_path;
  // Reads the switch state of an open device; default EVIOCGSW. Tests set their own.
  std::function<std::optional<bool>(int fd)> query_state;
  // Also report the state found at start (and after a reconnect) through the callback.
  bool report_initial = true;
  LogFn log;
};

class HeadphoneJack {
 public:
  using ChangeFn = std::function<void(bool inserted)>;

  explicit HeadphoneJack(HeadphoneConfig cfg = {});
  ~HeadphoneJack();
  HeadphoneJack(const HeadphoneJack&) = delete;
  HeadphoneJack& operator=(const HeadphoneJack&) = delete;

  void set_on_change(ChangeFn fn) { on_change_ = std::move(fn); }  // before start()
  // Finds and opens the device and starts the reader. False when there is no such device.
  bool start();
  void stop();
  // The last known state; nullopt before it is known.
  std::optional<bool> inserted() const;
  std::string device_path() const;

  // EVIOCGSW on an evdev fd: SW_HEADPHONE_INSERT, nullopt when the ioctl fails.
  static std::optional<bool> query_evdev(int fd);

 private:
  void run();
  bool open_device();
  void set_state(bool inserted, bool force_report);
  void log(hg::LogLevel level, const std::string& msg) const;

  HeadphoneConfig cfg_;
  ChangeFn on_change_;
  std::thread thread_;
  std::atomic<bool> quit_{false};
  int wake_[2] = {-1, -1};  // stop() writes here to end the reader's poll
  int fd_ = -1;
  mutable std::mutex mu_;
  std::optional<bool> state_;
  std::string path_;
};

}  // namespace cz::periph
