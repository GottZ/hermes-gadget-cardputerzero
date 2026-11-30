// The parts of a RFC 6455 WebSocket client that need no sockets: URL parsing,
// the opening handshake (Sec-WebSocket-Key/Accept, response checks), client
// frame encoding and an incremental reader for server frames. ws_transport.cpp
// drives these; the tests exercise them directly.
//
// Nothing here logs or keeps message content beyond what the caller hands out.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cz::net::detail {

constexpr uint8_t kOpContinuation = 0x0;
constexpr uint8_t kOpText = 0x1;
constexpr uint8_t kOpBinary = 0x2;
constexpr uint8_t kOpClose = 0x8;
constexpr uint8_t kOpPing = 0x9;
constexpr uint8_t kOpPong = 0xA;

// A parsed ws:// or wss:// URL.
struct WsUrl {
  bool tls = false;
  std::string host;         // for getaddrinfo, SNI and the certificate check: no brackets, zone as "%eth0"
  bool host_is_ip = false;  // an IPv4 or IPv6 literal (no SNI, IP check instead of a name check)
  bool host_is_v6 = false;
  uint16_t port = 0;
  std::string host_header;  // the Host header: "example.org", "[::1]:8765"
  std::string target;       // request target: path and query, always starts with '/'
  // "host:port" ("[::1]:8765") for logs and close reasons. Never the path or query,
  // which may carry a token.
  std::string endpoint() const;
};

// False with a short reason in `error` (which never repeats the URL).
bool parse_url(std::string_view url, WsUrl& out, std::string& error);

// Subprotocols as offered in Sec-WebSocket-Protocol: one or more comma-separated tokens.
bool valid_subprotocol_list(std::string_view list);
// A header value without CR, LF or other control characters.
bool valid_header_value(std::string_view value);

void sha1(const uint8_t* data, size_t len, uint8_t out[20]);
std::string base64(const uint8_t* data, size_t len);
// Sec-WebSocket-Accept for a Sec-WebSocket-Key (RFC 6455 section 4.2.2).
std::string accept_key(std::string_view client_key);

// Client frames are always masked and never fragmented.
size_t client_frame_size(size_t payload_len);
// Replaces `out` with one complete frame (FIN set) carrying `payload` masked with `mask`.
void encode_client_frame(uint8_t opcode, const uint8_t* payload, size_t len, const uint8_t mask[4],
                         std::vector<uint8_t>& out);
// dst[i] = src[i] ^ mask[i % 4]; dst may equal src.
void mask_bytes(uint8_t* dst, const uint8_t* src, size_t len, const uint8_t mask[4]);

// Close frames: a 2-byte big-endian status code and an optional UTF-8 reason.
// False for a 1-byte payload (a protocol error). An empty payload gives code 0.
bool parse_close_payload(const uint8_t* payload, size_t len, uint16_t& code, std::string& reason);
// A code a peer may send in a close frame (RFC 6455 section 7.4).
bool close_code_valid(uint16_t code);
// Printable ASCII only (others become '?'), at most `max` bytes: for reasons that
// end up in logs.
std::string printable(std::string_view text, size_t max);

// The HTTP response to the upgrade request.
struct HttpResponse {
  int status = 0;
  std::string reason;
  std::vector<std::pair<std::string, std::string>> headers;  // names as sent, values trimmed
  // The first header with this name (case-insensitive), or nullptr.
  const std::string* get(std::string_view name) const;
  size_t count(std::string_view name) const;
  // Whether any header with this name lists `token` (comma-separated, case-insensitive).
  bool has_token(std::string_view name, std::string_view token) const;
};

// Offset just past the blank line that ends the header block, or 0 while it is
// incomplete. Accepts CRLF and bare LF line ends. `from` is where to resume scanning.
size_t find_header_end(std::string_view buf, size_t from = 0);
// Parses a complete header block (status line and header lines).
bool parse_response(std::string_view head, HttpResponse& out, std::string& error);
// Empty when the response completes the upgrade, else why it doesn't (a close reason).
std::string check_upgrade(const HttpResponse& r, std::string_view expected_accept,
                          std::string_view offered_subprotocols);

// Incremental reader for the frames a server sends: feed it whatever arrived and
// it stops at each complete message, control frame or error. Fragmented messages
// are reassembled; a message never grows past `max_message` bytes (it fails with
// 1009 as soon as a frame header announces more).
class FrameReader {
 public:
  enum class Event { None, Text, Binary, Ping, Pong, Close, Error };

  explicit FrameReader(size_t max_message) : max_message_(max_message) {}

  // Consumes bytes up to and including the end of the next event; returns how many.
  // `ev` is None when all of `len` went into an unfinished frame. After Error the
  // reader is spent.
  size_t consume(const uint8_t* data, size_t len, Event& ev);

  // After Text or Binary: the message, moved out.
  std::string take_text();
  std::vector<uint8_t> take_binary();
  // After Ping, Pong or Close: the control frame's payload (at most 125 bytes).
  const uint8_t* control() const { return ctrl_; }
  size_t control_size() const { return ctrl_len_; }
  // After Error: the close code to send (1002 or 1009) and what went wrong.
  uint16_t error_code() const { return err_code_; }
  const std::string& error() const { return err_; }
  // Bytes of the message being reassembled.
  size_t pending() const { return msg_op_ == kOpText ? text_.size() : binary_.size(); }

 private:
  size_t fail(uint16_t code, std::string what, size_t used, Event& ev);

  size_t max_message_;
  uint8_t hdr_[10] = {};
  size_t hdr_have_ = 0, hdr_need_ = 2;
  bool in_payload_ = false;
  uint8_t op_ = 0;  // opcode of the frame being read
  bool fin_ = false;
  uint64_t left_ = 0;   // payload bytes of the current frame still to come
  uint8_t msg_op_ = 0;  // kOpText or kOpBinary while a message is open, else 0
  std::string text_;
  std::vector<uint8_t> binary_;
  uint8_t ctrl_[125] = {};
  size_t ctrl_len_ = 0;
  bool dead_ = false;
  uint16_t err_code_ = 0;
  std::string err_;
};

}  // namespace cz::net::detail
