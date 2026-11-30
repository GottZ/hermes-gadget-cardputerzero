#include "periph/lirc_io.hpp"

#include <fcntl.h>
#include <linux/lirc.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <sstream>

namespace cz::periph {

std::string find_lirc_device(std::string_view root, std::string_view driver) {
  const std::string base = path_join(root, "sys/class/rc");
  for (const auto& rc : list_dir(base)) {
    if (rc.rfind("rc", 0) != 0) continue;
    const std::string dir = base + "/" + rc;
    auto uevent = read_text(dir + "/uevent", 4096);
    if (!uevent) continue;
    std::istringstream in(*uevent);
    std::string line;
    bool match = false;
    while (std::getline(in, line))
      if (trim(line) == "DRV_NAME=" + std::string(driver)) match = true;
    if (!match) continue;
    for (const auto& e : list_dir(dir))
      if (e.rfind("lirc", 0) == 0 && e.size() > 4) return path_join(root, "dev/" + e);
  }
  return {};
}

LinuxLircIo::LinuxLircIo(LircConfig cfg) : cfg_(std::move(cfg)) {
  tx_path_ = cfg_.tx_device.empty() ? find_lirc_device(cfg_.root, cfg_.tx_driver) : cfg_.tx_device;
  rx_path_ = cfg_.rx_device.empty() ? find_lirc_device(cfg_.root, cfg_.rx_driver) : cfg_.rx_device;
  if (cfg_.log) {
    cfg_.log(hg::LogLevel::Info, "ir: transmitter " + (tx_path_.empty() ? std::string("none") : tx_path_) +
                                     ", receiver " + (rx_path_.empty() ? std::string("none") : rx_path_));
  }
}

LinuxLircIo::~LinuxLircIo() { rx_close(); }

bool LinuxLircIo::send(const std::vector<uint32_t>& pulses, uint32_t carrier_hz, uint32_t duty_pct,
                       std::string& error) {
  if (tx_path_.empty()) {
    error = "no IR transmitter";
    return false;
  }
  if (pulses.empty() || pulses.size() % 2 == 0) {
    error = "a transmission needs an odd number of durations";
    return false;
  }
  std::lock_guard<std::mutex> lock(tx_mu_);
  const int fd = ::open(tx_path_.c_str(), O_RDWR | O_CLOEXEC);
  if (fd < 0) {
    error = "cannot open " + tx_path_ + ": " + std::strerror(errno);
    return false;
  }
  uint32_t features = 0;
  if (::ioctl(fd, LIRC_GET_FEATURES, &features) == 0 && !(features & LIRC_CAN_SEND_PULSE)) {
    ::close(fd);
    error = tx_path_ + " cannot send pulses";
    return false;
  }
  uint32_t mode = LIRC_MODE_PULSE;
  if (::ioctl(fd, LIRC_SET_SEND_MODE, &mode) != 0) {
    error = std::string("LIRC_SET_SEND_MODE: ") + std::strerror(errno);
    ::close(fd);
    return false;
  }
  // Carrier and duty cycle are best effort: a transmitter without them still sends.
  bool carrier_ok = true;
  if (features & LIRC_CAN_SET_SEND_CARRIER) carrier_ok &= ::ioctl(fd, LIRC_SET_SEND_CARRIER, &carrier_hz) == 0;
  if (features & LIRC_CAN_SET_SEND_DUTY_CYCLE) carrier_ok &= ::ioctl(fd, LIRC_SET_SEND_DUTY_CYCLE, &duty_pct) == 0;
  if (!carrier_ok && !carrier_warned_ && cfg_.log) {
    cfg_.log(hg::LogLevel::Warn, "ir: carrier " + std::to_string(carrier_hz) + " Hz / duty " +
                                     std::to_string(duty_pct) + " % not accepted by " + tx_path_);
    carrier_warned_ = true;
  }
  const size_t bytes = pulses.size() * sizeof(uint32_t);
  ssize_t n;
  do {
    n = ::write(fd, pulses.data(), bytes);
  } while (n < 0 && errno == EINTR);
  const int write_errno = errno;
  ::close(fd);
  if (n < 0) {
    error = std::string("IR write failed: ") + std::strerror(write_errno);
    return false;
  }
  if (static_cast<size_t>(n) != bytes) {
    error = "IR write sent " + std::to_string(n / 4) + " of " + std::to_string(pulses.size()) + " durations";
    return false;
  }
  return true;
}

bool LinuxLircIo::rx_open(std::string& error) {
  if (rx_fd_ >= 0) return true;
  if (rx_path_.empty()) {
    error = "no IR receiver";
    return false;
  }
  const int fd = ::open(rx_path_.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) {
    error = "cannot open " + rx_path_ + ": " + std::strerror(errno);
    return false;
  }
  uint32_t features = 0;
  if (::ioctl(fd, LIRC_GET_FEATURES, &features) == 0 && !(features & LIRC_CAN_REC_MODE2)) {
    ::close(fd);
    error = rx_path_ + " cannot receive raw (MODE2)";
    return false;
  }
  uint32_t mode = LIRC_MODE_MODE2;
  if (::ioctl(fd, LIRC_SET_REC_MODE, &mode) != 0 && cfg_.log)
    cfg_.log(hg::LogLevel::Warn, std::string("ir: LIRC_SET_REC_MODE: ") + std::strerror(errno));
  rx_timeout_changed_ = false;
  if (cfg_.rx_timeout_us > 0 && (features & LIRC_CAN_SET_REC_TIMEOUT)) {
    uint32_t prev = 0;
    if (::ioctl(fd, LIRC_GET_REC_TIMEOUT, &prev) == 0) {
      uint32_t t = cfg_.rx_timeout_us;
      if (::ioctl(fd, LIRC_SET_REC_TIMEOUT, &t) == 0) {
        rx_prev_timeout_ = prev;
        rx_timeout_changed_ = true;
      }
    }
  }
  rx_fd_ = fd;
  return true;
}

int LinuxLircIo::rx_read(uint32_t* out, size_t max, int wait_ms) {
  if (rx_fd_ < 0 || max == 0) return -1;
  pollfd p{rx_fd_, POLLIN, 0};
  int r;
  do {
    r = ::poll(&p, 1, wait_ms);
  } while (r < 0 && errno == EINTR);
  if (r < 0) return -1;
  if (r == 0) return 0;
  if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) return -1;
  const ssize_t n = ::read(rx_fd_, out, max * sizeof(uint32_t));
  if (n < 0) return (errno == EAGAIN || errno == EINTR) ? 0 : -1;
  return static_cast<int>(static_cast<size_t>(n) / sizeof(uint32_t));
}

void LinuxLircIo::rx_close() {
  if (rx_fd_ < 0) return;
  if (rx_timeout_changed_) {
    uint32_t prev = rx_prev_timeout_;
    ::ioctl(rx_fd_, LIRC_SET_REC_TIMEOUT, &prev);
    rx_timeout_changed_ = false;
  }
  ::close(rx_fd_);
  rx_fd_ = -1;
}

}  // namespace cz::periph
