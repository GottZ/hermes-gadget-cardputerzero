#include "evdev.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace cz {
namespace {

bool exists(const std::string& p) {
  struct stat st{};
  return stat(p.c_str(), &st) == 0;
}

}  // namespace

std::string find_input_by_name(const std::string& name, const std::string& root) {
  DIR* d = opendir((root + "/sys/class/input").c_str());
  if (!d) return {};
  std::string found;
  while (dirent* e = readdir(d)) {
    std::string entry = e->d_name;
    if (entry.rfind("event", 0) != 0) continue;
    std::ifstream f(root + "/sys/class/input/" + entry + "/device/name");
    std::string n;
    std::getline(f, n);
    if (n == name) {
      found = root + "/dev/input/" + entry;
      break;
    }
  }
  closedir(d);
  return found;
}

std::string find_keyboard(const std::string& root) {
  for (const char* var : {"APPLAUNCH_LINUX_KEYBOARD_DEVICE", "LV_LINUX_KEYBOARD_DEVICE"}) {
    const char* v = std::getenv(var);
    if (v && *v && exists(root + v)) return root + v;
  }
  for (const char* p : {"/dev/input/cardputer-zero-internal", "/dev/input/by-path/platform-3f804000.i2c-event"})
    if (exists(root + p)) return root + p;
  return find_input_by_name("tca8418c", root);
}

void EvdevReader::start(std::vector<std::string> paths) {
  stop();
  paths_ = std::move(paths);
  stop_ = false;
  if (pipe2(wake_, O_CLOEXEC | O_NONBLOCK) != 0) wake_[0] = wake_[1] = -1;
  thread_ = std::thread([this] { run(); });
}

void EvdevReader::stop() {
  if (!thread_.joinable()) return;
  stop_ = true;
  if (wake_[1] >= 0) {
    const char b = 1;
    (void)!::write(wake_[1], &b, 1);
  }
  thread_.join();
  for (int& fd : wake_) {
    if (fd >= 0) ::close(fd);
    fd = -1;
  }
}

void EvdevReader::run() {
  struct Dev {
    std::string path;
    int fd = -1;
    bool borrowed = false;  // "fd:N": not ours to close or reopen
    bool warned = false;
  };
  std::vector<Dev> devs;
  for (const auto& p : paths_) devs.push_back({p});
  auto last_open = std::chrono::steady_clock::time_point{};
  while (!stop_) {
    const auto now = std::chrono::steady_clock::now();
    if (now - last_open > std::chrono::seconds(2)) {
      last_open = now;
      for (auto& d : devs) {
        if (d.fd >= 0) continue;
        if (d.path.rfind("fd:", 0) == 0) {
          if (!d.borrowed) {
            d.fd = std::atoi(d.path.c_str() + 3);
            d.borrowed = true;
          }
          continue;
        }
        d.fd = ::open(d.path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (d.fd < 0 && !d.warned && log_) log_("input " + d.path + ": " + std::strerror(errno));
        d.warned = d.fd < 0;
        if (d.fd >= 0 && log_) log_("input " + d.path + " open");
      }
    }
    std::vector<pollfd> pfds;
    pfds.push_back({wake_[0], POLLIN, 0});
    for (auto& d : devs)
      if (d.fd >= 0) pfds.push_back({d.fd, POLLIN, 0});
    if (::poll(pfds.data(), pfds.size(), 1000) < 0 && errno != EINTR) break;
    if (stop_) break;
    size_t i = 1;
    for (auto& d : devs) {
      if (d.fd < 0) continue;
      const pollfd& p = pfds[i++];
      if (!(p.revents & (POLLIN | POLLHUP | POLLERR))) continue;
      input_event ev[32];
      for (;;) {
        const ssize_t n = ::read(d.fd, ev, sizeof(ev));
        if (n > 0) {
          for (size_t k = 0; k < static_cast<size_t>(n) / sizeof(input_event); ++k)
            sink_(d.path, InputEvent{ev[k].type, ev[k].code, ev[k].value});
          continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) break;
        // EOF or a vanished device (ENODEV): close and try again later.
        if (log_) log_("input " + d.path + " lost");
        if (!d.borrowed) ::close(d.fd);
        d.fd = -1;
        break;
      }
    }
  }
  for (auto& d : devs)
    if (d.fd >= 0 && !d.borrowed) ::close(d.fd);
}

}  // namespace cz
