// WebSocket client transport (RFC 6455, ws:// and wss://) for the native Linux
// port: implements hg::Transport on its own I/O thread.
//
// Threading: connect() and close() belong to one thread (the app thread);
// send_*(), generation(), take_lost() and stats() may be called from any thread,
// including from inside a callback. None of them blocks on the network:
// connect() and close() hand a command to the I/O thread, send_*() copy the
// message into a bounded queue. Every callback runs on the I/O thread.
//
// Generations: generation() counts up on every connect() and every close().
// Read it right after connect() to learn the generation of that connection;
// every callback carries the generation of the connection it is about.
//
// Callback guarantees, per connect():
//   - on_open at most once, only after a 101 response with a correct
//     Sec-WebSocket-Accept (and, for wss://, a verified certificate);
//   - on_text/on_binary only between on_open and on_closed;
//   - exactly one on_closed, always, also after close() or a newer connect()
//     (reason "closed by client" / "superseded by a new connect()"). Such late
//     closes carry the old generation: compare with generation() and drop them.
//   The destructor delivers no callbacks; it waits for a callback in progress.
//   Do not destroy the transport from inside one of its callbacks.
//
// Text frames are handed on as they arrive: their UTF-8 is not validated (the
// core parses the JSON and copes with bad bytes; closing the session over one
// would lose a recording for nothing). Logs and close reasons carry host:port
// only, never the URL's path or query, and never message content.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "hg/hal.hpp"

namespace cz::net {

struct WsCallbacks {  // all on the transport's I/O thread, with the connection's generation
  std::function<void(uint32_t gen)> on_open;
  std::function<void(uint32_t gen, std::string text)> on_text;
  std::function<void(uint32_t gen, std::vector<uint8_t> data)> on_binary;
  std::function<void(uint32_t gen, std::string reason)> on_closed;
  std::function<void(hg::LogLevel, std::string)> log;
};

struct WsOptions {
  // Queued outgoing bytes (frames plus a small per-message overhead). Binary
  // messages may fill only 7/8 of it, so a control message such as audio.end
  // still fits when microphone audio has filled the queue on a slow uplink.
  size_t max_queue_bytes = 2u << 20;
  // Largest incoming message (after reassembly); a larger one closes with 1009.
  size_t max_message_bytes = 4u << 20;
  // DNS, TCP connect (all addresses), TLS and the HTTP upgrade together; <= 0: 10000.
  int connect_timeout_ms = 10000;
  // PEM file with the CA certificate(s) to trust instead of the system store.
  std::string ca_file;
  // false only as an explicit opt-out: no certificate or host name check.
  bool tls_verify = true;
  std::string user_agent = "hermes-gadget-cardputerzero";
};

class WsTransport final : public hg::Transport {
 public:
  explicit WsTransport(WsCallbacks cb, WsOptions opt = {});
  ~WsTransport() override;  // ends cleanly (close frame best effort, bounded) and joins the I/O thread
  WsTransport(const WsTransport&) = delete;
  WsTransport& operator=(const WsTransport&) = delete;

  void connect(const std::string& url, const std::string& subprotocol) override;  // asynchronous
  // Non-blocking: copies into the queue. False when the current connection is
  // not open or the queue has no room.
  bool send_text(std::string_view text) override;
  bool send_binary(const uint8_t* data, size_t len) override;
  // Leaves the current connection (close frame 1000 best effort).
  void close() override;
  uint32_t generation() const;  // atomic; counts up on connect() and close()
  // True once when the current connection was lost (its on_closed was delivered
  // while it was still current). A backup for an app loop that may drop events
  // (as hg::ws::Generations::take_lost does on the ESP32 port).
  bool take_lost();

  struct Stats {
    uint64_t bytes_out, bytes_in;        // WebSocket bytes after the upgrade (frame headers included, TLS excluded)
    uint64_t messages_out, messages_in;  // complete data messages written / delivered
    uint64_t refused;                    // send_*() turned away for want of queue room
    size_t queue_peak;                   // most bytes the queue held (as charged against max_queue_bytes)
  };
  Stats stats() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace cz::net
