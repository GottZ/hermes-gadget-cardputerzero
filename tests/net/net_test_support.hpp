// Test helpers for cz_net_tests: an event recorder for WsCallbacks, the Python
// WebSocket server (tests/net/ws_test_server.py, started once per run) and a
// scripted raw TCP server for handshakes and frames no well-behaved server sends.
#pragma once

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/eventfd.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ws_protocol.hpp"
#include "ws_transport.hpp"

namespace nt {

using Clock = std::chrono::steady_clock;

inline long ms_since(Clock::time_point t) {
  return static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count());
}

inline void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

inline bool contains(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

struct Ev {
  enum Kind { Open, Text, Binary, Closed } kind;
  uint32_t gen;
  std::string data;  // text, binary bytes or close reason
  std::thread::id thread;
};

// Collects callbacks; declare it before the transport so it outlives it.
class Recorder {
 public:
  cz::net::WsCallbacks callbacks() {
    cz::net::WsCallbacks cb;
    cb.on_open = [this](uint32_t g) { push({Ev::Open, g, {}, std::this_thread::get_id()}); };
    cb.on_text = [this](uint32_t g, std::string t) { push({Ev::Text, g, std::move(t), std::this_thread::get_id()}); };
    cb.on_binary = [this](uint32_t g, std::vector<uint8_t> d) {
      push({Ev::Binary, g, std::string(d.begin(), d.end()), std::this_thread::get_id()});
    };
    cb.on_closed = [this](uint32_t g, std::string r) { push({Ev::Closed, g, std::move(r), std::this_thread::get_id()}); };
    cb.log = [this](hg::LogLevel, std::string m) {
      std::lock_guard<std::mutex> lock(mu_);
      logs_.push_back(std::move(m));
    };
    return cb;
  }

  bool wait(const std::function<bool(const std::vector<Ev>&)>& pred, int timeout_ms) {
    std::unique_lock<std::mutex> lock(mu_);
    return cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return pred(events_); });
  }
  size_t count(Ev::Kind k, uint32_t gen = 0) {
    std::lock_guard<std::mutex> lock(mu_);
    return count_locked(events_, k, gen);
  }
  bool wait_count(Ev::Kind k, size_t n, int timeout_ms, uint32_t gen = 0) {
    return wait([&](const std::vector<Ev>& e) { return count_locked(e, k, gen) >= n; }, timeout_ms);
  }
  bool wait_open(uint32_t gen, int timeout_ms) {
    return wait([&](const std::vector<Ev>& e) { return count_locked(e, Ev::Open, gen) || count_locked(e, Ev::Closed, gen); },
                timeout_ms) &&
           count(Ev::Open, gen) == 1;
  }
  bool wait_closed(uint32_t gen, int timeout_ms) { return wait_count(Ev::Closed, 1, timeout_ms, gen); }
  std::string reason(uint32_t gen) { return nth(Ev::Closed, 0, gen); }
  // The n-th event of a kind (data), "" when there is none.
  std::string nth(Ev::Kind k, size_t n, uint32_t gen = 0) {
    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& e : events_)
      if (e.kind == k && (gen == 0 || e.gen == gen) && n-- == 0) return e.data;
    return {};
  }
  std::vector<Ev> events() {
    std::lock_guard<std::mutex> lock(mu_);
    return events_;
  }
  std::vector<std::string> logs() {
    std::lock_guard<std::mutex> lock(mu_);
    return logs_;
  }
  // No event of `gen` follows its on_closed.
  bool closed_last(uint32_t gen) {
    std::lock_guard<std::mutex> lock(mu_);
    bool closed = false;
    for (const auto& e : events_) {
      if (e.gen != gen) continue;
      if (closed) return false;
      if (e.kind == Ev::Closed) closed = true;
    }
    return true;
  }
  bool all_on_other_thread(std::thread::id me) {
    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& e : events_)
      if (e.thread == me) return false;
    return true;
  }

 private:
  static size_t count_locked(const std::vector<Ev>& e, Ev::Kind k, uint32_t gen) {
    size_t n = 0;
    for (const auto& x : e)
      if (x.kind == k && (gen == 0 || x.gen == gen)) ++n;
    return n;
  }
  void push(Ev e) {
    {
      std::lock_guard<std::mutex> lock(mu_);
      events_.push_back(std::move(e));
    }
    cv_.notify_all();
  }
  std::mutex mu_;
  std::condition_variable cv_;
  std::vector<Ev> events_;
  std::vector<std::string> logs_;
};

// Runs argv[0] with stdout and stderr in `log_path`; returns the exit status.
inline int run_program(const std::vector<std::string>& argv, const std::string& log_path) {
  std::vector<char*> args;
  for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
  args.push_back(nullptr);
  const pid_t pid = fork();
  if (pid == 0) {
    const int fd = open(log_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
      dup2(fd, 1);
      dup2(fd, 2);
    }
    execv(args[0], args.data());
    _exit(127);
  }
  if (pid < 0) return -1;
  int st = 0;
  waitpid(pid, &st, 0);
  return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

// The Python server, started on first use with a fresh self-signed certificate
// (CN and SAN DNS:localhost only) in CZ_NET_TEST_DIR.
class PyServer {
 public:
  static PyServer& get() {
    static PyServer s;
    return s;
  }
  bool ok() const { return port != 0; }
  uint16_t port = 0, tls_port = 0, port6 = 0;
  std::string dir = CZ_NET_TEST_DIR, cert, key, error;

 private:
  PyServer() {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    cert = dir + "/cert.pem";
    key = dir + "/key.pem";
    const int rc = run_program({CZ_NET_TEST_OPENSSL, "req", "-x509", "-newkey", "ec", "-pkeyopt",
                                "ec_paramgen_curve:prime256v1", "-nodes", "-days", "2", "-subj", "/CN=localhost",
                                "-addext", "subjectAltName=DNS:localhost", "-keyout", key, "-out", cert},
                               dir + "/openssl.log");
    if (rc != 0) {
      error = "openssl req failed (" + std::to_string(rc) + "), see " + dir + "/openssl.log";
      std::printf("  %s\n", error.c_str());
      cert.clear();
    }
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) return;
    std::vector<std::string> argv = {CZ_NET_TEST_PYTHON, "-u", CZ_NET_TEST_SERVER};
    if (!cert.empty()) argv.insert(argv.end(), {"--cert", cert, "--key", key});
    std::vector<char*> args;
    for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    const std::string log_path = dir + "/server.log";
    pid_ = fork();
    if (pid_ == 0) {
      prctl(PR_SET_PDEATHSIG, SIGKILL);
      dup2(fds[1], 1);
      const int fd = open(log_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
      if (fd >= 0) dup2(fd, 2);
      execv(args[0], args.data());
      _exit(127);
    }
    ::close(fds[1]);
    std::string line;
    const auto t0 = Clock::now();
    while (line.find('\n') == std::string::npos && ms_since(t0) < 20000) {
      pollfd p{fds[0], POLLIN, 0};
      if (poll(&p, 1, 200) <= 0) continue;
      char buf[128];
      const ssize_t n = read(fds[0], buf, sizeof(buf));
      if (n <= 0) break;
      line.append(buf, static_cast<size_t>(n));
    }
    ::close(fds[0]);
    unsigned a = 0, b = 0, c = 0;
    if (std::sscanf(line.c_str(), "READY %u %u %u", &a, &b, &c) == 3) {
      port = static_cast<uint16_t>(a);
      tls_port = static_cast<uint16_t>(b);
      port6 = static_cast<uint16_t>(c);
    } else {
      error = "the test server did not start, see " + log_path;
      std::printf("  %s\n", error.c_str());
    }
  }
  ~PyServer() {
    if (pid_ > 0) {
      kill(pid_, SIGTERM);
      int st;
      waitpid(pid_, &st, 0);
    }
  }
  pid_t pid_ = -1;
};

// A client frame as the raw server reads it.
struct ClientFrame {
  uint8_t b0 = 0;
  bool masked = false;
  std::string payload;  // unmasked
  uint8_t opcode() const { return b0 & 0x0F; }
};

// A frame as a server sends it (unmasked unless `mask` is given).
inline std::string server_frame(uint8_t b0, const std::string& payload, const uint8_t* mask = nullptr) {
  std::string f(1, static_cast<char>(b0));
  const uint8_t mbit = mask ? 0x80 : 0;
  const size_t n = payload.size();
  if (n < 126) {
    f += static_cast<char>(mbit | n);
  } else if (n <= 0xFFFF) {
    f += static_cast<char>(mbit | 126);
    f += static_cast<char>(n >> 8);
    f += static_cast<char>(n & 0xFF);
  } else {
    f += static_cast<char>(mbit | 127);
    for (int i = 7; i >= 0; --i) f += static_cast<char>((static_cast<uint64_t>(n) >> (8 * i)) & 0xFF);
  }
  if (mask) {
    f.append(reinterpret_cast<const char*>(mask), 4);
    for (size_t i = 0; i < n; ++i) f += static_cast<char>(payload[i] ^ mask[i & 3]);
  } else {
    f += payload;
  }
  return f;
}

inline std::string http_101(const std::string& accept, const std::string& extra = "") {
  return "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
         accept + "\r\n" + extra + "\r\n";
}

// A TCP server on 127.0.0.1 that runs a script per accepted connection on its
// own thread. Every wait inside a script ends when the server is destroyed.
class RawServer {
 public:
  struct Conn {
    int fd;
    RawServer* srv;
    std::string request;

    // Waits for readability; false on timeout or shutdown.
    bool readable(int timeout_ms) {
      const auto t0 = Clock::now();
      while (!srv->stopping()) {
        const long left = timeout_ms - ms_since(t0);
        if (left <= 0) return false;
        pollfd p[2] = {{fd, POLLIN, 0}, {srv->stop_fd_, POLLIN, 0}};
        if (poll(p, 2, static_cast<int>(std::min<long>(left, 100))) > 0 && (p[0].revents & (POLLIN | POLLHUP | POLLERR)))
          return true;
      }
      return false;
    }
    bool read_exact(void* buf, size_t n, int timeout_ms = 3000) {
      auto* p = static_cast<uint8_t*>(buf);
      while (n) {
        if (!readable(timeout_ms)) return false;
        const ssize_t r = recv(fd, p, n, 0);
        if (r <= 0) return false;
        p += r;
        n -= static_cast<size_t>(r);
      }
      return true;
    }
    bool read_request(int timeout_ms = 3000) {
      char c;
      while (request.size() < 65536) {
        if (!read_exact(&c, 1, timeout_ms)) return false;
        request += c;
        if (request.size() >= 4 && request.compare(request.size() - 4, 4, "\r\n\r\n") == 0) return true;
      }
      return false;
    }
    std::string header(const std::string& name) const {
      std::string lower_req = request, lower_name = name;
      for (auto& ch : lower_req) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      for (auto& ch : lower_name) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      const size_t at = lower_req.find("\r\n" + lower_name + ":");
      if (at == std::string::npos) return {};
      size_t v = at + 3 + name.size();
      while (v < request.size() && request[v] == ' ') ++v;
      return request.substr(v, request.find("\r\n", v) - v);
    }
    std::string accept() const { return cz::net::detail::accept_key(header("Sec-WebSocket-Key")); }
    bool send_all(const std::string& data) {
      size_t off = 0;
      while (off < data.size()) {
        const ssize_t r = send(fd, data.data() + off, data.size() - off, MSG_NOSIGNAL);
        if (r <= 0) return false;
        off += static_cast<size_t>(r);
      }
      return true;
    }
    bool read_frame(ClientFrame& f, int timeout_ms = 3000) {
      uint8_t h[2];
      if (!read_exact(h, 2, timeout_ms)) return false;
      f.b0 = h[0];
      f.masked = (h[1] & 0x80) != 0;
      uint64_t n = h[1] & 0x7F;
      if (n == 126) {
        uint8_t e[2];
        if (!read_exact(e, 2)) return false;
        n = (uint64_t(e[0]) << 8) | e[1];
      } else if (n == 127) {
        uint8_t e[8];
        if (!read_exact(e, 8)) return false;
        n = 0;
        for (uint8_t b : e) n = (n << 8) | b;
      }
      uint8_t mask[4] = {0, 0, 0, 0};
      if (f.masked && !read_exact(mask, 4)) return false;
      f.payload.assign(static_cast<size_t>(n), '\0');
      if (n && !read_exact(&f.payload[0], static_cast<size_t>(n))) return false;
      for (size_t i = 0; i < f.payload.size(); ++i) f.payload[i] = static_cast<char>(f.payload[i] ^ mask[i & 3]);
      return true;
    }
    // Waits without reading (until shutdown or timeout).
    void idle(int max_ms = 30000) {
      const auto t0 = Clock::now();
      while (!srv->stopping() && ms_since(t0) < max_ms) {
        pollfd p{srv->stop_fd_, POLLIN, 0};
        poll(&p, 1, 100);
      }
    }
    // Reads and drops until the peer closes (or shutdown/timeout).
    void until_eof(int max_ms = 5000) {
      char buf[4096];
      const auto t0 = Clock::now();
      while (ms_since(t0) < max_ms && readable(max_ms)) {
        if (recv(fd, buf, sizeof(buf), 0) <= 0) return;
      }
    }
  };
  using Script = std::function<void(Conn&)>;

  // backlog 0 and accept_conns=false: a listener whose accept queue fills at
  // once, after which the kernel drops further SYNs (a connect that hangs).
  explicit RawServer(Script script, bool accept_conns = true, int backlog = 8, int rcvbuf = 0)
      : script_(std::move(script)) {
    lfd_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (rcvbuf > 0) setsockopt(lfd_, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    bind(lfd_, reinterpret_cast<sockaddr*>(&a), sizeof(a));
    listen(lfd_, backlog);
    socklen_t len = sizeof(a);
    getsockname(lfd_, reinterpret_cast<sockaddr*>(&a), &len);
    port_ = ntohs(a.sin_port);
    stop_fd_ = eventfd(0, EFD_CLOEXEC);
    if (accept_conns) th_ = std::thread([this] { loop(); });
  }
  ~RawServer() {
    stop_ = true;
    const uint64_t one = 1;
    const ssize_t r = write(stop_fd_, &one, sizeof(one));
    (void)r;
    if (th_.joinable()) th_.join();
    ::close(lfd_);
    ::close(stop_fd_);
  }
  uint16_t port() const { return port_; }
  bool stopping() const { return stop_.load(); }
  std::atomic<int> accepted{0};

 private:
  void loop() {
    while (!stopping()) {
      pollfd p[2] = {{lfd_, POLLIN, 0}, {stop_fd_, POLLIN, 0}};
      if (poll(p, 2, 200) <= 0 || !(p[0].revents & POLLIN)) continue;
      const int fd = accept4(lfd_, nullptr, nullptr, SOCK_CLOEXEC);
      if (fd < 0) continue;
      ++accepted;
      Conn c{fd, this, {}};
      script_(c);
      ::close(fd);
    }
  }
  Script script_;
  int lfd_ = -1, stop_fd_ = -1;
  uint16_t port_ = 0;
  std::atomic<bool> stop_{false};
  std::thread th_;
};

// A port on 127.0.0.1 nobody listens on (bound, then released).
inline uint16_t closed_port() {
  const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a));
  socklen_t len = sizeof(a);
  getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len);
  ::close(fd);
  return ntohs(a.sin_port);
}

inline std::string ws_url(uint16_t port, const std::string& path) {
  return "ws://127.0.0.1:" + std::to_string(port) + path;
}

}  // namespace nt
