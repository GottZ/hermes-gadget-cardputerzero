// WsTransport against real servers on the loopback interface: the Python
// websockets server (ws_test_server.py) for well-behaved traffic and TLS, and
// RawServer scripts for broken handshakes, odd frames and stalled peers.
#include <sys/socket.h>

#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "check.hpp"
#include "net_test_support.hpp"

using cz::net::WsOptions;
using cz::net::WsTransport;
using nt::contains;
using nt::Ev;
using nt::PyServer;
using nt::RawServer;
using nt::Recorder;
using nt::ws_url;

namespace {

constexpr int kWait = 5000;

PyServer* server() {
  PyServer& s = PyServer::get();
  CHECK(s.ok());
  return s.ok() ? &s : nullptr;
}

std::string uid() {
  static int n = 0;
  return "c" + std::to_string(getpid()) + "-" + std::to_string(++n);
}

// How the Python server saw connection `id` end: "[code, reason]" (JSON), or "".
std::string server_close_of(const std::string& id) {
  PyServer& s = PyServer::get();
  for (int attempt = 0; attempt < 30; ++attempt) {
    Recorder rec;
    std::string got;
    {
      WsTransport t(rec.callbacks());
      t.connect(ws_url(s.port, "/last_close?of=" + id), "");
      if (rec.wait_count(Ev::Text, 1, 3000)) got = rec.nth(Ev::Text, 0);
    }
    if (!got.empty() && got != "null") return got;
    nt::sleep_ms(100);
  }
  return {};
}

std::vector<uint8_t> pattern(size_t n, uint8_t seed) {
  std::vector<uint8_t> v(n);
  uint32_t x = seed * 2654435761u + 1;
  for (auto& b : v) {
    x = x * 1103515245u + 12345u;
    b = static_cast<uint8_t>(x >> 16);
  }
  return v;
}

}  // namespace

TEST("ws: text and binary echo; callbacks on the I/O thread; Host and User-Agent sent") {
  PyServer* s = server();
  if (!s) return;
  Recorder rec;
  WsTransport t(rec.callbacks());
  CHECK(!t.send_text("too early"));  // nothing open yet
  const uint32_t g0 = t.generation();
  t.connect(ws_url(s->port, "/proto"), "hermes-gadget.v1");
  const uint32_t g = t.generation();
  CHECK_EQ(g, g0 + 1);
  CHECK(rec.wait_open(g, kWait));
  CHECK(rec.wait_count(Ev::Text, 1, kWait));
  const std::string info = rec.nth(Ev::Text, 0);
  CHECK(contains(info, "\"user_agent\": \"hermes-gadget-cardputerzero\""));
  CHECK(contains(info, "\"host\": \"127.0.0.1:" + std::to_string(s->port) + "\""));
  CHECK(contains(info, "\"target\": \"/proto\""));
  CHECK(t.send_text("hello {\"type\":\"x\"}"));
  const std::vector<uint8_t> bin = {0, 1, 2, 0xFF, 0x80};
  CHECK(t.send_binary(bin.data(), bin.size()));
  CHECK(t.send_text(""));
  CHECK(t.send_binary(nullptr, 0));
  CHECK(rec.wait_count(Ev::Text, 3, kWait));
  CHECK(rec.wait_count(Ev::Binary, 2, kWait));
  CHECK_EQ(rec.nth(Ev::Text, 1, g), std::string("hello {\"type\":\"x\"}"));
  CHECK_EQ(rec.nth(Ev::Text, 2, g), std::string());
  CHECK_EQ(rec.nth(Ev::Binary, 0, g), std::string(bin.begin(), bin.end()));
  CHECK_EQ(rec.nth(Ev::Binary, 1, g), std::string());
  const auto st = t.stats();
  CHECK_EQ(st.messages_out, uint64_t(4));
  CHECK_EQ(st.messages_in, uint64_t(5));
  CHECK(st.bytes_out > 0 && st.bytes_in > 0);
  CHECK_EQ(st.refused, uint64_t(0));
  t.close();
  CHECK(t.generation() != g);
  CHECK(!t.send_text("too late"));
  CHECK(rec.wait_closed(g, kWait));
  CHECK(contains(rec.reason(g), "closed by client"));
  CHECK(!t.take_lost());  // the app left it: no loss
  CHECK(rec.all_on_other_thread(std::this_thread::get_id()));
}

TEST("ws: subprotocol negotiation (offered, not offered, unoffered answer)") {
  PyServer* s = server();
  if (!s) return;
  {
    Recorder rec;
    WsTransport t(rec.callbacks());
    t.connect(ws_url(s->port, "/proto"), "hermes-gadget.v1");
    CHECK(rec.wait_count(Ev::Text, 1, kWait));
    CHECK(contains(rec.nth(Ev::Text, 0), "\"subprotocol\": \"hermes-gadget.v1\""));
    CHECK(contains(rec.nth(Ev::Text, 0), "\"offered\": \"hermes-gadget.v1\""));
  }
  {
    Recorder rec;
    WsTransport t(rec.callbacks());
    t.connect(ws_url(s->port, "/proto"), "");
    CHECK(rec.wait_count(Ev::Text, 1, kWait));
    CHECK(contains(rec.nth(Ev::Text, 0), "\"subprotocol\": \"\""));
    CHECK(contains(rec.nth(Ev::Text, 0), "\"offered\": \"\""));
  }
  {
    RawServer raw([](RawServer::Conn& c) {
      if (!c.read_request()) return;
      c.send_all(nt::http_101(c.accept(), "Sec-WebSocket-Protocol: other.v9\r\n"));
      c.until_eof();
    });
    Recorder rec;
    WsTransport t(rec.callbacks());
    t.connect(ws_url(raw.port(), "/"), "hermes-gadget.v1");
    const uint32_t g = t.generation();
    CHECK(rec.wait_closed(g, kWait));
    CHECK(contains(rec.reason(g), "subprotocol"));
    CHECK_EQ(rec.count(Ev::Open), size_t(0));
  }
}

TEST("ws: large messages both ways (1.5 MiB binary, 1.2 MiB text)") {
  PyServer* s = server();
  if (!s) return;
  Recorder rec;
  WsTransport t(rec.callbacks());
  t.connect(ws_url(s->port, "/echo"), "");
  const uint32_t g = t.generation();
  CHECK(rec.wait_open(g, kWait));
  const auto bin = pattern(1536 * 1024, 7);
  std::string text(1200 * 1024, 'a');
  for (size_t i = 0; i < text.size(); ++i) text[i] = static_cast<char>('a' + i % 26);
  // One after the other: together (2.7 MiB) they exceed the default 2 MiB queue.
  CHECK(t.send_binary(bin.data(), bin.size()));
  CHECK(rec.wait_count(Ev::Binary, 1, 15000));
  CHECK(t.send_text(text));
  CHECK(rec.wait_count(Ev::Text, 1, 15000));
  CHECK(rec.nth(Ev::Binary, 0) == std::string(bin.begin(), bin.end()));
  CHECK(rec.nth(Ev::Text, 0) == text);
  CHECK(t.stats().queue_peak <= WsOptions{}.max_queue_bytes);
  CHECK_EQ(rec.count(Ev::Closed), size_t(0));
}

TEST("ws: fragmented messages from the server are reassembled") {
  PyServer* s = server();
  if (!s) return;
  Recorder rec;
  WsTransport t(rec.callbacks());
  t.connect(ws_url(s->port, "/fragment"), "");
  CHECK(rec.wait_count(Ev::Text, 1, kWait));
  CHECK(rec.wait_count(Ev::Binary, 2, kWait));
  CHECK_EQ(rec.nth(Ev::Text, 0), std::string("Hello, world"));
  CHECK_EQ(rec.nth(Ev::Binary, 0), std::string("\x00\x01\x02\x03\x04", 5));
  std::string big;
  for (int r = 0; r < 2048; ++r)
    for (int i = 0; i < 256; ++i) big += static_cast<char>(i);
  CHECK(rec.nth(Ev::Binary, 1) == big);
}

TEST("ws: a ping from the server is answered with a pong") {
  PyServer* s = server();
  if (!s) return;
  Recorder rec;
  WsTransport t(rec.callbacks());
  t.connect(ws_url(s->port, "/ping"), "");
  CHECK(rec.wait_count(Ev::Text, 1, 8000));
  CHECK_EQ(rec.nth(Ev::Text, 0), std::string("pong ok"));
}

TEST("ws: a server close with a code ends in exactly one on_closed with code and reason") {
  PyServer* s = server();
  if (!s) return;
  Recorder rec;
  WsTransport t(rec.callbacks());
  t.connect(ws_url(s->port, "/close?code=4001&reason=bye"), "");
  const uint32_t g = t.generation();
  CHECK(rec.wait_closed(g, kWait));
  CHECK(contains(rec.reason(g), "closed by server"));
  CHECK(contains(rec.reason(g), "4001"));
  CHECK(contains(rec.reason(g), "bye"));
  nt::sleep_ms(300);
  CHECK_EQ(rec.count(Ev::Closed), size_t(1));
  CHECK_EQ(rec.count(Ev::Open), size_t(1));
  CHECK(!t.send_text("after close"));
  CHECK(t.take_lost());  // lost while current: reported once
  CHECK(!t.take_lost());
}

TEST("ws: a refused connection ends in exactly one on_closed") {
  Recorder rec;
  WsTransport t(rec.callbacks());
  t.connect(ws_url(nt::closed_port(), "/x"), "");
  const uint32_t g = t.generation();
  CHECK(rec.wait_closed(g, kWait));
  CHECK(contains(rec.reason(g), "refused"));
  nt::sleep_ms(200);
  CHECK_EQ(rec.count(Ev::Closed), size_t(1));
  CHECK_EQ(rec.count(Ev::Open), size_t(0));
}

TEST("ws: connect timeout on a listener that drops SYNs (accept queue full)") {
  RawServer listener(nullptr, false, 0);
  // Fill the accept queue (backlog 0): further SYNs are dropped by the kernel.
  std::vector<int> fillers;
  for (int i = 0; i < 3; ++i) {
    const int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(listener.port());
    ::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a));
    fillers.push_back(fd);
  }
  nt::sleep_ms(50);
  Recorder rec;
  WsOptions o;
  o.connect_timeout_ms = 400;
  {
    WsTransport t(rec.callbacks(), o);
    const auto t0 = nt::Clock::now();
    t.connect(ws_url(listener.port(), "/"), "");
    const uint32_t g = t.generation();
    CHECK(rec.wait_closed(g, 3000));
    const long took = nt::ms_since(t0);
    CHECK(took >= 350 && took < 1500);
    CHECK(contains(rec.reason(g), "timeout"));
    CHECK(contains(rec.reason(g), "connecting to 127.0.0.1"));
    CHECK_EQ(rec.count(Ev::Open), size_t(0));
  }
  for (int fd : fillers) ::close(fd);
}

TEST("ws: handshake timeout when the server never answers the upgrade") {
  RawServer raw([](RawServer::Conn& c) {
    c.read_request();
    c.idle();
  });
  Recorder rec;
  WsOptions o;
  o.connect_timeout_ms = 400;
  WsTransport t(rec.callbacks(), o);
  const auto t0 = nt::Clock::now();
  t.connect(ws_url(raw.port(), "/"), "");
  const uint32_t g = t.generation();
  CHECK(rec.wait_closed(g, 3000));
  CHECK(nt::ms_since(t0) < 1500);
  CHECK(contains(rec.reason(g), "timeout"));
  CHECK(contains(rec.reason(g), "HTTP upgrade"));
  CHECK_EQ(rec.count(Ev::Open), size_t(0));
}

TEST("ws: a full queue refuses send_*, keeps room for text, and the destructor still returns at once") {
  // The server completes the upgrade and then never reads: TCP buffers fill, then the queue.
  RawServer raw(
      [](RawServer::Conn& c) {
        if (!c.read_request()) return;
        c.send_all(nt::http_101(c.accept()));
        c.idle();
      },
      true, 8, 4096);
  Recorder rec;
  WsOptions o;
  o.max_queue_bytes = 64 * 1024;
  long destroy_ms = 0;
  {
    auto t = std::make_unique<WsTransport>(rec.callbacks(), o);
    t->connect(ws_url(raw.port(), "/"), "");
    const uint32_t g = t->generation();
    CHECK(rec.wait_open(g, kWait));
    const std::vector<uint8_t> chunk(16 * 1024, 0x55);
    bool refused = false;
    for (int i = 0; i < 50000 && !refused; ++i) {
      if (!t->send_binary(chunk.data(), chunk.size())) refused = true;
      if (i % 64 == 63) nt::sleep_ms(1);
    }
    CHECK(refused);
    const auto st = t->stats();
    CHECK(st.refused >= 1);
    CHECK(st.queue_peak <= o.max_queue_bytes);
    CHECK(st.queue_peak > o.max_queue_bytes / 2);
    // Binary may use 7/8: a small control message still fits.
    CHECK(t->send_text("{\"type\":\"audio.end\"}"));
    // A message larger than the whole queue never fits.
    const std::string huge(o.max_queue_bytes + 1, 'x');
    CHECK(!t->send_text(huge));
    CHECK_EQ(rec.count(Ev::Closed), size_t(0));
    const auto t0 = nt::Clock::now();
    t.reset();
    destroy_ms = nt::ms_since(t0);
  }
  CHECK(destroy_ms < 1000);
}

TEST("ws: close() during the TCP connect and during the upgrade ends at once, without on_open") {
  {
    RawServer listener(nullptr, false, 0);
    std::vector<int> fillers;
    for (int i = 0; i < 3; ++i) {
      const int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
      sockaddr_in a{};
      a.sin_family = AF_INET;
      a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      a.sin_port = htons(listener.port());
      ::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a));
      fillers.push_back(fd);
    }
    Recorder rec;
    {
      WsTransport t(rec.callbacks());
      t.connect(ws_url(listener.port(), "/"), "");
      const uint32_t g = t.generation();
      nt::sleep_ms(100);
      const auto t0 = nt::Clock::now();
      t.close();
      CHECK(t.generation() == g + 1);
      CHECK(rec.wait_closed(g, 1000));
      CHECK(nt::ms_since(t0) < 300);
      CHECK(contains(rec.reason(g), "closed by client"));
      CHECK_EQ(rec.count(Ev::Open), size_t(0));
    }
    for (int fd : fillers) ::close(fd);
  }
  {
    RawServer raw([](RawServer::Conn& c) {
      c.read_request();
      c.idle();
    });
    Recorder rec;
    WsTransport t(rec.callbacks());
    t.connect(ws_url(raw.port(), "/"), "");
    const uint32_t g = t.generation();
    nt::sleep_ms(150);
    const auto t0 = nt::Clock::now();
    t.close();
    CHECK(rec.wait_closed(g, 1000));
    CHECK(nt::ms_since(t0) < 300);
    CHECK(contains(rec.reason(g), "closed by client"));
    CHECK_EQ(rec.count(Ev::Open), size_t(0));
  }
}

TEST("ws: fast connect/close/connect: one on_closed per generation, only the last one opens") {
  PyServer* s = server();
  if (!s) return;
  Recorder rec;
  WsTransport t(rec.callbacks());
  const std::string url = ws_url(s->port, "/echo");
  t.connect(url, "");
  const uint32_t g1 = t.generation();
  t.close();
  t.connect(url, "");
  const uint32_t g3 = t.generation();
  t.close();
  t.connect(url, "");
  const uint32_t g5 = t.generation();
  CHECK_EQ(g3, g1 + 2);
  CHECK_EQ(g5, g1 + 4);
  CHECK(rec.wait_open(g5, kWait));
  CHECK(rec.wait_closed(g1, kWait));
  CHECK(rec.wait_closed(g3, kWait));
  CHECK(t.send_text("current"));
  CHECK(rec.wait_count(Ev::Text, 1, kWait, g5));
  CHECK_EQ(rec.nth(Ev::Text, 0, g5), std::string("current"));
  CHECK_EQ(rec.count(Ev::Closed, g1), size_t(1));
  CHECK_EQ(rec.count(Ev::Closed, g3), size_t(1));
  CHECK_EQ(rec.count(Ev::Closed, g5), size_t(0));
  CHECK(rec.closed_last(g1));
  CHECK(rec.closed_last(g3));

  // Again with the old connection open when the new one starts.
  t.close();
  CHECK(rec.wait_closed(g5, kWait));
  t.connect(url, "");
  const uint32_t g7 = t.generation();
  CHECK(rec.wait_open(g7, kWait));
  t.close();
  t.connect(url, "");
  const uint32_t g9 = t.generation();
  CHECK(rec.wait_open(g9, kWait));
  CHECK(rec.wait_closed(g7, kWait));
  CHECK(t.send_text("nine"));
  CHECK(rec.wait_count(Ev::Text, 1, kWait, g9));
  CHECK(rec.closed_last(g7));
  CHECK_EQ(rec.count(Ev::Closed, g9), size_t(0));
  CHECK(!t.take_lost());
}

TEST("ws: a second connect() supersedes the first") {
  PyServer* s = server();
  if (!s) return;
  Recorder rec;
  WsTransport t(rec.callbacks());
  t.connect(ws_url(s->port, "/hold"), "");
  const uint32_t g1 = t.generation();
  CHECK(rec.wait_open(g1, kWait));
  t.connect(ws_url(s->port, "/echo"), "");
  const uint32_t g2 = t.generation();
  CHECK(rec.wait_closed(g1, kWait));
  CHECK(contains(rec.reason(g1), "superseded"));
  CHECK(rec.wait_open(g2, kWait));
  CHECK(t.send_text("x"));
  CHECK(rec.wait_count(Ev::Text, 1, kWait, g2));
  CHECK(!t.take_lost());
}

TEST("ws: a wrong Sec-WebSocket-Accept fails the handshake") {
  RawServer raw([](RawServer::Conn& c) {
    if (!c.read_request()) return;
    c.send_all(nt::http_101("dGhlIHNhbXBsZSBub25jZQ=="));
    c.until_eof();
  });
  Recorder rec;
  WsTransport t(rec.callbacks());
  t.connect(ws_url(raw.port(), "/"), "");
  const uint32_t g = t.generation();
  CHECK(rec.wait_closed(g, kWait));
  CHECK(contains(rec.reason(g), "wrong Sec-WebSocket-Accept"));
  CHECK_EQ(rec.count(Ev::Open), size_t(0));
}

TEST("ws: rejected upgrades: HTTP 403, an extension, no Upgrade header, oversized headers, early EOF") {
  struct Case {
    std::string name, expect;
    std::function<std::string(RawServer::Conn&)> response;
  };
  const std::vector<Case> cases = {
      {"403", "HTTP 403 Forbidden", [](RawServer::Conn&) { return std::string("HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n"); }},
      {"extension", "extension",
       [](RawServer::Conn& c) { return nt::http_101(c.accept(), "Sec-WebSocket-Extensions: permessage-deflate\r\n"); }},
      {"no upgrade", "Upgrade",
       [](RawServer::Conn& c) {
         return "HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + c.accept() + "\r\n\r\n";
       }},
      {"huge headers", "longer than",
       [](RawServer::Conn& c) {
         std::string filler;
         for (int i = 0; i < 400; ++i) filler += "X-Filler-" + std::to_string(i) + ": " + std::string(40, 'f') + "\r\n";
         return nt::http_101(c.accept(), filler);
       }},
      {"one huge line", "longer than",
       [](RawServer::Conn&) { return "HTTP/1.1 101 " + std::string(20000, 'z'); }},
      {"eof", "connection closed before", [](RawServer::Conn&) { return std::string("HTTP/1.1 101 Swi"); }},
  };
  for (const auto& tc : cases) {
    RawServer raw([&](RawServer::Conn& c) {
      if (!c.read_request()) return;
      c.send_all(tc.response(c));
      if (tc.name != "eof") c.until_eof(2000);
    });
    Recorder rec;
    WsTransport t(rec.callbacks());
    t.connect(ws_url(raw.port(), "/"), "");
    const uint32_t g = t.generation();
    const bool closed = rec.wait_closed(g, kWait);
    CHECK(closed);
    const bool ok = contains(rec.reason(g), tc.expect);
    CHECK(ok);
    if (!closed || !ok) std::printf("  case %s: reason \"%s\"\n", tc.name.c_str(), rec.reason(g).c_str());
    CHECK_EQ(rec.count(Ev::Open), size_t(0));
  }
}

TEST("ws: frames right behind the 101, a ping inside a fragmented message, masked client frames") {
  std::atomic<bool> pong_ok{false}, echo_ok{false};
  std::atomic<int> close_code{0};
  RawServer raw([&](RawServer::Conn& c) {
    if (!c.read_request()) return;
    // One write: the 101 and three messages, the last fragmented around a ping.
    c.send_all(nt::http_101(c.accept()) + nt::server_frame(0x81, "early") + nt::server_frame(0x82, std::string("\x00\xff", 2)) +
               nt::server_frame(0x01, "frag-") + nt::server_frame(0x89, "are-you-there") + nt::server_frame(0x00, "ment-") +
               nt::server_frame(0x80, "ed"));
    nt::ClientFrame f;
    if (c.read_frame(f) && f.masked && f.b0 == 0x8A && f.payload == "are-you-there") pong_ok = true;
    if (c.read_frame(f) && f.masked && f.b0 == 0x81 && f.payload == "from client") echo_ok = true;
    c.send_all(nt::server_frame(0x88, std::string("\x03\xe8", 2)));
    if (c.read_frame(f) && f.masked && f.opcode() == 0x8 && f.payload.size() >= 2)
      close_code = (static_cast<uint8_t>(f.payload[0]) << 8) | static_cast<uint8_t>(f.payload[1]);
    c.until_eof(2000);
  });
  Recorder rec;
  WsTransport t(rec.callbacks());
  t.connect(ws_url(raw.port(), "/"), "");
  const uint32_t g = t.generation();
  CHECK(rec.wait_count(Ev::Text, 2, kWait));
  const auto ev = rec.events();
  CHECK(!ev.empty() && ev[0].kind == Ev::Open);  // on_open before any message
  CHECK_EQ(rec.nth(Ev::Text, 0), std::string("early"));
  CHECK_EQ(rec.nth(Ev::Binary, 0), std::string("\x00\xff", 2));
  CHECK_EQ(rec.nth(Ev::Text, 1), std::string("frag-ment-ed"));
  CHECK(t.send_text("from client"));
  CHECK(rec.wait_closed(g, kWait));
  CHECK(contains(rec.reason(g), "code 1000"));
  nt::sleep_ms(300);
  CHECK(pong_ok.load());
  CHECK(echo_ok.load());
  CHECK_EQ(close_code.load(), 1000);  // the close was answered with the same code
}

TEST("ws: a masked server frame is a protocol error answered with close 1002") {
  std::atomic<int> close_code{0};
  RawServer raw([&](RawServer::Conn& c) {
    if (!c.read_request()) return;
    const uint8_t mask[4] = {1, 2, 3, 4};
    c.send_all(nt::http_101(c.accept()) + nt::server_frame(0x81, "masked!", mask));
    nt::ClientFrame f;
    if (c.read_frame(f) && f.opcode() == 0x8 && f.payload.size() >= 2)
      close_code = (static_cast<uint8_t>(f.payload[0]) << 8) | static_cast<uint8_t>(f.payload[1]);
    c.until_eof(2000);
  });
  Recorder rec;
  WsTransport t(rec.callbacks());
  t.connect(ws_url(raw.port(), "/"), "");
  const uint32_t g = t.generation();
  CHECK(rec.wait_closed(g, kWait));
  CHECK(contains(rec.reason(g), "masked frame"));
  CHECK(contains(rec.reason(g), "1002"));
  CHECK_EQ(rec.count(Ev::Text), size_t(0));
  nt::sleep_ms(300);
  CHECK_EQ(close_code.load(), 1002);
}

TEST("ws: an incoming message over max_message_bytes closes with 1009") {
  PyServer* s = server();
  if (!s) return;
  const std::string id = uid();
  Recorder rec;
  WsOptions o;
  o.max_message_bytes = 64 * 1024;
  {
    WsTransport t(rec.callbacks(), o);
    t.connect(ws_url(s->port, "/send_big?n=100000&kind=binary&id=" + id), "");
    const uint32_t g = t.generation();
    CHECK(rec.wait_closed(g, kWait));
    CHECK(contains(rec.reason(g), "message too big"));
    CHECK(contains(rec.reason(g), "1009"));
    CHECK_EQ(rec.count(Ev::Binary), size_t(0));
    nt::sleep_ms(200);
  }
  const std::string seen = server_close_of(id);
  CHECK(contains(seen, "1009"));
  if (!contains(seen, "1009")) std::printf("  server saw: %s\n", seen.c_str());
}

TEST("ws: close() sends a close frame 1000 that the server sees") {
  PyServer* s = server();
  if (!s) return;
  const std::string id = uid();
  Recorder rec;
  WsTransport t(rec.callbacks());
  t.connect(ws_url(s->port, "/echo?id=" + id), "");
  const uint32_t g = t.generation();
  CHECK(rec.wait_open(g, kWait));
  CHECK(t.send_text("bye soon"));
  CHECK(rec.wait_count(Ev::Text, 1, kWait));
  t.close();
  CHECK(rec.wait_closed(g, kWait));
  const std::string seen = server_close_of(id);
  CHECK(contains(seen, "[1000,"));
  if (!contains(seen, "[1000,")) std::printf("  server saw: %s\n", seen.c_str());
}

TEST("ws: the destructor with an open connection returns promptly and calls nothing") {
  PyServer* s = server();
  if (!s) return;
  Recorder rec;
  auto t = std::make_unique<WsTransport>(rec.callbacks());
  t->connect(ws_url(s->port, "/hold"), "");
  CHECK(rec.wait_open(t->generation(), kWait));
  const size_t before = rec.events().size();
  const auto t0 = nt::Clock::now();
  t.reset();
  CHECK(nt::ms_since(t0) < 1000);
  nt::sleep_ms(100);
  CHECK_EQ(rec.events().size(), before);
}

TEST("ws: host names resolve (localhost: ::1 refused, then 127.0.0.1), unknown names fail") {
  PyServer* s = server();
  if (!s) return;
  {
    Recorder rec;
    WsTransport t(rec.callbacks());
    t.connect("ws://localhost:" + std::to_string(s->port) + "/proto", "");
    const uint32_t g = t.generation();
    CHECK(rec.wait_open(g, kWait));
    CHECK(rec.wait_count(Ev::Text, 1, kWait));
    CHECK(contains(rec.nth(Ev::Text, 0), "\"host\": \"localhost:" + std::to_string(s->port) + "\""));
  }
  {
    Recorder rec;
    WsTransport t(rec.callbacks());
    t.connect("ws://no-such-host.invalid/", "");
    const uint32_t g = t.generation();
    CHECK(rec.wait_closed(g, 25000));
    CHECK(contains(rec.reason(g), "DNS lookup of no-such-host.invalid failed") || contains(rec.reason(g), "timeout"));
  }
}

TEST("ws: IPv6 literal in brackets") {
  PyServer* s = server();
  if (!s) return;
  if (!s->port6) {
    std::printf("  (skipped: no IPv6 loopback)\n");
    return;
  }
  Recorder rec;
  WsTransport t(rec.callbacks());
  t.connect("ws://[::1]:" + std::to_string(s->port6) + "/proto", "");
  CHECK(rec.wait_count(Ev::Text, 1, kWait));
  CHECK(contains(rec.nth(Ev::Text, 0), "\"host\": \"[::1]:" + std::to_string(s->port6) + "\""));
}

TEST("ws: invalid URLs and arguments end in on_closed, asynchronously") {
  Recorder rec;
  WsTransport t(rec.callbacks());
  t.connect("http://example.org/", "");
  const uint32_t g1 = t.generation();
  CHECK(rec.wait_closed(g1, kWait));
  CHECK(contains(rec.reason(g1), "invalid URL"));
  t.connect("ws://127.0.0.1:1/", "bad protocol\r\nX: y");
  const uint32_t g2 = t.generation();
  CHECK(rec.wait_closed(g2, kWait));
  CHECK(contains(rec.reason(g2), "invalid subprotocol"));
  CHECK(rec.all_on_other_thread(std::this_thread::get_id()));
}

TEST("ws: logs and close reasons carry neither the URL's path and query nor message content") {
  PyServer* s = server();
  if (!s) return;
  Recorder rec;
  {
    WsTransport t(rec.callbacks());
    t.connect(ws_url(s->port, "/echo?token=SECRET-TOKEN-42"), "");
    const uint32_t g = t.generation();
    CHECK(rec.wait_open(g, kWait));
    CHECK(t.send_text("CONTENT-XYZ"));
    CHECK(rec.wait_count(Ev::Text, 1, kWait));
    t.close();
    CHECK(rec.wait_closed(g, kWait));
    t.connect(ws_url(nt::closed_port(), "/p?token=SECRET-TOKEN-42"), "");
    CHECK(rec.wait_closed(t.generation(), kWait));
  }
  const auto logs = rec.logs();
  CHECK(!logs.empty());
  bool clean = true;
  for (const auto& l : logs)
    if (contains(l, "SECRET") || contains(l, "CONTENT-XYZ") || contains(l, "/echo")) clean = false;
  for (const auto& e : rec.events())
    if (e.kind == Ev::Closed && (contains(e.data, "SECRET") || contains(e.data, "/p"))) clean = false;
  CHECK(clean);
}

#if CZ_NET_TLS
TEST("wss: certificate trusted through ca_file; SNI and host name checked; 1 MiB echo") {
  PyServer* s = server();
  if (!s) return;
  CHECK(!s->cert.empty() && s->tls_port);
  if (s->cert.empty() || !s->tls_port) return;
  Recorder rec;
  WsOptions o;
  o.ca_file = s->cert;
  WsTransport t(rec.callbacks(), o);
  t.connect("wss://localhost:" + std::to_string(s->tls_port) + "/proto", "hermes-gadget.v1");
  const uint32_t g = t.generation();
  CHECK(rec.wait_open(g, kWait));
  CHECK(rec.wait_count(Ev::Text, 1, kWait));
  CHECK(contains(rec.nth(Ev::Text, 0), "\"subprotocol\": \"hermes-gadget.v1\""));
  const auto bin = pattern(1024 * 1024, 3);
  CHECK(t.send_binary(bin.data(), bin.size()));
  CHECK(rec.wait_count(Ev::Binary, 1, 15000));
  CHECK(rec.nth(Ev::Binary, 0) == std::string(bin.begin(), bin.end()));
  t.close();
  CHECK(rec.wait_closed(g, kWait));
}

TEST("wss: without ca_file the self-signed certificate is refused") {
  PyServer* s = server();
  if (!s || !s->tls_port) return;
  Recorder rec;
  WsTransport t(rec.callbacks());
  t.connect("wss://localhost:" + std::to_string(s->tls_port) + "/proto", "");
  const uint32_t g = t.generation();
  CHECK(rec.wait_closed(g, kWait));
  CHECK(contains(rec.reason(g), "certificate verify failed"));
  CHECK_EQ(rec.count(Ev::Open), size_t(0));
}

TEST("wss: a certificate for another name is refused (127.0.0.1 vs DNS:localhost)") {
  PyServer* s = server();
  if (!s || !s->tls_port) return;
  Recorder rec;
  WsOptions o;
  o.ca_file = s->cert;
  WsTransport t(rec.callbacks(), o);
  t.connect("wss://127.0.0.1:" + std::to_string(s->tls_port) + "/proto", "");
  const uint32_t g = t.generation();
  CHECK(rec.wait_closed(g, kWait));
  CHECK(contains(rec.reason(g), "certificate verify failed"));
  CHECK(contains(rec.reason(g), "mismatch"));
  CHECK_EQ(rec.count(Ev::Open), size_t(0));
}

TEST("wss: tls_verify=false accepts the self-signed certificate (explicit opt-out)") {
  PyServer* s = server();
  if (!s || !s->tls_port) return;
  Recorder rec;
  WsOptions o;
  o.tls_verify = false;
  WsTransport t(rec.callbacks(), o);
  t.connect("wss://127.0.0.1:" + std::to_string(s->tls_port) + "/echo", "");
  const uint32_t g = t.generation();
  CHECK(rec.wait_open(g, kWait));
  CHECK(t.send_text("tls"));
  CHECK(rec.wait_count(Ev::Text, 1, kWait));
  bool warned = false;
  for (const auto& l : rec.logs())
    if (contains(l, "verification is OFF")) warned = true;
  CHECK(warned);
}

TEST("wss: an unreadable ca_file ends in on_closed") {
  Recorder rec;
  WsOptions o;
  o.ca_file = std::string(CZ_NET_TEST_DIR) + "/does-not-exist.pem";
  WsTransport t(rec.callbacks(), o);
  t.connect("wss://127.0.0.1:1/", "");
  const uint32_t g = t.generation();
  CHECK(rec.wait_closed(g, kWait));
  CHECK(contains(rec.reason(g), "CA file"));
}
#else
TEST("ws: wss:// in a build without TLS ends in on_closed") {
  Recorder rec;
  WsTransport t(rec.callbacks());
  t.connect("wss://127.0.0.1:1/", "");
  const uint32_t g = t.generation();
  CHECK(rec.wait_closed(g, kWait));
  CHECK(contains(rec.reason(g), "no TLS"));
  CHECK_EQ(rec.count(Ev::Open), size_t(0));
}
#endif
