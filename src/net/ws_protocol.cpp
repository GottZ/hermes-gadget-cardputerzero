// RFC 6455 client pieces without sockets; see ws_protocol.hpp.
#include "ws_protocol.hpp"

#include <arpa/inet.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace cz::net::detail {
namespace {

char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool iequals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (lower(a[i]) != lower(b[i])) return false;
  return true;
}

std::string_view trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
  return s;
}

// RFC 7230 tchar.
bool is_tchar(char c) {
  if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return true;
  return std::strchr("!#$%&'*+-.^_`|~", c) != nullptr && c != '\0';
}

bool is_token(std::string_view s) {
  if (s.empty()) return false;
  for (char c : s)
    if (!is_tchar(c)) return false;
  return true;
}

// Calls fn(item) for each trimmed comma-separated item.
template <class Fn>
void for_each_item(std::string_view list, Fn&& fn) {
  while (true) {
    size_t comma = list.find(',');
    std::string_view item = trim(list.substr(0, comma));
    if (!fn(item)) return;
    if (comma == std::string_view::npos) return;
    list.remove_prefix(comma + 1);
  }
}

uint32_t rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

void sha1_block(uint32_t h[5], const uint8_t* p) {
  uint32_t w[80];
  for (int i = 0; i < 16; ++i)
    w[i] = (uint32_t(p[4 * i]) << 24) | (uint32_t(p[4 * i + 1]) << 16) | (uint32_t(p[4 * i + 2]) << 8) | p[4 * i + 3];
  for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
  for (int i = 0; i < 80; ++i) {
    uint32_t f, k;
    if (i < 20) {
      f = (b & c) | (~b & d);
      k = 0x5A827999;
    } else if (i < 40) {
      f = b ^ c ^ d;
      k = 0x6ED9EBA1;
    } else if (i < 60) {
      f = (b & c) | (b & d) | (c & d);
      k = 0x8F1BBCDC;
    } else {
      f = b ^ c ^ d;
      k = 0xCA62C1D6;
    }
    uint32_t t = rol(a, 5) + f + e + k + w[i];
    e = d;
    d = c;
    c = rol(b, 30);
    b = a;
    a = t;
  }
  h[0] += a;
  h[1] += b;
  h[2] += c;
  h[3] += d;
  h[4] += e;
}

}  // namespace

std::string WsUrl::endpoint() const {
  std::string out = host_is_v6 ? "[" + host + "]" : host;
  return out + ":" + std::to_string(port);
}

bool parse_url(std::string_view url, WsUrl& out, std::string& error) {
  out = WsUrl{};
  const size_t sep = url.find("://");
  if (sep == std::string_view::npos) {
    error = "no scheme (ws:// or wss:// expected)";
    return false;
  }
  const std::string_view scheme = url.substr(0, sep);
  uint16_t default_port;
  if (iequals(scheme, "ws")) {
    out.tls = false;
    default_port = 80;
  } else if (iequals(scheme, "wss")) {
    out.tls = true;
    default_port = 443;
  } else {
    error = "unsupported scheme (ws:// or wss:// expected)";
    return false;
  }
  std::string_view rest = url.substr(sep + 3);
  rest = rest.substr(0, rest.find('#'));  // a fragment never goes on the wire
  const size_t auth_end = rest.find_first_of("/?");
  const std::string_view authority = rest.substr(0, auth_end);
  const std::string_view tail = auth_end == std::string_view::npos ? std::string_view() : rest.substr(auth_end);
  if (authority.find('@') != std::string_view::npos) {
    error = "credentials in the URL are not supported";
    return false;
  }
  if (authority.empty()) {
    error = "no host";
    return false;
  }

  std::string_view host_text, port_text;
  bool has_port = false;
  if (authority.front() == '[') {
    const size_t close = authority.find(']');
    if (close == std::string_view::npos) {
      error = "unterminated IPv6 literal";
      return false;
    }
    host_text = authority.substr(1, close - 1);
    const std::string_view after = authority.substr(close + 1);
    if (!after.empty()) {
      if (after.front() != ':') {
        error = "unexpected text after the IPv6 literal";
        return false;
      }
      has_port = true;
      port_text = after.substr(1);
    }
    // RFC 6874 zone identifier: "fe80::1%25eth0".
    std::string addr(host_text);
    std::string zone;
    const size_t pct = addr.find('%');
    if (pct != std::string::npos) {
      zone = addr.substr(pct);
      addr.resize(pct);
      if (zone.compare(0, 3, "%25") == 0) zone = "%" + zone.substr(3);
      if (zone.size() < 2) {
        error = "empty IPv6 zone";
        return false;
      }
      for (size_t i = 1; i < zone.size(); ++i) {
        const char c = zone[i];
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.')) {
          error = "invalid IPv6 zone";
          return false;
        }
      }
    }
    in6_addr a6;
    if (inet_pton(AF_INET6, addr.c_str(), &a6) != 1) {
      error = "invalid IPv6 literal";
      return false;
    }
    out.host = addr + zone;
    out.host_is_ip = true;
    out.host_is_v6 = true;
  } else {
    const size_t colon = authority.find(':');
    host_text = authority.substr(0, colon);
    if (colon != std::string_view::npos) {
      has_port = true;
      port_text = authority.substr(colon + 1);
      if (port_text.find(':') != std::string_view::npos) {
        error = "an IPv6 literal needs brackets";
        return false;
      }
    }
    if (host_text.empty()) {
      error = "no host";
      return false;
    }
    for (char c : host_text) {
      if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '.' || c == '_')) {
        error = "invalid character in the host";
        return false;
      }
    }
    out.host = std::string(host_text);
    in_addr a4;
    out.host_is_ip = inet_pton(AF_INET, out.host.c_str(), &a4) == 1;
  }

  out.port = default_port;
  if (has_port && !port_text.empty()) {
    if (port_text.size() > 5) {
      error = "invalid port";
      return false;
    }
    unsigned long p = 0;
    for (char c : port_text) {
      if (c < '0' || c > '9') {
        error = "invalid port";
        return false;
      }
      p = p * 10 + static_cast<unsigned long>(c - '0');
    }
    if (p == 0 || p > 65535) {
      error = "invalid port";
      return false;
    }
    out.port = static_cast<uint16_t>(p);
  }

  out.host_header = out.host_is_v6 ? "[" + std::string(host_text) + "]" : std::string(host_text);
  if (out.port != default_port) out.host_header += ":" + std::to_string(out.port);

  std::string target = tail.empty() || tail.front() == '?' ? "/" + std::string(tail) : std::string(tail);
  out.target.clear();
  out.target.reserve(target.size());
  static const char hex[] = "0123456789ABCDEF";
  for (unsigned char c : target) {
    if (c <= 0x20 || c == 0x7f) {
      error = "invalid character in the path";
      return false;
    }
    if (c >= 0x80) {  // raw UTF-8: percent-encode it
      out.target += '%';
      out.target += hex[c >> 4];
      out.target += hex[c & 15];
    } else {
      out.target += static_cast<char>(c);
    }
  }
  return true;
}

bool valid_subprotocol_list(std::string_view list) {
  if (list.empty()) return true;
  bool ok = true;
  for_each_item(list, [&](std::string_view item) {
    if (!is_token(item)) ok = false;
    return ok;
  });
  return ok;
}

bool valid_header_value(std::string_view value) {
  for (unsigned char c : value)
    if ((c < 0x20 && c != '\t') || c == 0x7f) return false;
  return true;
}

void sha1(const uint8_t* data, size_t len, uint8_t out[20]) {
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  const size_t full = len / 64;
  for (size_t i = 0; i < full; ++i) sha1_block(h, data + 64 * i);
  uint8_t tail[128] = {};
  const size_t rem = len % 64;
  if (rem) std::memcpy(tail, data + 64 * full, rem);
  tail[rem] = 0x80;
  const size_t tail_len = rem < 56 ? 64 : 128;
  const uint64_t bits = static_cast<uint64_t>(len) * 8;
  for (int i = 0; i < 8; ++i) tail[tail_len - 1 - i] = static_cast<uint8_t>(bits >> (8 * i));
  sha1_block(h, tail);
  if (tail_len == 128) sha1_block(h, tail + 64);
  for (int i = 0; i < 5; ++i) {
    out[4 * i] = static_cast<uint8_t>(h[i] >> 24);
    out[4 * i + 1] = static_cast<uint8_t>(h[i] >> 16);
    out[4 * i + 2] = static_cast<uint8_t>(h[i] >> 8);
    out[4 * i + 3] = static_cast<uint8_t>(h[i]);
  }
}

std::string base64(const uint8_t* data, size_t len) {
  static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((len + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 3 <= len; i += 3) {
    const uint32_t v = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8) | data[i + 2];
    out += alphabet[(v >> 18) & 63];
    out += alphabet[(v >> 12) & 63];
    out += alphabet[(v >> 6) & 63];
    out += alphabet[v & 63];
  }
  if (len - i == 1) {
    const uint32_t v = uint32_t(data[i]) << 16;
    out += alphabet[(v >> 18) & 63];
    out += alphabet[(v >> 12) & 63];
    out += "==";
  } else if (len - i == 2) {
    const uint32_t v = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8);
    out += alphabet[(v >> 18) & 63];
    out += alphabet[(v >> 12) & 63];
    out += alphabet[(v >> 6) & 63];
    out += '=';
  }
  return out;
}

std::string accept_key(std::string_view client_key) {
  static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
  std::string s(client_key);
  s += guid;
  uint8_t digest[20];
  sha1(reinterpret_cast<const uint8_t*>(s.data()), s.size(), digest);
  return base64(digest, sizeof(digest));
}

size_t client_frame_size(size_t payload_len) {
  return 2 + 4 + payload_len + (payload_len < 126 ? 0 : payload_len <= 0xFFFF ? 2 : 8);
}

void mask_bytes(uint8_t* dst, const uint8_t* src, size_t len, const uint8_t mask[4]) {
  uint8_t m8[8];
  for (int i = 0; i < 8; ++i) m8[i] = mask[i & 3];
  uint64_t m64;
  std::memcpy(&m64, m8, 8);
  size_t i = 0;
  for (; i + 8 <= len; i += 8) {
    uint64_t v;
    std::memcpy(&v, src + i, 8);
    v ^= m64;
    std::memcpy(dst + i, &v, 8);
  }
  for (; i < len; ++i) dst[i] = src[i] ^ mask[i & 3];
}

void encode_client_frame(uint8_t opcode, const uint8_t* payload, size_t len, const uint8_t mask[4],
                         std::vector<uint8_t>& out) {
  out.resize(client_frame_size(len));
  uint8_t* p = out.data();
  *p++ = static_cast<uint8_t>(0x80 | (opcode & 0x0F));
  if (len < 126) {
    *p++ = static_cast<uint8_t>(0x80 | len);
  } else if (len <= 0xFFFF) {
    *p++ = 0x80 | 126;
    *p++ = static_cast<uint8_t>(len >> 8);
    *p++ = static_cast<uint8_t>(len);
  } else {
    *p++ = 0x80 | 127;
    const uint64_t l = len;
    for (int i = 7; i >= 0; --i) *p++ = static_cast<uint8_t>(l >> (8 * i));
  }
  std::memcpy(p, mask, 4);
  p += 4;
  if (len) mask_bytes(p, payload, len, mask);
}

bool parse_close_payload(const uint8_t* payload, size_t len, uint16_t& code, std::string& reason) {
  code = 0;
  reason.clear();
  if (len == 0) return true;
  if (len == 1) return false;
  code = static_cast<uint16_t>((payload[0] << 8) | payload[1]);
  reason.assign(reinterpret_cast<const char*>(payload + 2), len - 2);
  return true;
}

bool close_code_valid(uint16_t code) {
  if (code >= 3000 && code <= 4999) return true;
  if (code < 1000 || code > 1014) return false;
  return code != 1004 && code != 1005 && code != 1006;
}

std::string printable(std::string_view text, size_t max) {
  std::string out;
  out.reserve(std::min(text.size(), max));
  for (char c : text) {
    if (out.size() >= max) break;
    out += (c >= 0x20 && c < 0x7f) ? c : '?';
  }
  return out;
}

const std::string* HttpResponse::get(std::string_view name) const {
  for (const auto& h : headers)
    if (iequals(h.first, name)) return &h.second;
  return nullptr;
}

size_t HttpResponse::count(std::string_view name) const {
  size_t n = 0;
  for (const auto& h : headers)
    if (iequals(h.first, name)) ++n;
  return n;
}

bool HttpResponse::has_token(std::string_view name, std::string_view token) const {
  bool found = false;
  for (const auto& h : headers) {
    if (!iequals(h.first, name)) continue;
    for_each_item(h.second, [&](std::string_view item) {
      if (iequals(item, token)) found = true;
      return !found;
    });
    if (found) return true;
  }
  return false;
}

size_t find_header_end(std::string_view buf, size_t from) {
  for (size_t i = from; i < buf.size(); ++i) {
    if (buf[i] != '\n') continue;
    if (i + 1 < buf.size() && buf[i + 1] == '\n') return i + 2;
    if (i + 2 < buf.size() && buf[i + 1] == '\r' && buf[i + 2] == '\n') return i + 3;
  }
  return 0;
}

bool parse_response(std::string_view head, HttpResponse& out, std::string& error) {
  constexpr size_t kMaxHeaders = 100;
  out = HttpResponse{};
  bool first = true;
  while (!head.empty()) {
    const size_t nl = head.find('\n');
    std::string_view line = head.substr(0, nl);
    head = nl == std::string_view::npos ? std::string_view() : head.substr(nl + 1);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (first) {
      first = false;
      // "HTTP/1.1 101 Switching Protocols"
      if (line.size() < 12 || line.compare(0, 7, "HTTP/1.") != 0 || line[8] != ' ') {
        error = "not an HTTP/1.x response";
        return false;
      }
      int status = 0;
      for (size_t i = 9; i < 12; ++i) {
        if (line[i] < '0' || line[i] > '9') {
          error = "malformed HTTP status line";
          return false;
        }
        status = status * 10 + (line[i] - '0');
      }
      if (line.size() > 12 && line[12] != ' ') {
        error = "malformed HTTP status line";
        return false;
      }
      out.status = status;
      out.reason = printable(trim(line.size() > 12 ? line.substr(13) : std::string_view()), 64);
      continue;
    }
    if (line.empty()) break;  // the blank line that ends the header block
    if (line.front() == ' ' || line.front() == '\t') {
      // Obsolete line folding: continues the previous header's value.
      if (!out.headers.empty()) {
        const std::string_view more = trim(line);
        if (!more.empty()) {
          if (!out.headers.back().second.empty()) out.headers.back().second += ' ';
          out.headers.back().second += std::string(more);
        }
      }
      continue;
    }
    const size_t colon = line.find(':');
    if (colon == std::string_view::npos || colon == 0 || !is_token(line.substr(0, colon))) continue;  // tolerate junk lines
    if (out.headers.size() >= kMaxHeaders) {
      error = "too many HTTP headers";
      return false;
    }
    out.headers.emplace_back(std::string(line.substr(0, colon)), std::string(trim(line.substr(colon + 1))));
  }
  if (first) {
    error = "empty HTTP response";
    return false;
  }
  return true;
}

std::string check_upgrade(const HttpResponse& r, std::string_view expected_accept,
                          std::string_view offered_subprotocols) {
  if (r.status != 101) {
    std::string why = "handshake rejected: HTTP " + std::to_string(r.status);
    if (!r.reason.empty()) why += " " + r.reason;
    return why;
  }
  if (!r.has_token("Upgrade", "websocket")) return "handshake failed: no Upgrade: websocket in the response";
  if (!r.has_token("Connection", "upgrade")) return "handshake failed: no Connection: upgrade in the response";
  const std::string* accept = r.get("Sec-WebSocket-Accept");
  if (!accept) return "handshake failed: no Sec-WebSocket-Accept in the response";
  if (r.count("Sec-WebSocket-Accept") != 1 || *accept != expected_accept)
    return "handshake failed: wrong Sec-WebSocket-Accept";
  if (const std::string* ext = r.get("Sec-WebSocket-Extensions"); ext && !ext->empty())
    return "handshake failed: the server chose an extension the client did not offer";
  if (const std::string* proto = r.get("Sec-WebSocket-Protocol"); proto && !proto->empty()) {
    bool offered = false;
    for_each_item(offered_subprotocols, [&](std::string_view item) {
      if (!item.empty() && item == *proto) offered = true;
      return !offered;
    });
    if (!offered || r.count("Sec-WebSocket-Protocol") != 1)
      return "handshake failed: the server chose a subprotocol the client did not offer";
  }
  return {};
}

std::string FrameReader::take_text() {
  std::string s;
  s.swap(text_);
  return s;
}

std::vector<uint8_t> FrameReader::take_binary() {
  std::vector<uint8_t> v;
  v.swap(binary_);
  return v;
}

size_t FrameReader::fail(uint16_t code, std::string what, size_t used, Event& ev) {
  dead_ = true;
  err_code_ = code;
  err_ = std::move(what);
  text_ = std::string();
  binary_ = std::vector<uint8_t>();
  ev = Event::Error;
  return used;
}

size_t FrameReader::consume(const uint8_t* data, size_t len, Event& ev) {
  ev = Event::None;
  if (dead_) {
    ev = Event::Error;
    return len;
  }
  size_t used = 0;
  while (used < len) {
    if (!in_payload_) {
      const size_t take = std::min(hdr_need_ - hdr_have_, len - used);
      std::memcpy(hdr_ + hdr_have_, data + used, take);
      hdr_have_ += take;
      used += take;
      if (hdr_have_ < hdr_need_) return used;
      if (hdr_need_ == 2) {
        const uint8_t b0 = hdr_[0], b1 = hdr_[1];
        if (b0 & 0x70) return fail(1002, "protocol error: reserved bits set", used, ev);
        if (b1 & 0x80) return fail(1002, "protocol error: masked frame from the server", used, ev);
        const uint8_t len7 = b1 & 0x7F;
        hdr_need_ = len7 == 126 ? 4 : len7 == 127 ? 10 : 2;
        if (hdr_have_ < hdr_need_) continue;
      }
      // Header complete.
      fin_ = (hdr_[0] & 0x80) != 0;
      op_ = hdr_[0] & 0x0F;
      const uint8_t len7 = hdr_[1] & 0x7F;
      uint64_t plen = len7;
      if (len7 == 126) {
        plen = (uint64_t(hdr_[2]) << 8) | hdr_[3];
      } else if (len7 == 127) {
        plen = 0;
        for (int i = 2; i < 10; ++i) plen = (plen << 8) | hdr_[i];
        if (plen >> 63) return fail(1002, "protocol error: frame length out of range", used, ev);
      }
      hdr_have_ = 0;
      hdr_need_ = 2;
      if (op_ & 0x08) {
        if (op_ != kOpClose && op_ != kOpPing && op_ != kOpPong)
          return fail(1002, "protocol error: unknown control opcode " + std::to_string(op_), used, ev);
        if (!fin_) return fail(1002, "protocol error: fragmented control frame", used, ev);
        if (plen > 125) return fail(1002, "protocol error: control frame longer than 125 bytes", used, ev);
        ctrl_len_ = 0;
      } else {
        if (op_ == kOpContinuation) {
          if (!msg_op_) return fail(1002, "protocol error: continuation frame without a message", used, ev);
        } else if (op_ == kOpText || op_ == kOpBinary) {
          if (msg_op_) return fail(1002, "protocol error: new message inside a fragmented one", used, ev);
          msg_op_ = op_;
          text_.clear();
          binary_.clear();
        } else {
          return fail(1002, "protocol error: unknown data opcode " + std::to_string(op_), used, ev);
        }
        const size_t have = pending();
        if (plen > max_message_ || have + plen > max_message_)
          return fail(1009, "message too big: more than " + std::to_string(max_message_) + " bytes", used, ev);
        // A single-frame message gets its exact size; fragments grow geometrically
        // (both stay under max_message_).
        const size_t want = have + static_cast<size_t>(plen);
        if (msg_op_ == kOpText) {
          if (text_.capacity() < want)
            text_.reserve(fin_ ? want : std::min(max_message_, std::max(want, text_.capacity() * 2)));
        } else {
          if (binary_.capacity() < want)
            binary_.reserve(fin_ ? want : std::min(max_message_, std::max(want, binary_.capacity() * 2)));
        }
      }
      left_ = plen;
      in_payload_ = true;
    } else {
      const size_t take = static_cast<size_t>(std::min<uint64_t>(left_, len - used));
      if (op_ & 0x08) {
        std::memcpy(ctrl_ + ctrl_len_, data + used, take);
        ctrl_len_ += take;
      } else if (msg_op_ == kOpText) {
        text_.append(reinterpret_cast<const char*>(data + used), take);
      } else {
        binary_.insert(binary_.end(), data + used, data + used + take);
      }
      used += take;
      left_ -= take;
    }
    if (in_payload_ && left_ == 0) {
      in_payload_ = false;
      if (op_ & 0x08) {
        ev = op_ == kOpClose ? Event::Close : op_ == kOpPing ? Event::Ping : Event::Pong;
        return used;
      }
      if (fin_) {
        ev = msg_op_ == kOpText ? Event::Text : Event::Binary;
        msg_op_ = 0;
        return used;
      }
    }
  }
  return used;
}

}  // namespace cz::net::detail
