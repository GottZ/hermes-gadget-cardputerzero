#include "periph/headphone.hpp"

#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#include <climits>
#include <cstring>
#include <vector>

namespace cz::periph {

namespace {

// A vanished device (unbound driver, a test's writer gone) is looked for again this often.
constexpr int kReopenMs = 1000;

}  // namespace

HeadphoneJack::HeadphoneJack(HeadphoneConfig cfg) : cfg_(std::move(cfg)) {
  if (!cfg_.query_state) cfg_.query_state = &HeadphoneJack::query_evdev;
}

HeadphoneJack::~HeadphoneJack() { stop(); }

void HeadphoneJack::log(hg::LogLevel level, const std::string& msg) const {
  if (cfg_.log) cfg_.log(level, "headphones: " + msg);
}

std::optional<bool> HeadphoneJack::query_evdev(int fd) {
  constexpr size_t kBits = sizeof(unsigned long) * CHAR_BIT;
  unsigned long bits[(SW_MAX + kBits) / kBits] = {};
  if (::ioctl(fd, EVIOCGSW(sizeof(bits)), bits) < 0) return std::nullopt;
  return ((bits[SW_HEADPHONE_INSERT / kBits] >> (SW_HEADPHONE_INSERT % kBits)) & 1UL) != 0;
}

bool HeadphoneJack::open_device() {
  std::string path = cfg_.device_path.empty() ? find_input_device(cfg_.root, cfg_.device_name) : cfg_.device_path;
  if (path.empty()) return false;
  const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return false;
  fd_ = fd;
  {
    std::lock_guard<std::mutex> lock(mu_);
    path_ = path;
  }
  if (auto st = cfg_.query_state(fd)) set_state(*st, cfg_.report_initial);
  return true;
}

bool HeadphoneJack::start() {
  if (thread_.joinable()) return true;
  if (!open_device()) {
    log(hg::LogLevel::Warn, "no input device \"" + cfg_.device_name + "\"");
    return false;
  }
  if (::pipe2(wake_, O_CLOEXEC | O_NONBLOCK) != 0) {
    ::close(fd_);
    fd_ = -1;
    return false;
  }
  log(hg::LogLevel::Info, "reading " + device_path());
  quit_ = false;
  thread_ = std::thread([this] { run(); });
  return true;
}

void HeadphoneJack::stop() {
  quit_ = true;
  if (wake_[1] >= 0) {
    const char c = 'q';
    [[maybe_unused]] const ssize_t n = ::write(wake_[1], &c, 1);
  }
  if (thread_.joinable()) thread_.join();
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
  for (int& w : wake_) {
    if (w >= 0) ::close(w);
    w = -1;
  }
}

std::optional<bool> HeadphoneJack::inserted() const {
  std::lock_guard<std::mutex> lock(mu_);
  return state_;
}

std::string HeadphoneJack::device_path() const {
  std::lock_guard<std::mutex> lock(mu_);
  return path_;
}

void HeadphoneJack::set_state(bool inserted, bool force_report) {
  bool changed;
  {
    std::lock_guard<std::mutex> lock(mu_);
    changed = !state_ || *state_ != inserted;
    state_ = inserted;
  }
  if ((changed || force_report) && on_change_) on_change_(inserted);
}

void HeadphoneJack::run() {
  std::vector<uint8_t> pending;
  while (!quit_) {
    pollfd fds[2] = {{wake_[0], POLLIN, 0}, {fd_, POLLIN, 0}};
    const nfds_t n = fd_ >= 0 ? 2 : 1;
    const int r = ::poll(fds, n, fd_ >= 0 ? -1 : kReopenMs);
    if (quit_) break;
    if (r < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (fd_ < 0) {
      if (r == 0 && open_device()) log(hg::LogLevel::Info, "device back at " + device_path());
      continue;
    }
    if (!(fds[1].revents & (POLLIN | POLLHUP | POLLERR))) continue;
    bool lost = false;
    uint8_t buf[sizeof(input_event) * 16];
    while (true) {
      const ssize_t got = ::read(fd_, buf, sizeof(buf));
      if (got > 0) {
        pending.insert(pending.end(), buf, buf + got);
        continue;
      }
      if (got < 0 && errno == EINTR) continue;
      if (got < 0 && errno == EAGAIN) {
        if (fds[1].revents & (POLLHUP | POLLERR)) lost = true;
        break;
      }
      lost = true;  // EOF (a writer gone) or ENODEV (device removed)
      break;
    }
    size_t off = 0;
    while (pending.size() - off >= sizeof(input_event)) {
      input_event ev;
      std::memcpy(&ev, pending.data() + off, sizeof(ev));
      off += sizeof(ev);
      if (ev.type == EV_SW && ev.code == SW_HEADPHONE_INSERT) set_state(ev.value != 0, false);
    }
    pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(off));
    if (lost) {
      log(hg::LogLevel::Warn, "device " + device_path() + " went away; looking for it again");
      ::close(fd_);
      fd_ = -1;
      pending.clear();
    }
  }
}

}  // namespace cz::periph
