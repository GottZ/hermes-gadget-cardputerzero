// WebSocket client transport; see ws_transport.hpp.
//
// One I/O thread per transport runs a poll() loop over a wake eventfd, the
// current connection and up to kMaxLingering connections that are finishing a
// close handshake. Sockets are non-blocking; every phase of the opening
// handshake (DNS, TCP, TLS, HTTP upgrade) is a step of a small state machine
// under one deadline (WsOptions::connect_timeout_ms).
//
// DNS: IP literals are converted in place. Host names are resolved by
// getaddrinfo() on a short-lived detached thread that owns only its own job
// (host, port, result, eventfd), so close() and the destructor never wait for a
// slow resolver; at most kMaxResolvers of them run at once.
#include "ws_transport.hpp"

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/eventfd.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <random>
#include <system_error>
#include <thread>

#include "ws_link.hpp"
#include "ws_protocol.hpp"

#if CZ_NET_TLS
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif

namespace cz::net {
namespace {

using Clock = std::chrono::steady_clock;
using hg::LogLevel;
namespace d = detail;

constexpr size_t kReadChunk = 32 * 1024;
constexpr size_t kReadBudget = 256 * 1024;  // per wakeup, so the write side gets its turn
constexpr size_t kWriteBudget = 1024 * 1024;
constexpr size_t kTlsWriteChunk = 16 * 1024;  // one TLS record
constexpr size_t kMaxResponseHeader = 16 * 1024;
constexpr size_t kItemOverhead = 64;  // charged per queued message against max_queue_bytes
constexpr int kCloseLingerMs = 1000;  // as hg::ws::kCloseTimeoutMs
constexpr int kShutdownLingerMs = 250;
constexpr size_t kMaxLingering = 2;
constexpr size_t kMaxAddresses = 8;
constexpr int kMaxResolvers = 4;
// A dead peer on an idle link is noticed after about a minute, in line with the
// protocol heartbeat (3 x 20 s); the app's own heartbeat check usually wins.
constexpr int kKeepIdleS = 30, kKeepIntervalS = 10, kKeepCount = 3;
constexpr long kAgain = -1, kError = -2;

std::atomic<int> g_resolvers{0};

struct Address {
  sockaddr_storage ss{};
  socklen_t len = 0;
};

std::string errno_text(int e) { return std::strerror(e); }

std::string addr_text(const Address& a) {
  char buf[INET6_ADDRSTRLEN] = "?";
  if (a.ss.ss_family == AF_INET6) {
    const auto* s6 = reinterpret_cast<const sockaddr_in6*>(&a.ss);
    inet_ntop(AF_INET6, &s6->sin6_addr, buf, sizeof(buf));
    return std::string("[") + buf + "]:" + std::to_string(ntohs(s6->sin6_port));
  }
  const auto* s4 = reinterpret_cast<const sockaddr_in*>(&a.ss);
  inet_ntop(AF_INET, &s4->sin_addr, buf, sizeof(buf));
  return std::string(buf) + ":" + std::to_string(ntohs(s4->sin_port));
}

void resolve(const std::string& host, uint16_t port, int flags, int& err, std::vector<Address>& out) {
  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_protocol = IPPROTO_TCP;
  hints.ai_flags = flags | AI_NUMERICSERV;
  char service[8];
  std::snprintf(service, sizeof(service), "%u", static_cast<unsigned>(port));
  addrinfo* res = nullptr;
  err = getaddrinfo(host.c_str(), service, &hints, &res);
  if (err != 0) return;
  for (addrinfo* p = res; p && out.size() < kMaxAddresses; p = p->ai_next) {
    if ((p->ai_family != AF_INET && p->ai_family != AF_INET6) || p->ai_addrlen > sizeof(sockaddr_storage)) continue;
    Address a;
    std::memcpy(&a.ss, p->ai_addr, p->ai_addrlen);
    a.len = p->ai_addrlen;
    out.push_back(a);
  }
  freeaddrinfo(res);
  if (out.empty()) err = EAI_NONAME;
}

// A getaddrinfo() call on its own thread. Shared by that thread and the
// connection; whoever lets go last closes the eventfd.
struct ResolveJob {
  ~ResolveJob() {
    if (efd >= 0) ::close(efd);
  }
  int efd = -1;
  std::mutex mu;
  bool done = false;
  int error = 0;
  std::vector<Address> addrs;
};

// Masks and handshake nonces: getrandom() through a small pool.
class Random {
 public:
  void fill(uint8_t* out, size_t n) {
    std::lock_guard<std::mutex> lock(mu_);
    while (n) {
      if (pos_ == sizeof(pool_)) refill();
      const size_t k = std::min(n, sizeof(pool_) - pos_);
      std::memcpy(out, pool_ + pos_, k);
      std::memset(pool_ + pos_, 0, k);
      pos_ += k;
      out += k;
      n -= k;
    }
  }

 private:
  void refill() {
    size_t got = 0;
    while (got < sizeof(pool_)) {
      const ssize_t r = getrandom(pool_ + got, sizeof(pool_) - got, 0);
      if (r > 0) {
        got += static_cast<size_t>(r);
      } else if (r < 0 && errno == EINTR) {
        continue;
      } else {
        // No getrandom (very old kernel): the C++ library's entropy source.
        std::random_device rd;
        for (; got < sizeof(pool_); ++got) pool_[got] = static_cast<uint8_t>(rd());
      }
    }
    pos_ = 0;
  }
  std::mutex mu_;
  uint8_t pool_[256] = {};
  size_t pos_ = sizeof(pool_);
};

int ms_until(Clock::time_point now, Clock::time_point t) {
  if (t <= now) return 0;
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t - now).count() + 1;  // round up
  return ms > INT_MAX ? INT_MAX : static_cast<int>(ms);
}

long ms_since(Clock::time_point t) {
  return static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count());
}

enum class Phase : uint8_t { Resolving, Connecting, Tls, Request, Response, Open, Closing, Dead };

const char* phase_doing(Phase p) {
  switch (p) {
    case Phase::Resolving:
      return "resolving";
    case Phase::Connecting:
      return "connecting to";
    case Phase::Tls:
      return "in the TLS handshake with";
    default:
      return "waiting for the HTTP upgrade from";
  }
}

void tune_socket(int fd) {
  int one = 1;
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
  int idle = kKeepIdleS, interval = kKeepIntervalS, count = kKeepCount;
  setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
  setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval));
  setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count));
}

#if CZ_NET_TLS
// Drains OpenSSL's (thread-local) error queue; returns the first, most specific entry.
std::string tls_errors() {
  std::string first;
  char buf[256];
  unsigned long e;
  while ((e = ERR_get_error()) != 0) {
    if (first.empty()) {
      ERR_error_string_n(e, buf, sizeof(buf));
      first = buf;
    }
  }
  return first.empty() ? std::string("unknown TLS error") : first;
}
#endif

struct Conn {
  Conn(uint32_t g, size_t max_message) : gen(g), reader(max_message) {}
  ~Conn() { release(false); }
  Conn(const Conn&) = delete;
  Conn& operator=(const Conn&) = delete;

  // Closes the socket. `graceful`: the close handshake finished, so TLS may say
  // close_notify (one non-blocking attempt).
  void release(bool graceful) {
#if CZ_NET_TLS
    if (ssl) {
      if (graceful && tls_clean && SSL_is_init_finished(ssl)) {
        ERR_clear_error();
        SSL_shutdown(ssl);
        ERR_clear_error();
      }
      SSL_free(ssl);
      ssl = nullptr;
    }
#else
    (void)graceful;
#endif
    if (fd >= 0) {
      ::close(fd);
      fd = -1;
    }
    job.reset();
  }

  uint32_t gen;
  Phase phase = Phase::Resolving;
  d::WsUrl url;
  std::string subprotocol;
  Clock::time_point started{}, deadline{}, attempt_deadline{};
  std::shared_ptr<ResolveJob> job;
  std::vector<Address> addrs;
  size_t next_addr = 0;
  std::string last_error, peer;
  int fd = -1;
#if CZ_NET_TLS
  SSL* ssl = nullptr;
#endif
  bool tls_clean = true;    // false after a fatal TLS or socket error
  short again_events = 0;   // what the last kAgain from io_read/io_write waits for
  short io_want = 0;        // handshake phases: the events the current step waits for
  short read_wait = POLLIN, write_wait = 0;
  bool read_more = false;   // stopped reading with data possibly left (budget, TLS buffer)
  std::string request;
  size_t request_off = 0;
  std::string response;
  size_t response_scan = 0;
  std::string expected_accept;
  d::FrameReader reader;
  std::vector<uint8_t> rbuf;
  std::vector<uint8_t> out;  // the frame being written
  size_t out_off = 0;
  bool out_is_data = false;
  std::vector<uint8_t> pong, close_frame;  // control frames waiting for the current frame to finish
  bool pong_pending = false, close_pending = false;
  bool reported = false;  // on_closed delivered
};

struct OutItem {
  uint32_t gen;
  std::vector<uint8_t> frame;  // complete masked frame
  size_t charge;
};

struct Command {
  enum Kind { Connect, Close, Shutdown } kind;
  uint32_t gen = 0;
  std::string url, subprotocol;
};

}  // namespace

struct WsTransport::Impl {
  Impl(WsCallbacks c, WsOptions o) : cb(std::move(c)), opt(std::move(o)) {
    if (opt.connect_timeout_ms <= 0) opt.connect_timeout_ms = 10000;
    binary_limit = opt.max_queue_bytes - opt.max_queue_bytes / 8;
    wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (wake_fd < 0) throw std::system_error(errno, std::generic_category(), "eventfd");
    // The I/O thread (and the resolver threads it starts) take no signals: they
    // go to the app's threads, and a write to a dead TLS socket raises no SIGPIPE.
    sigset_t all, old;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &old);
    try {
      io = std::thread([this] { run(); });
    } catch (...) {
      pthread_sigmask(SIG_SETMASK, &old, nullptr);
      ::close(wake_fd);
      throw;
    }
    pthread_sigmask(SIG_SETMASK, &old, nullptr);
  }

  ~Impl() {
    push(Command{Command::Shutdown, 0, {}, {}});
    if (io.joinable()) io.join();
#if CZ_NET_TLS
    if (ssl_ctx) SSL_CTX_free(ssl_ctx);
#endif
    ::close(wake_fd);
  }

  // ---- caller side ---------------------------------------------------------

  void wake() {
    const uint64_t one = 1;
    const ssize_t r = ::write(wake_fd, &one, sizeof(one));
    (void)r;
  }

  void push(Command cmd) {
    {
      std::lock_guard<std::mutex> lock(cmd_mu);
      cmds.push_back(std::move(cmd));
    }
    wake();
  }

  uint32_t leave() {
    gens.leave();
    if (gens.current() == 0) gens.leave();  // 0 means "none"
    return gens.current();
  }

  void connect(const std::string& url, const std::string& subprotocol) {
    const uint32_t g = leave();
    push(Command{Command::Connect, g, url, subprotocol});
  }

  void close() {
    leave();
    push(Command{Command::Close, 0, {}, {}});
  }

  bool send(uint8_t opcode, const uint8_t* data, size_t len) {
    const uint32_t g = gens.current();
    if (g == 0 || open_gen_a.load(std::memory_order_acquire) != g) return false;
    const size_t limit = opcode == d::kOpBinary ? binary_limit : opt.max_queue_bytes;
    if (len > limit) {
      ++refused;
      return false;
    }
    const size_t charge = d::client_frame_size(len) + kItemOverhead;
    if (charge > limit || queued_a.load(std::memory_order_relaxed) + charge > limit) {
      ++refused;
      return false;
    }
    uint8_t mask[4];
    rng.fill(mask, sizeof(mask));
    OutItem item{g, {}, charge};
    d::encode_client_frame(opcode, data, len, mask, item.frame);
    bool was_empty;
    {
      std::lock_guard<std::mutex> lock(q_mu);
      if (open_gen != g || !gens.is_current(g)) return false;
      if (queued + charge > limit) {
        ++refused;
        return false;
      }
      was_empty = queue.empty();
      queue.push_back(std::move(item));
      queued += charge;
      queued_a.store(queued, std::memory_order_relaxed);
      if (queued > queue_peak.load(std::memory_order_relaxed)) queue_peak.store(queued, std::memory_order_relaxed);
    }
    // A non-empty queue means the I/O thread is still writing or waits for POLLOUT.
    if (was_empty) wake();
    return true;
  }

  // ---- I/O thread: queue and callbacks --------------------------------------

  void log(LogLevel level, std::string msg) {
    if (cb.log && !silent) cb.log(level, std::move(msg));
  }

  void set_open(uint32_t g) {
    std::lock_guard<std::mutex> lock(q_mu);
    open_gen = g;
    open_gen_a.store(g, std::memory_order_release);
  }

  // The queue only ever holds the open connection's messages (or stale ones):
  // when a connection ends, all of it goes.
  void set_closed(uint32_t g) {
    std::deque<OutItem> drop;
    std::lock_guard<std::mutex> lock(q_mu);
    if (open_gen != g && open_gen != 0) return;
    open_gen = 0;
    open_gen_a.store(0, std::memory_order_release);
    drop.swap(queue);
    queued = 0;
    queued_a.store(0, std::memory_order_relaxed);
  }

  bool pop_item(Conn& c) {
    std::lock_guard<std::mutex> lock(q_mu);
    while (!queue.empty()) {
      OutItem it = std::move(queue.front());
      queue.pop_front();
      queued -= it.charge;
      queued_a.store(queued, std::memory_order_relaxed);
      if (it.gen != c.gen) continue;
      c.out = std::move(it.frame);
      return true;
    }
    return false;
  }

  void deliver_closed(uint32_t g, const std::string& reason) {
    set_closed(g);
    if (gens.is_current(g)) gens.lost(g);
    log(LogLevel::Debug, "ws: connection " + std::to_string(g) + " closed: " + reason);
    if (cb.on_closed && !silent) cb.on_closed(g, reason);
  }

  void report(Conn& c, const std::string& reason) {
    if (c.reported) return;
    c.reported = true;
    deliver_closed(c.gen, reason);
  }

  void kill(Conn& c, bool graceful) {
    c.release(graceful);
    c.phase = Phase::Dead;
    c.out = {};
    c.rbuf = {};
    c.pong = {};
    c.close_frame = {};
  }

  // Ends a connection with `reason`. An open one sends a close frame with `code`
  // first (best effort, bounded by the linger time); any other just goes.
  void fail(Conn& c, const std::string& reason, uint16_t code = 0) {
    report(c, reason);
    if (c.phase == Phase::Open && code) {
      queue_close(c, code);
      enter_closing(c);
    } else {
      kill(c, false);
    }
  }

  void queue_close(Conn& c, uint16_t code) {  // code 0: a close frame without a status
    const uint8_t payload[2] = {static_cast<uint8_t>(code >> 8), static_cast<uint8_t>(code)};
    uint8_t mask[4];
    rng.fill(mask, sizeof(mask));
    d::encode_client_frame(d::kOpClose, payload, code ? 2 : 0, mask, c.close_frame);
    c.close_pending = true;
    c.pong_pending = false;
    c.pong = {};
  }

  void enter_closing(Conn& c) {
    c.phase = Phase::Closing;
    c.deadline = Clock::now() + std::chrono::milliseconds(stopping ? kShutdownLingerMs : kCloseLingerMs);
    if (stopping && c.deadline > stop_deadline) c.deadline = stop_deadline;
  }

  void queue_pong(Conn& c) {
    if (c.close_pending) return;
    uint8_t mask[4];
    rng.fill(mask, sizeof(mask));
    // Only the latest ping needs an answer (RFC 6455 5.5.3): replace an unsent pong.
    d::encode_client_frame(d::kOpPong, c.reader.control(), c.reader.control_size(), mask, c.pong);
    c.pong_pending = true;
  }

  // ---- I/O thread: socket primitives ----------------------------------------

  long io_read(Conn& c, void* buf, size_t n, std::string& err) {
#if CZ_NET_TLS
    if (c.ssl) {
      ERR_clear_error();
      errno = 0;
      const int r = SSL_read(c.ssl, buf, static_cast<int>(std::min<size_t>(n, INT_MAX)));
      if (r > 0) return r;
      switch (SSL_get_error(c.ssl, r)) {
        case SSL_ERROR_WANT_READ:
          c.again_events = POLLIN;
          return kAgain;
        case SSL_ERROR_WANT_WRITE:
          c.again_events = POLLOUT;
          return kAgain;
        case SSL_ERROR_ZERO_RETURN:
          return 0;
        case SSL_ERROR_SYSCALL:
          c.tls_clean = false;
          if (errno == 0) return 0;
          err = errno_text(errno);
          return kError;
        default:
          c.tls_clean = false;
          err = "TLS: " + tls_errors();
          return kError;
      }
    }
#endif
    for (;;) {
      const ssize_t r = ::recv(c.fd, buf, n, 0);
      if (r >= 0) return r;
      if (errno == EINTR) continue;
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        c.again_events = POLLIN;
        return kAgain;
      }
      c.tls_clean = false;
      err = errno_text(errno);
      return kError;
    }
  }

  long io_write(Conn& c, const void* buf, size_t n, std::string& err) {
#if CZ_NET_TLS
    if (c.ssl) {
      ERR_clear_error();
      errno = 0;
      const int r = SSL_write(c.ssl, buf, static_cast<int>(std::min(n, kTlsWriteChunk)));
      if (r > 0) return r;
      switch (SSL_get_error(c.ssl, r)) {
        case SSL_ERROR_WANT_READ:
          c.again_events = POLLIN;
          return kAgain;
        case SSL_ERROR_WANT_WRITE:
          c.again_events = POLLOUT;
          return kAgain;
        case SSL_ERROR_SYSCALL:
          c.tls_clean = false;
          err = errno ? errno_text(errno) : std::string("connection closed");
          return kError;
        default:
          c.tls_clean = false;
          err = "TLS: " + tls_errors();
          return kError;
      }
    }
#endif
    for (;;) {
      const ssize_t r = ::send(c.fd, buf, n, MSG_NOSIGNAL);
      if (r > 0) return r;
      if (r < 0 && errno == EINTR) continue;
      if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        c.again_events = POLLOUT;
        return kAgain;
      }
      c.tls_clean = false;
      err = r < 0 ? errno_text(errno) : std::string("nothing written");
      return kError;
    }
  }

  // ---- I/O thread: opening handshake ----------------------------------------

  void start(Command& cmd) {
    const auto now = Clock::now();
    cur = std::make_unique<Conn>(cmd.gen, opt.max_message_bytes);
    Conn& c = *cur;
    c.started = now;
    c.deadline = now + std::chrono::milliseconds(opt.connect_timeout_ms);
    c.subprotocol = std::move(cmd.subprotocol);
    std::string err;
    if (!d::parse_url(cmd.url, c.url, err)) return fail(c, "invalid URL: " + err);
    if (!d::valid_subprotocol_list(c.subprotocol)) return fail(c, "invalid subprotocol");
    if (!d::valid_header_value(opt.user_agent)) return fail(c, "invalid user agent");
    if (c.url.tls) {
#if CZ_NET_TLS
      if (!ensure_tls(err)) return fail(c, "TLS setup failed: " + err);
#else
      return fail(c, "wss:// is not available: this build has no TLS (CZ_WITH_TLS=OFF)");
#endif
    }
    log(LogLevel::Info, "ws: connecting to " + c.url.endpoint() + (c.url.tls ? " (TLS)" : ""));
    start_resolve(c);
  }

  void start_resolve(Conn& c) {
    int err = 0;
    std::vector<Address> addrs;
    resolve(c.url.host, c.url.port, AI_NUMERICHOST, err, addrs);
    if (err == 0) {
      c.addrs = std::move(addrs);
      return start_connect(c);
    }
    if (c.url.host_is_ip) return fail(c, std::string("invalid address: ") + gai_strerror(err));
    if (g_resolvers.load() >= kMaxResolvers)
      return fail(c, "DNS lookup of " + c.url.host + " not started: earlier lookups are still running");
    auto job = std::make_shared<ResolveJob>();
    job->efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (job->efd < 0) return fail(c, "DNS lookup not started: " + errno_text(errno));
    ++g_resolvers;
    try {
      std::thread([job, host = c.url.host, port = c.url.port] {
        int e = 0;
        std::vector<Address> found;
        resolve(host, port, 0, e, found);
        {
          std::lock_guard<std::mutex> lock(job->mu);
          job->error = e;
          job->addrs = std::move(found);
          job->done = true;
        }
        --g_resolvers;
        const uint64_t one = 1;
        const ssize_t r = ::write(job->efd, &one, sizeof(one));
        (void)r;
      }).detach();
    } catch (const std::system_error&) {
      --g_resolvers;
      return fail(c, "DNS lookup not started: no thread");
    }
    c.job = std::move(job);
    c.phase = Phase::Resolving;
  }

  void resolving_step(Conn& c) {
    uint64_t v;
    const ssize_t r = ::read(c.job->efd, &v, sizeof(v));
    (void)r;
    int err;
    std::vector<Address> addrs;
    {
      std::lock_guard<std::mutex> lock(c.job->mu);
      if (!c.job->done) return;
      err = c.job->error;
      addrs = std::move(c.job->addrs);
    }
    c.job.reset();
    if (err) return fail(c, "DNS lookup of " + c.url.host + " failed: " + gai_strerror(err));
    c.addrs = std::move(addrs);
    start_connect(c);
  }

  // Tries the remaining addresses in order. Each attempt gets an equal share of
  // the time left, so one black-holed address doesn't use up the whole budget.
  void start_connect(Conn& c) {
    while (c.next_addr < c.addrs.size()) {
      const Address& a = c.addrs[c.next_addr++];
      c.peer = addr_text(a);
      const int fd = ::socket(a.ss.ss_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP);
      if (fd < 0) {
        c.last_error = c.peer + ": " + errno_text(errno);
        continue;
      }
      tune_socket(fd);
      if (::connect(fd, reinterpret_cast<const sockaddr*>(&a.ss), a.len) == 0) {
        c.fd = fd;
        return tcp_connected(c);
      }
      if (errno == EINPROGRESS) {
        c.fd = fd;
        c.phase = Phase::Connecting;
        const auto now = Clock::now();
        const size_t left = c.addrs.size() - c.next_addr + 1;
        c.attempt_deadline = left > 1 ? now + (c.deadline - now) / static_cast<int>(left) : c.deadline;
        return;
      }
      c.last_error = c.peer + ": " + errno_text(errno);
      ::close(fd);
    }
    fail(c, "connect failed: " + (c.last_error.empty() ? std::string("no usable address") : c.last_error));
  }

  void connecting_step(Conn& c) {
    int err = 0;
    socklen_t len = sizeof(err);
    if (getsockopt(c.fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0) err = errno;
    if (err == 0) return tcp_connected(c);
    c.last_error = c.peer + ": " + errno_text(err);
    ::close(c.fd);
    c.fd = -1;
    start_connect(c);
  }

  void tcp_connected(Conn& c) {
    log(LogLevel::Debug, "ws: TCP connected to " + c.peer + " after " + std::to_string(ms_since(c.started)) + " ms");
    c.addrs = {};
#if CZ_NET_TLS
    if (c.url.tls) {
      std::string err;
      if (!tls_begin(c, err)) return fail(c, "TLS setup failed: " + err);
      c.phase = Phase::Tls;
      return tls_step(c);
    }
#endif
    begin_request(c);
  }

#if CZ_NET_TLS
  bool ensure_tls(std::string& err) {
    if (ssl_ctx) return true;
    ERR_clear_error();
    SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) {
      err = tls_errors();
      return false;
    }
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    SSL_CTX_set_mode(ctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER | SSL_MODE_RELEASE_BUFFERS);
    long options = SSL_OP_NO_RENEGOTIATION;
#ifdef SSL_OP_IGNORE_UNEXPECTED_EOF
    options |= SSL_OP_IGNORE_UNEXPECTED_EOF;  // a missing close_notify ends the stream; the WebSocket close says the rest
#endif
    SSL_CTX_set_options(ctx, options);
    if (opt.tls_verify) {
      SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
      if (!opt.ca_file.empty()) {
        if (SSL_CTX_load_verify_locations(ctx, opt.ca_file.c_str(), nullptr) != 1) {
          err = "cannot load the CA file " + opt.ca_file + ": " + tls_errors();
          SSL_CTX_free(ctx);
          return false;
        }
      } else if (SSL_CTX_set_default_verify_paths(ctx) != 1) {
        err = "cannot load the system trust store: " + tls_errors();
        SSL_CTX_free(ctx);
        return false;
      }
    } else {
      SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);
      log(LogLevel::Warn, "ws: TLS certificate verification is OFF (tls_verify=false)");
    }
    ssl_ctx = ctx;
    return true;
  }

  bool tls_begin(Conn& c, std::string& err) {
    ERR_clear_error();
    c.ssl = SSL_new(ssl_ctx);
    if (!c.ssl || SSL_set_fd(c.ssl, c.fd) != 1) {
      err = tls_errors();
      return false;
    }
    const std::string host = c.url.host.substr(0, c.url.host.find('%'));  // no zone in certificates
    // SNI carries names only, never an address literal (RFC 6066 section 3).
    if (!c.url.host_is_ip && SSL_set_tlsext_host_name(c.ssl, host.c_str()) != 1) {
      err = tls_errors();
      return false;
    }
    if (opt.tls_verify) {
      bool ok;
      if (c.url.host_is_ip) {
        ok = X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(c.ssl), host.c_str()) == 1;
      } else {
        SSL_set_hostflags(c.ssl, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
        ok = SSL_set1_host(c.ssl, host.c_str()) == 1;
      }
      if (!ok) {
        err = "cannot set the expected host: " + tls_errors();
        return false;
      }
    }
    SSL_set_connect_state(c.ssl);
    return true;
  }

  void tls_step(Conn& c) {
    ERR_clear_error();
    errno = 0;
    const int r = SSL_do_handshake(c.ssl);
    if (r == 1) {
      log(LogLevel::Debug, std::string("ws: ") + SSL_get_version(c.ssl) + " " + SSL_get_cipher_name(c.ssl) + " with " +
                               c.url.endpoint());
      return begin_request(c);
    }
    const int e = SSL_get_error(c.ssl, r);
    if (e == SSL_ERROR_WANT_READ) {
      c.io_want = POLLIN;
      return;
    }
    if (e == SSL_ERROR_WANT_WRITE) {
      c.io_want = POLLOUT;
      return;
    }
    c.tls_clean = false;
    std::string why;
    const long v = SSL_get_verify_result(c.ssl);
    if (v != X509_V_OK)
      why = std::string("certificate verify failed: ") + X509_verify_cert_error_string(v);
    else if (e == SSL_ERROR_SYSCALL)
      why = errno ? errno_text(errno) : std::string("connection closed during the handshake");
    else
      why = tls_errors();
    ERR_clear_error();
    fail(c, "TLS handshake with " + c.url.endpoint() + " failed: " + why);
  }
#endif

  void begin_request(Conn& c) {
    uint8_t nonce[16];
    rng.fill(nonce, sizeof(nonce));
    const std::string key = d::base64(nonce, sizeof(nonce));
    c.expected_accept = d::accept_key(key);
    std::string& r = c.request;
    r = "GET " + c.url.target + " HTTP/1.1\r\nHost: " + c.url.host_header +
        "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + key +
        "\r\nSec-WebSocket-Version: 13\r\n";
    if (!c.subprotocol.empty()) r += "Sec-WebSocket-Protocol: " + c.subprotocol + "\r\n";
    if (!opt.user_agent.empty()) r += "User-Agent: " + opt.user_agent + "\r\n";
    r += "\r\n";
    c.request_off = 0;
    c.phase = Phase::Request;
    request_step(c);
  }

  void request_step(Conn& c) {
    while (c.request_off < c.request.size()) {
      std::string err;
      const long n = io_write(c, c.request.data() + c.request_off, c.request.size() - c.request_off, err);
      if (n > 0) {
        c.request_off += static_cast<size_t>(n);
        continue;
      }
      if (n == kAgain) {
        c.io_want = c.again_events;
        return;
      }
      return fail(c, "connection lost during the HTTP upgrade: " + err);
    }
    c.request = std::string();  // it holds the path and query
    c.phase = Phase::Response;
    c.io_want = POLLIN;
    response_step(c);
  }

  void response_step(Conn& c) {
    char buf[4096];
    for (;;) {
      if (c.response.size() >= kMaxResponseHeader)
        return fail(c, "handshake failed: HTTP response headers longer than " + std::to_string(kMaxResponseHeader) +
                           " bytes");
      std::string err;
      const long n = io_read(c, buf, std::min(sizeof(buf), kMaxResponseHeader - c.response.size()), err);
      if (n > 0) {
        c.response.append(buf, static_cast<size_t>(n));
        const size_t end = d::find_header_end(c.response, c.response_scan);
        if (end) return finish_handshake(c, end);
        c.response_scan = c.response.size() > 3 ? c.response.size() - 3 : 0;
        continue;
      }
      if (n == kAgain) {
        c.io_want = c.again_events;
        return;
      }
      if (n == 0) return fail(c, "handshake failed: connection closed before the HTTP response ended");
      return fail(c, "handshake failed: " + err);
    }
  }

  void finish_handshake(Conn& c, size_t end) {
    d::HttpResponse resp;
    std::string err;
    if (!d::parse_response(std::string_view(c.response).substr(0, end), resp, err))
      return fail(c, "handshake failed: " + err);
    const std::string why = d::check_upgrade(resp, c.expected_accept, c.subprotocol);
    if (!why.empty()) return fail(c, why);
    std::string early = c.response.substr(end);  // frames the server sent right behind the 101
    c.response = std::string();
    c.phase = Phase::Open;
    c.rbuf.resize(kReadChunk);
    c.read_wait = POLLIN;
    c.write_wait = 0;
    c.read_more = true;  // TLS may hold decrypted bytes that poll() can't see
    set_open(c.gen);
    log(LogLevel::Info, "ws: open to " + c.url.endpoint() + " (" + c.peer + ") after " +
                            std::to_string(ms_since(c.started)) + " ms");
    if (cb.on_open && !silent) cb.on_open(c.gen);
    if (!early.empty()) {
      bytes_in += early.size();
      process_bytes(c, reinterpret_cast<const uint8_t*>(early.data()), early.size());
    }
  }

  // ---- I/O thread: open connection ------------------------------------------

  void read_frames(Conn& c) {
    c.read_more = false;
    size_t budget = kReadBudget;
    while (c.phase == Phase::Open) {
      if (budget == 0) {
        c.read_more = true;
        return;
      }
      std::string err;
      const long n = io_read(c, c.rbuf.data(), std::min(c.rbuf.size(), budget), err);
      if (n > 0) {
        budget -= static_cast<size_t>(n);
        bytes_in += static_cast<uint64_t>(n);
        process_bytes(c, c.rbuf.data(), static_cast<size_t>(n));
        continue;
      }
      if (n == kAgain) {
        c.read_wait = c.again_events;
        return;
      }
      if (n == 0) return fail(c, "connection lost: closed without a close frame");
      return fail(c, "connection lost: " + err);
    }
  }

  void process_bytes(Conn& c, const uint8_t* data, size_t len) {
    using Ev = d::FrameReader::Event;
    while (len > 0 && c.phase == Phase::Open) {
      Ev ev;
      const size_t used = c.reader.consume(data, len, ev);
      data += used;
      len -= used;
      switch (ev) {
        case Ev::None:
        case Ev::Pong:
          break;
        case Ev::Text: {
          ++messages_in;
          std::string text = c.reader.take_text();
          if (cb.on_text && !silent) cb.on_text(c.gen, std::move(text));
          break;
        }
        case Ev::Binary: {
          ++messages_in;
          std::vector<uint8_t> bin = c.reader.take_binary();
          if (cb.on_binary && !silent) cb.on_binary(c.gen, std::move(bin));
          break;
        }
        case Ev::Ping:
          queue_pong(c);
          break;
        case Ev::Close:
          return server_close(c);
        case Ev::Error:
          return fail(c, c.reader.error() + " (sent close " + std::to_string(c.reader.error_code()) + ")",
                      c.reader.error_code());
      }
    }
  }

  void server_close(Conn& c) {
    uint16_t code = 0;
    std::string text;
    if (!d::parse_close_payload(c.reader.control(), c.reader.control_size(), code, text))
      return fail(c, "protocol error: close frame with a 1-byte payload (sent close 1002)", 1002);
    std::string reason = "closed by server";
    if (code) {
      reason += " (code " + std::to_string(code);
      const std::string t = d::printable(text, 123);
      if (!t.empty()) reason += " \"" + t + "\"";
      reason += ")";
    } else {
      reason += " (no status code)";
    }
    report(c, reason);
    queue_close(c, code == 0 ? 0 : d::close_code_valid(code) ? code : 1002);
    enter_closing(c);
  }

  // Writes queued frames until the socket is full, the budget is spent or
  // nothing is left. Control frames go between data frames, never inside one.
  void flush(Conn& c) {
    size_t budget = kWriteBudget;
    for (;;) {
      if (c.out_off >= c.out.size()) {
        if (c.out_is_data && !c.out.empty()) ++messages_out;
        c.out_is_data = false;
        c.out_off = 0;
        if (c.pong_pending) {
          c.out = std::move(c.pong);
          c.pong = {};
          c.pong_pending = false;
        } else if (c.close_pending) {
          c.out = std::move(c.close_frame);
          c.close_frame = {};
          c.close_pending = false;
        } else if (c.phase == Phase::Open && pop_item(c)) {
          c.out_is_data = true;
        } else {
          c.out = {};
          c.write_wait = 0;
          return;
        }
      }
      if (budget == 0) {
        c.write_wait = POLLOUT;
        return;
      }
      std::string err;
      const long n = io_write(c, c.out.data() + c.out_off, std::min(c.out.size() - c.out_off, budget), err);
      if (n > 0) {
        c.out_off += static_cast<size_t>(n);
        budget -= std::min(budget, static_cast<size_t>(n));
        bytes_out += static_cast<uint64_t>(n);
        continue;
      }
      if (n == kAgain) {
        c.write_wait = c.again_events;
        return;
      }
      if (c.phase == Phase::Open)
        fail(c, "connection lost: " + err);
      else
        kill(c, false);
      return;
    }
  }

  // Closing: everything that arrives is dropped until the server ends the TCP
  // connection (or the linger time runs out).
  void drain(Conn& c) {
    c.read_more = false;
    size_t budget = kReadBudget;
    while (budget) {
      std::string err;
      const long n = io_read(c, c.rbuf.data(), std::min(c.rbuf.size(), budget), err);
      if (n > 0) {
        budget -= static_cast<size_t>(n);
        continue;
      }
      if (n == kAgain) {
        c.read_wait = c.again_events;
        return;
      }
      return kill(c, n == 0);
    }
    c.read_more = true;
  }

  void step(Conn& c, short rev) {
    switch (c.phase) {
      case Phase::Resolving:
        if (rev) resolving_step(c);
        break;
      case Phase::Connecting:
        if (rev) connecting_step(c);
        break;
      case Phase::Tls:
#if CZ_NET_TLS
        if (rev) tls_step(c);
#endif
        break;
      case Phase::Request:
        if (rev) request_step(c);
        break;
      case Phase::Response:
        if (rev) response_step(c);
        break;
      case Phase::Open:
        if (c.read_more || (rev & (c.read_wait | POLLHUP | POLLERR))) read_frames(c);
        if (c.phase == Phase::Open || c.phase == Phase::Closing) flush(c);
        break;
      case Phase::Closing:
        if (c.read_more || (rev & (c.read_wait | POLLHUP | POLLERR))) drain(c);
        if (c.phase == Phase::Closing) flush(c);
        break;
      case Phase::Dead:
        break;
    }
  }

  // ---- I/O thread: loop -----------------------------------------------------

  void reap() {
    if (cur) {
      if (cur->phase == Phase::Closing) {
        lingering.push_back(std::move(cur));
        if (lingering.size() > kMaxLingering) {
          kill(*lingering.front(), false);
          lingering.erase(lingering.begin());
        }
      } else if (cur->phase == Phase::Dead) {
        cur.reset();
      }
    }
    lingering.erase(std::remove_if(lingering.begin(), lingering.end(),
                                   [](const std::unique_ptr<Conn>& c) { return c->phase == Phase::Dead; }),
                    lingering.end());
  }

  void begin_shutdown() {
    if (stopping) return;
    stopping = true;
    silent = true;
    stop_deadline = Clock::now() + std::chrono::milliseconds(kShutdownLingerMs);
    if (cur) {
      fail(*cur, "transport destroyed", 1001);
      reap();
    }
    for (auto& l : lingering)
      if (l->deadline > stop_deadline) l->deadline = stop_deadline;
  }

  void handle_commands() {
    std::deque<Command> batch;
    {
      std::lock_guard<std::mutex> lock(cmd_mu);
      batch.swap(cmds);
    }
    for (size_t i = 0; i < batch.size(); ++i) {
      Command& cmd = batch[i];
      switch (cmd.kind) {
        case Command::Shutdown:
          begin_shutdown();
          break;
        case Command::Close:
          if (cur) {
            fail(*cur, "closed by client", 1000);
            reap();
          }
          break;
        case Command::Connect:
          if (cur) {
            fail(*cur, "superseded by a new connect()", 1000);
            reap();
          }
          if (stopping) break;
          if (i + 1 < batch.size()) {  // already left again: never started
            deliver_closed(cmd.gen, batch[i + 1].kind == Command::Connect ? "superseded by a new connect()"
                                                                           : "closed by client");
            break;
          }
          start(cmd);
          break;
      }
    }
  }

  void check_deadlines(Clock::time_point now) {
    if (cur && cur->phase < Phase::Open) {
      Conn& c = *cur;
      if (now >= c.deadline) {
        fail(c, "timeout after " + std::to_string(opt.connect_timeout_ms) + " ms " + phase_doing(c.phase) + " " +
                    c.url.endpoint());
      } else if (c.phase == Phase::Connecting && now >= c.attempt_deadline) {
        c.last_error = c.peer + ": no answer";
        ::close(c.fd);
        c.fd = -1;
        start_connect(c);
      }
    }
    for (auto& l : lingering) {
      if (l->phase != Phase::Dead && now >= l->deadline) {
        log(LogLevel::Debug, "ws: connection " + std::to_string(l->gen) + ": close handshake unfinished, dropped");
        kill(*l, false);
      }
    }
  }

  void run() {
    std::vector<pollfd> pfds;
    std::vector<Conn*> owner;
    for (;;) {
      handle_commands();
      reap();
      Clock::time_point now = Clock::now();
      if (stopping && ((!cur && lingering.empty()) || now >= stop_deadline)) break;
      check_deadlines(now);
      reap();

      pfds.clear();
      owner.clear();
      pfds.push_back({wake_fd, POLLIN, 0});
      owner.push_back(nullptr);
      int timeout = -1;
      auto until = [&](Clock::time_point t) {
        const int ms = ms_until(now, t);
        if (timeout < 0 || ms < timeout) timeout = ms;
      };
      auto add = [&](Conn& c) {
        int fd = c.fd;
        short events = 0;
        switch (c.phase) {
          case Phase::Resolving:
            fd = c.job ? c.job->efd : -1;
            events = POLLIN;
            until(c.deadline);
            break;
          case Phase::Connecting:
            events = POLLOUT;
            until(c.attempt_deadline);
            break;
          case Phase::Tls:
          case Phase::Request:
          case Phase::Response:
            events = c.io_want;
            until(c.deadline);
            break;
          case Phase::Open:
            events = static_cast<short>(c.read_wait | c.write_wait);
            break;
          case Phase::Closing:
            events = static_cast<short>(c.read_wait | c.write_wait);
            until(c.deadline);
            break;
          case Phase::Dead:
            return;
        }
        if (c.read_more) timeout = 0;
        if (fd < 0) return;
        pfds.push_back({fd, events, 0});
        owner.push_back(&c);
      };
      if (cur) add(*cur);
      for (auto& l : lingering) add(*l);
      if (stopping) until(stop_deadline);

      const int r = ::poll(pfds.data(), pfds.size(), timeout);
      if (r < 0 && errno != EINTR) {
        log(LogLevel::Error, "ws: poll failed: " + errno_text(errno));
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        continue;
      }
      if (r > 0 && (pfds[0].revents & POLLIN)) {
        uint64_t v;
        const ssize_t n = ::read(wake_fd, &v, sizeof(v));
        (void)n;
      }
      for (size_t i = 1; i < pfds.size(); ++i) step(*owner[i], r > 0 ? pfds[i].revents : 0);
      reap();
    }
    if (cur) kill(*cur, false);
    cur.reset();
    for (auto& l : lingering) kill(*l, false);
    lingering.clear();
  }

  WsCallbacks cb;
  WsOptions opt;
  size_t binary_limit = 0;
  hg::ws::Generations gens;
  Random rng;
  int wake_fd = -1;

  std::mutex cmd_mu;
  std::deque<Command> cmds;

  std::mutex q_mu;
  std::deque<OutItem> queue;
  size_t queued = 0;
  uint32_t open_gen = 0;
  std::atomic<size_t> queued_a{0};
  std::atomic<uint32_t> open_gen_a{0};

  std::atomic<uint64_t> bytes_out{0}, bytes_in{0}, messages_out{0}, messages_in{0}, refused{0};
  std::atomic<size_t> queue_peak{0};

  // I/O thread only.
  std::unique_ptr<Conn> cur;
  std::vector<std::unique_ptr<Conn>> lingering;
  bool stopping = false;
  bool silent = false;
  Clock::time_point stop_deadline{};
#if CZ_NET_TLS
  SSL_CTX* ssl_ctx = nullptr;
#endif

  std::thread io;  // last: starts after everything above exists
};

WsTransport::WsTransport(WsCallbacks cb, WsOptions opt) : impl_(std::make_unique<Impl>(std::move(cb), std::move(opt))) {}

WsTransport::~WsTransport() = default;

void WsTransport::connect(const std::string& url, const std::string& subprotocol) { impl_->connect(url, subprotocol); }

bool WsTransport::send_text(std::string_view text) {
  return impl_->send(detail::kOpText, reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

bool WsTransport::send_binary(const uint8_t* data, size_t len) { return impl_->send(detail::kOpBinary, data, len); }

void WsTransport::close() { impl_->close(); }

uint32_t WsTransport::generation() const { return impl_->gens.current(); }

bool WsTransport::take_lost() { return impl_->gens.take_lost(); }

WsTransport::Stats WsTransport::stats() const {
  Stats s;
  s.bytes_out = impl_->bytes_out.load();
  s.bytes_in = impl_->bytes_in.load();
  s.messages_out = impl_->messages_out.load();
  s.messages_in = impl_->messages_in.load();
  s.refused = impl_->refused.load();
  s.queue_peak = impl_->queue_peak.load();
  return s;
}

}  // namespace cz::net
