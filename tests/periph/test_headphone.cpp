#include <fcntl.h>
#include <linux/input.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <vector>

#include "check.hpp"
#include "fake_fs.hpp"
#include "periph/headphone.hpp"

using cz::periph::HeadphoneConfig;
using cz::periph::HeadphoneJack;

namespace {

// The evdev node is a FIFO the test writes struct input_event records into.
std::string jack_tree(const std::string& name) {
  const std::string root = fakefs::fresh_root(name);
  fakefs::put(root, "sys/class/input/event3/device/name", "tca8418c\n");
  fakefs::put(root, "sys/class/input/event4/device/name", "ES8389-Audio Headphones\n");
  fakefs::put(root, "dev/input/event3", "");
  std::error_code ec;
  std::filesystem::create_directories(root + "/dev/input", ec);
  ::mkfifo((root + "/dev/input/event4").c_str(), 0600);
  return root;
}

bool write_event(int fd, uint16_t type, uint16_t code, int32_t value) {
  input_event ev{};
  ev.type = type;
  ev.code = code;
  ev.value = value;
  return ::write(fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev));
}

struct Recorder {
  std::mutex mu;
  std::vector<bool> states;
  void add(bool s) {
    std::lock_guard<std::mutex> lock(mu);
    states.push_back(s);
  }
  size_t size() {
    std::lock_guard<std::mutex> lock(mu);
    return states.size();
  }
  std::vector<bool> copy() {
    std::lock_guard<std::mutex> lock(mu);
    return states;
  }
};

}  // namespace

TEST("headphones: initial state, then changes from evdev events") {
  const std::string root = jack_tree("jack");
  HeadphoneConfig c;
  c.root = root;
  c.query_state = [](int) { return std::optional<bool>(true); };  // EVIOCGSW stand-in
  HeadphoneJack jack(c);
  Recorder rec;
  jack.set_on_change([&](bool s) { rec.add(s); });
  CHECK(jack.start());
  CHECK_EQ(jack.device_path(), root + "/dev/input/event4");
  CHECK(jack.inserted() == std::optional<bool>(true));
  CHECK_EQ(rec.size(), static_cast<size_t>(1));  // the initial state is reported

  const int w = ::open((root + "/dev/input/event4").c_str(), O_WRONLY | O_CLOEXEC);
  CHECK(w >= 0);
  CHECK(write_event(w, EV_SW, SW_HEADPHONE_INSERT, 0));
  CHECK(write_event(w, EV_SYN, SYN_REPORT, 0));
  CHECK(fakefs::wait_for([&] { return rec.size() >= 2; }, 1000));
  CHECK(jack.inserted() == std::optional<bool>(false));
  // The same state again is no change; other switches and keys are ignored.
  CHECK(write_event(w, EV_SW, SW_HEADPHONE_INSERT, 0));
  CHECK(write_event(w, EV_SW, SW_MICROPHONE_INSERT, 1));
  CHECK(write_event(w, EV_KEY, KEY_A, 1));
  CHECK(write_event(w, EV_SW, SW_HEADPHONE_INSERT, 1));
  CHECK(write_event(w, EV_SYN, SYN_REPORT, 0));
  CHECK(fakefs::wait_for([&] { return rec.size() >= 3; }, 1000));
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  const auto states = rec.copy();
  CHECK_EQ(states.size(), static_cast<size_t>(3));
  if (states.size() == 3) {
    CHECK(states[0] == true);
    CHECK(states[1] == false);
    CHECK(states[2] == true);
  }
  jack.stop();
  ::close(w);
}

TEST("headphones: unknown initial state and a missing device") {
  const std::string root = jack_tree("jack_unknown");
  HeadphoneConfig c;
  c.root = root;  // the default EVIOCGSW fails on a FIFO: state unknown until an event
  HeadphoneJack jack(c);
  Recorder rec;
  jack.set_on_change([&](bool s) { rec.add(s); });
  CHECK(jack.start());
  CHECK(!jack.inserted().has_value());
  CHECK_EQ(rec.size(), static_cast<size_t>(0));
  const int w = ::open((root + "/dev/input/event4").c_str(), O_WRONLY | O_CLOEXEC);
  CHECK(write_event(w, EV_SW, SW_HEADPHONE_INSERT, 1));
  CHECK(fakefs::wait_for([&] { return rec.size() >= 1; }, 1000));
  CHECK(jack.inserted() == std::optional<bool>(true));
  jack.stop();
  ::close(w);

  HeadphoneConfig none;
  none.root = fakefs::fresh_root("jack_none");
  HeadphoneJack missing(none);
  CHECK(!missing.start());

  int p[2];
  CHECK(::pipe(p) == 0);
  CHECK(!HeadphoneJack::query_evdev(p[0]).has_value());
  ::close(p[0]);
  ::close(p[1]);
}
