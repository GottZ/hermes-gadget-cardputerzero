// The setup screen's connection test: a second WebSocket (the app's own
// connection is left alone) that opens the gadget endpoint, says hello the way
// the core does, and waits for the hub's challenge. Results come back on the
// app thread.
#pragma once

#include <memory>
#include <string>

#include "net/ws_transport.hpp"
#include "port/main_loop.hpp"
#include "port/setup.hpp"

namespace czd {

class WsProbe final : public cz::ConnectionProbe {
 public:
  WsProbe(cz::MainLoop& loop, std::function<std::string()> device_id, std::function<uint32_t()> now)
      : loop_(loop), device_id_(std::move(device_id)), now_(std::move(now)) {}
  ~WsProbe() override { cancel(); }
  void start(const std::string& url, const std::string& token, Done done) override;
  void cancel() override;
  // Call from the main loop: ends a test that got no answer in time.
  void tick();

  static constexpr uint32_t kTimeoutMs = 12000;

 private:
  void finish(bool ok, std::string message);
  cz::MainLoop& loop_;
  std::function<std::string()> device_id_;
  std::function<uint32_t()> now_;
  std::unique_ptr<cz::net::WsTransport> ws_;
  Done done_;
  std::string token_;
  uint32_t started_ = 0, gen_ = 0;
  bool active_ = false;
};

}  // namespace czd
