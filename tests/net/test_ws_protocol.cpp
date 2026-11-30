// Unit tests for the socket-free WebSocket pieces (src/net/ws_protocol.*).
#include <string>
#include <vector>

#include "check.hpp"
#include "ws_protocol.hpp"

using namespace cz::net::detail;

namespace {

std::string hex(const uint8_t* d, size_t n) {
  static const char digits[] = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; ++i) {
    s += digits[d[i] >> 4];
    s += digits[d[i] & 15];
  }
  return s;
}

std::string sha1_hex(const std::string& s) {
  uint8_t h[20];
  sha1(reinterpret_cast<const uint8_t*>(s.data()), s.size(), h);
  return hex(h, 20);
}

std::string b64(const std::string& s) { return base64(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }

// An unmasked server frame.
std::string sf(uint8_t b0, const std::string& payload) {
  std::string f(1, static_cast<char>(b0));
  const size_t n = payload.size();
  if (n < 126) {
    f += static_cast<char>(n);
  } else if (n <= 0xFFFF) {
    f += static_cast<char>(126);
    f += static_cast<char>(n >> 8);
    f += static_cast<char>(n & 0xFF);
  } else {
    f += static_cast<char>(127);
    for (int i = 7; i >= 0; --i) f += static_cast<char>((static_cast<uint64_t>(n) >> (8 * i)) & 0xFF);
  }
  return f + payload;
}

struct Got {
  FrameReader::Event ev;
  std::string data;
};

// Feeds `bytes` in chunks of `step` and collects the events until the first error.
std::vector<Got> feed(FrameReader& r, const std::string& bytes, size_t step) {
  std::vector<Got> out;
  size_t off = 0;
  while (off < bytes.size()) {
    const size_t n = std::min(step, bytes.size() - off);
    size_t used_total = 0;
    while (used_total < n) {
      FrameReader::Event ev;
      const size_t used =
          r.consume(reinterpret_cast<const uint8_t*>(bytes.data()) + off + used_total, n - used_total, ev);
      used_total += used;
      switch (ev) {
        case FrameReader::Event::None:
          break;
        case FrameReader::Event::Text:
          out.push_back({ev, r.take_text()});
          break;
        case FrameReader::Event::Binary: {
          auto b = r.take_binary();
          out.push_back({ev, std::string(b.begin(), b.end())});
          break;
        }
        case FrameReader::Event::Error:
          out.push_back({ev, std::to_string(r.error_code()) + " " + r.error()});
          return out;
        default:
          out.push_back({ev, std::string(reinterpret_cast<const char*>(r.control()), r.control_size())});
      }
    }
    off += n;
  }
  return out;
}

FrameReader::Event first_error(const std::string& bytes, size_t max, uint16_t& code) {
  FrameReader r(max);
  auto got = feed(r, bytes, bytes.size());
  code = r.error_code();
  return got.empty() ? FrameReader::Event::None : got.back().ev;
}

}  // namespace

TEST("net: SHA-1 and base64 match the standard vectors") {
  CHECK_EQ(sha1_hex(""), std::string("da39a3ee5e6b4b0d3255bfef95601890afd80709"));
  CHECK_EQ(sha1_hex("abc"), std::string("a9993e364706816aba3e25717850c26c9cd0d89d"));
  CHECK_EQ(sha1_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
           std::string("84983e441c3bd26ebaae4aa1f95129e5e54670f1"));
  // Padding boundaries: 55, 56, 63, 64, 119, 120 bytes.
  CHECK_EQ(sha1_hex(std::string(55, 'a')), std::string("c1c8bbdc22796e28c0e15163d20899b65621d65a"));
  CHECK_EQ(sha1_hex(std::string(56, 'a')), std::string("c2db330f6083854c99d4b5bfb6e8f29f201be699"));
  CHECK_EQ(sha1_hex(std::string(63, 'a')), std::string("03f09f5b158a7a8cdad920bddc29b81c18a551f5"));
  CHECK_EQ(sha1_hex(std::string(64, 'a')), std::string("0098ba824b5c16427bd7a1122a5a442a25ec644d"));
  CHECK_EQ(sha1_hex(std::string(119, 'a')), std::string("ee971065aaa017e0632a8ca6c77bb3bf8b1dfc56"));
  CHECK_EQ(sha1_hex(std::string(120, 'a')), std::string("f34c1488385346a55709ba056ddd08280dd4c6d6"));
  CHECK_EQ(sha1_hex(std::string(1000000, 'a')), std::string("34aa973cd4c4daa4f61eeb2bdbad27316534016f"));
  CHECK_EQ(b64(""), std::string(""));
  CHECK_EQ(b64("f"), std::string("Zg=="));
  CHECK_EQ(b64("fo"), std::string("Zm8="));
  CHECK_EQ(b64("foo"), std::string("Zm9v"));
  CHECK_EQ(b64("foob"), std::string("Zm9vYg=="));
  CHECK_EQ(b64("fooba"), std::string("Zm9vYmE="));
  CHECK_EQ(b64("foobar"), std::string("Zm9vYmFy"));
}

TEST("net: Sec-WebSocket-Accept of the RFC 6455 example") {
  CHECK_EQ(accept_key("dGhlIHNhbXBsZSBub25jZQ=="), std::string("s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));
}

TEST("net: ws/wss URLs: default ports, IPv6 literals, path and query") {
  WsUrl u;
  std::string err;
  CHECK(parse_url("ws://example.org", u, err));
  CHECK(!u.tls);
  CHECK_EQ(u.host, std::string("example.org"));
  CHECK_EQ(u.port, uint16_t(80));
  CHECK_EQ(u.target, std::string("/"));
  CHECK_EQ(u.host_header, std::string("example.org"));
  CHECK(!u.host_is_ip);

  CHECK(parse_url("wss://Example.org:8443/gadget?token=abc#frag", u, err));
  CHECK(u.tls);
  CHECK_EQ(u.port, uint16_t(8443));
  CHECK_EQ(u.target, std::string("/gadget?token=abc"));
  CHECK_EQ(u.host_header, std::string("Example.org:8443"));
  CHECK_EQ(u.endpoint(), std::string("Example.org:8443"));

  CHECK(parse_url("wss://h.example", u, err));
  CHECK_EQ(u.port, uint16_t(443));
  CHECK(parse_url("WS://h:80/x", u, err));
  CHECK_EQ(u.host_header, std::string("h"));  // the default port stays out of Host
  CHECK(parse_url("ws://h:/p", u, err));
  CHECK_EQ(u.port, uint16_t(80));
  CHECK(parse_url("ws://h?x=1", u, err));
  CHECK_EQ(u.target, std::string("/?x=1"));

  CHECK(parse_url("ws://192.168.1.5:8765/gadget", u, err));
  CHECK(u.host_is_ip);
  CHECK(!u.host_is_v6);
  CHECK_EQ(u.port, uint16_t(8765));

  CHECK(parse_url("ws://[::1]:8765/x", u, err));
  CHECK_EQ(u.host, std::string("::1"));
  CHECK(u.host_is_ip && u.host_is_v6);
  CHECK_EQ(u.host_header, std::string("[::1]:8765"));
  CHECK_EQ(u.endpoint(), std::string("[::1]:8765"));

  CHECK(parse_url("wss://[2001:db8::1]/", u, err));
  CHECK_EQ(u.port, uint16_t(443));
  CHECK_EQ(u.host_header, std::string("[2001:db8::1]"));

  CHECK(parse_url("ws://[fe80::1%25eth0]:9/", u, err));
  CHECK_EQ(u.host, std::string("fe80::1%eth0"));

  CHECK(parse_url("ws://h/\xc3\xa4", u, err));
  CHECK_EQ(u.target, std::string("/%C3%A4"));
}

TEST("net: bad URLs are refused without repeating them") {
  const char* bad[] = {"http://h/",       "h:80",         "ws://",          "ws://:80/",       "ws://h:0/",
                       "ws://h:65536/",   "ws://h:12a/",  "ws://h:123456/", "ws://[::1/",      "ws://[::1]x/",
                       "ws://::1/",       "ws://[zzz]/",  "ws://h/a b",     "ws://ho st/",     "ws://h/\x01",
                       "ws://[fe80::1%]/"};
  for (const char* url : bad) {
    WsUrl u;
    std::string err;
    const bool ok = parse_url(url, u, err);
    CHECK(!ok);
    if (ok) std::printf("  accepted: %s\n", url);
    CHECK(!err.empty());
  }
  WsUrl u;
  std::string err;
  CHECK(!parse_url("ws://user:s3cret@h/", u, err));
  CHECK(err.find("s3cret") == std::string::npos);
}

TEST("net: subprotocol lists and header values") {
  CHECK(valid_subprotocol_list(""));
  CHECK(valid_subprotocol_list("hermes-gadget.v1"));
  CHECK(valid_subprotocol_list("a, b.v2"));
  CHECK(!valid_subprotocol_list("a b"));
  CHECK(!valid_subprotocol_list("a,"));
  CHECK(!valid_subprotocol_list("x\r\nEvil: 1"));
  CHECK(valid_header_value("hermes-gadget-cardputerzero/0.1 (linux)"));
  CHECK(!valid_header_value("ua\r\nX: y"));
}

TEST("net: client frames are masked with minimal length encoding") {
  const uint8_t mask[4] = {0x12, 0x34, 0x56, 0x78};
  for (size_t n : {size_t(0), size_t(1), size_t(125), size_t(126), size_t(65535), size_t(65536), size_t(70001)}) {
    std::vector<uint8_t> payload(n);
    for (size_t i = 0; i < n; ++i) payload[i] = static_cast<uint8_t>(i * 7);
    std::vector<uint8_t> f;
    encode_client_frame(kOpBinary, payload.data(), n, mask, f);
    CHECK_EQ(f.size(), client_frame_size(n));
    CHECK_EQ(f[0], uint8_t(0x82));
    CHECK((f[1] & 0x80) != 0);
    size_t hdr = 2;
    if (n < 126) {
      CHECK_EQ(size_t(f[1] & 0x7F), n);
    } else if (n <= 0xFFFF) {
      CHECK_EQ(f[1] & 0x7F, 126);
      CHECK_EQ((size_t(f[2]) << 8) | f[3], n);
      hdr = 4;
    } else {
      CHECK_EQ(f[1] & 0x7F, 127);
      uint64_t l = 0;
      for (int i = 2; i < 10; ++i) l = (l << 8) | f[i];
      CHECK_EQ(l, uint64_t(n));
      hdr = 10;
    }
    CHECK(std::equal(mask, mask + 4, f.begin() + hdr));
    bool same = true;
    for (size_t i = 0; i < n; ++i)
      if (static_cast<uint8_t>(f[hdr + 4 + i] ^ mask[i & 3]) != payload[i]) same = false;
    CHECK(same);
  }
}

TEST("net: frame reader reassembles fragments around control frames, byte by byte or at once") {
  const std::string stream = sf(0x01, "Hel") + sf(0x89, "p") + sf(0x00, "lo") + sf(0x80, ", world") +
                             sf(0x82, std::string("\x01\x02", 2)) + sf(0x82, std::string(300, 'm')) +
                             sf(0x82, std::string(70000, 'q')) + sf(0x81, "") + sf(0x8A, "") +
                             sf(0x88, std::string("\x03\xe8" "bye", 5));
  for (size_t step : {size_t(1), size_t(3), size_t(4096), stream.size()}) {
    FrameReader r(1 << 20);
    auto got = feed(r, stream, step);
    CHECK_EQ(got.size(), size_t(8));
    if (got.size() != 8) continue;
    CHECK(got[0].ev == FrameReader::Event::Ping && got[0].data == "p");
    CHECK(got[1].ev == FrameReader::Event::Text && got[1].data == "Hello, world");
    CHECK(got[2].ev == FrameReader::Event::Binary && got[2].data == std::string("\x01\x02", 2));
    CHECK(got[3].ev == FrameReader::Event::Binary && got[3].data == std::string(300, 'm'));
    CHECK(got[4].ev == FrameReader::Event::Binary && got[4].data == std::string(70000, 'q'));
    CHECK(got[5].ev == FrameReader::Event::Text && got[5].data.empty());
    CHECK(got[6].ev == FrameReader::Event::Pong && got[6].data.empty());
    CHECK(got[7].ev == FrameReader::Event::Close);
    uint16_t code = 0;
    std::string why;
    CHECK(parse_close_payload(reinterpret_cast<const uint8_t*>(got[7].data.data()), got[7].data.size(), code, why));
    CHECK_EQ(code, uint16_t(1000));
    CHECK_EQ(why, std::string("bye"));
  }
}

TEST("net: frame reader turns protocol violations into 1002 and oversize into 1009") {
  uint16_t code = 0;
  const uint8_t m[4] = {1, 2, 3, 4};
  std::string masked = std::string("\x81\x81", 2) + std::string(reinterpret_cast<const char*>(m), 4) + "x";
  CHECK(first_error(masked, 100, code) == FrameReader::Event::Error);
  CHECK_EQ(code, uint16_t(1002));
  CHECK(first_error(sf(0xC1, "x"), 100, code) == FrameReader::Event::Error);  // RSV1
  CHECK_EQ(code, uint16_t(1002));
  CHECK(first_error(sf(0x83, "x"), 100, code) == FrameReader::Event::Error);  // opcode 3
  CHECK_EQ(code, uint16_t(1002));
  CHECK(first_error(sf(0x8B, "x"), 100, code) == FrameReader::Event::Error);  // opcode 0xB
  CHECK_EQ(code, uint16_t(1002));
  CHECK(first_error(sf(0x09, "x"), 100, code) == FrameReader::Event::Error);  // fragmented ping
  CHECK_EQ(code, uint16_t(1002));
  CHECK(first_error(sf(0x89, std::string(126, 'x')), 1000, code) == FrameReader::Event::Error);  // long ping
  CHECK_EQ(code, uint16_t(1002));
  CHECK(first_error(sf(0x80, "x"), 100, code) == FrameReader::Event::Error);  // continuation without start
  CHECK_EQ(code, uint16_t(1002));
  CHECK(first_error(sf(0x01, "a") + sf(0x81, "b"), 100, code) == FrameReader::Event::Error);  // new inside fragmented
  CHECK_EQ(code, uint16_t(1002));
  CHECK(first_error(sf(0x82, std::string(101, 'x')), 100, code) == FrameReader::Event::Error);
  CHECK_EQ(code, uint16_t(1009));
  CHECK(first_error(sf(0x02, std::string(60, 'x')) + sf(0x80, std::string(60, 'y')), 100, code) ==
        FrameReader::Event::Error);
  CHECK_EQ(code, uint16_t(1009));
  // The oversize is caught from the header alone: no payload needed.
  std::string huge_hdr = std::string("\x82\x7f", 2) + std::string("\x00\x00\x00\x01\x00\x00\x00\x00", 8);
  CHECK(first_error(huge_hdr, 4u << 20, code) == FrameReader::Event::Error);
  CHECK_EQ(code, uint16_t(1009));
  std::string neg_len = std::string("\x82\x7f", 2) + std::string("\x80\x00\x00\x00\x00\x00\x00\x01", 8);
  CHECK(first_error(neg_len, 4u << 20, code) == FrameReader::Event::Error);
  CHECK_EQ(code, uint16_t(1002));
  // Exactly the limit is fine.
  CHECK(first_error(sf(0x82, std::string(100, 'x')), 100, code) == FrameReader::Event::Binary);
}

TEST("net: HTTP upgrade response parsing and checks") {
  const std::string accept = accept_key("dGhlIHNhbXBsZSBub25jZQ==");
  auto check = [&](const std::string& resp, const std::string& offered) {
    HttpResponse r;
    std::string err;
    const size_t end = find_header_end(resp);
    if (!end) return std::string("incomplete");
    if (!parse_response(std::string_view(resp).substr(0, end), r, err)) return "parse: " + err;
    return check_upgrade(r, accept, offered);
  };
  const std::string ok = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                         "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
  CHECK_EQ(check(ok, ""), std::string());
  CHECK_EQ(find_header_end(ok + "\x81\x00"), ok.size());
  CHECK_EQ(find_header_end(ok.substr(0, ok.size() - 1)), size_t(0));
  // Bare LF line ends, mixed case, a folded and a junk line, a token list.
  CHECK_EQ(check("HTTP/1.1 101 OK\nupgrade:  WebSocket \nconnection: keep-alive, UPGRADE\nX-Folded: a\n  b\n"
                 "junk line\nsec-websocket-accept: " + accept + "\nSec-WebSocket-Protocol: hermes-gadget.v1\n\n",
                 "other, hermes-gadget.v1"),
           std::string());
  CHECK(check("HTTP/1.1 403 Forbidden\r\n\r\n", "").find("HTTP 403 Forbidden") != std::string::npos);
  CHECK(check("HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n", "")
            .find("Upgrade") != std::string::npos);
  CHECK(check("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n", "")
            .find("Connection") != std::string::npos);
  CHECK(check("HTTP/1.1 101 X\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: AAAA\r\n\r\n", "")
            .find("wrong Sec-WebSocket-Accept") != std::string::npos);
  CHECK(check("HTTP/1.1 101 X\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n", "")
            .find("no Sec-WebSocket-Accept") != std::string::npos);
  CHECK(check(ok.substr(0, ok.size() - 2) + "Sec-WebSocket-Accept: " + accept + "\r\n\r\n", "")
            .find("wrong Sec-WebSocket-Accept") != std::string::npos);  // two of them
  CHECK(check(ok.substr(0, ok.size() - 2) + "Sec-WebSocket-Extensions: permessage-deflate\r\n\r\n", "")
            .find("extension") != std::string::npos);
  CHECK(check(ok.substr(0, ok.size() - 2) + "Sec-WebSocket-Protocol: other\r\n\r\n", "hermes-gadget.v1")
            .find("subprotocol") != std::string::npos);
  CHECK(check(ok.substr(0, ok.size() - 2) + "Sec-WebSocket-Protocol: other\r\n\r\n", "")
            .find("subprotocol") != std::string::npos);
  CHECK(check("SSH-2.0-OpenSSH\r\n\r\n", "").find("parse") == 0);
  CHECK(check("HTTP/1.1 10x Nope\r\n\r\n", "").find("parse") == 0);
}

TEST("net: close payloads and codes") {
  uint16_t code = 1;
  std::string why = "x";
  CHECK(parse_close_payload(nullptr, 0, code, why));
  CHECK_EQ(code, uint16_t(0));
  CHECK(why.empty());
  const uint8_t one[1] = {3};
  CHECK(!parse_close_payload(one, 1, code, why));
  const uint8_t p[4] = {0x0F, 0xA1, 'o', 'k'};
  CHECK(parse_close_payload(p, 4, code, why));
  CHECK_EQ(code, uint16_t(4001));
  CHECK_EQ(why, std::string("ok"));
  CHECK(close_code_valid(1000));
  CHECK(close_code_valid(1011));
  CHECK(close_code_valid(4999));
  CHECK(!close_code_valid(999));
  CHECK(!close_code_valid(1005));
  CHECK(!close_code_valid(1006));
  CHECK(!close_code_valid(2000));
  CHECK_EQ(printable("a\x01\xff" "b", 10), std::string("a??b"));
  CHECK_EQ(printable("abcdef", 3), std::string("abc"));
}
