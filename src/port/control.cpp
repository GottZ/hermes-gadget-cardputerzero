#include "control.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>

namespace cz {
namespace {

constexpr size_t kMaxLine = 64 * 1024;

bool fill_addr(const std::string& path, sockaddr_un& addr) {
  std::memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  if (path.size() >= sizeof(addr.sun_path)) return false;
  std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
  return true;
}

bool read_line(int fd, std::string& out, int timeout_ms) {
  out.clear();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  char buf[4096];
  while (out.size() < kMaxLine) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
    if (left <= 0) return false;
    pollfd p{fd, POLLIN, 0};
    if (::poll(&p, 1, static_cast<int>(left)) <= 0) return false;
    const ssize_t n = ::read(fd, buf, sizeof(buf));
    if (n <= 0) return !out.empty();
    out.append(buf, static_cast<size_t>(n));
    const size_t nl = out.find('\n');
    if (nl != std::string::npos) {
      out.resize(nl);
      return true;
    }
  }
  return false;
}

void write_all(int fd, const std::string& s) {
  size_t off = 0;
  while (off < s.size()) {
    const ssize_t n = ::send(fd, s.data() + off, s.size() - off, MSG_NOSIGNAL);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return;
    off += static_cast<size_t>(n);
  }
}

}  // namespace

bool ControlSocket::start(const std::string& path, std::string* error) {
  stop();
  path_ = path;
  sockaddr_un addr{};
  if (!fill_addr(path, addr)) {
    if (error) *error = "socket path too long";
    return false;
  }
  ::unlink(path.c_str());  // a stale socket from a crash; the state dir's lock keeps a live one safe
  fd_ = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  const mode_t old = ::umask(0177);
  const bool bound = fd_ >= 0 && ::bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
  ::umask(old);
  if (!bound || ::listen(fd_, 4) != 0) {
    if (error) *error = path + ": " + std::strerror(errno);
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    return false;
  }
  ::chmod(path.c_str(), 0600);
  if (pipe2(wake_, O_CLOEXEC | O_NONBLOCK) != 0) wake_[0] = wake_[1] = -1;
  stop_ = false;
  thread_ = std::thread([this] { run(); });
  return true;
}

void ControlSocket::stop() {
  if (thread_.joinable()) {
    stop_ = true;
    if (wake_[1] >= 0) {
      const char b = 1;
      (void)!::write(wake_[1], &b, 1);
    }
    thread_.join();
  }
  for (int& fd : wake_) {
    if (fd >= 0) ::close(fd);
    fd = -1;
  }
  if (fd_ >= 0) {
    ::close(fd_);
    fd_ = -1;
    ::unlink(path_.c_str());
  }
}

void ControlSocket::run() {
  while (!stop_) {
    pollfd p[2] = {{fd_, POLLIN, 0}, {wake_[0], POLLIN, 0}};
    if (::poll(p, 2, 1000) <= 0) continue;
    if (stop_ || (p[1].revents & POLLIN)) break;
    const int c = ::accept4(fd_, nullptr, nullptr, SOCK_CLOEXEC);
    if (c < 0) continue;
    std::string line;
    if (read_line(c, line, 5000)) {
      // Hand the command to the app thread and wait for its answer.
      struct Reply {
        std::mutex mu;
        std::condition_variable cv;
        bool done = false;
        std::string text;
      };
      auto reply = std::make_shared<Reply>();
      const bool queued = loop_.post([this, reply, line] {
        std::string r = handle_(line);
        std::lock_guard<std::mutex> lock(reply->mu);
        reply->text = std::move(r);
        reply->done = true;
        reply->cv.notify_all();
      });
      std::unique_lock<std::mutex> lock(reply->mu);
      if (!queued) reply->text = "@error app busy";
      else {
        for (int waited = 0; !reply->done && !stop_ && waited < 300; ++waited)
          reply->cv.wait_for(lock, std::chrono::milliseconds(100), [&] { return reply->done; });
        if (!reply->done) reply->text = "@error app did not answer";
      }
      write_all(c, reply->text + "\n");
    }
    ::close(c);
  }
}

std::string control_request(const std::string& path, const std::string& line, int timeout_ms) {
  sockaddr_un addr{};
  if (!fill_addr(path, addr)) return {};
  const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return {};
  std::string out;
  if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
    write_all(fd, line + "\n");
    read_line(fd, out, timeout_ms);
  }
  ::close(fd);
  return out;
}

}  // namespace cz
