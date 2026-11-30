// Reads Linux input devices (evdev) on a thread and hands each event to a
// callback (which posts it to the app thread). No EVIOCGRAB: the launcher keeps
// reading the same keyboard so that holding ESC can always end the app.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace cz {

struct InputEvent {
  uint16_t type = 0, code = 0;
  int32_t value = 0;
};

class EvdevReader {
 public:
  using Sink = std::function<void(const std::string& device, InputEvent)>;
  using Log = std::function<void(const std::string&)>;
  EvdevReader(Sink sink, Log log) : sink_(std::move(sink)), log_(std::move(log)) {}
  ~EvdevReader() { stop(); }
  // Paths to open (re-opened every 2 s while missing or after they vanish).
  // A path may also be an already-open fd given as "fd:N" (tests).
  void start(std::vector<std::string> paths);
  void stop();

 private:
  void run();
  Sink sink_;
  Log log_;
  std::vector<std::string> paths_;
  std::thread thread_;
  std::atomic<bool> stop_{false};
  int wake_[2] = {-1, -1};
};

// The evdev node of the device whose name (EVIOCGNAME / sysfs) is `name`, or empty.
std::string find_input_by_name(const std::string& name, const std::string& root = "");

// The keyboard the launcher uses: $APPLAUNCH_LINUX_KEYBOARD_DEVICE,
// $LV_LINUX_KEYBOARD_DEVICE, /dev/input/cardputer-zero-internal,
// /dev/input/by-path/platform-3f804000.i2c-event, or the device named "tca8418c".
std::string find_keyboard(const std::string& root = "");

}  // namespace cz
