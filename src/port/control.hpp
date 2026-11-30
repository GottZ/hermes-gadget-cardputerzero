// The local control socket: <state dir>/control.sock (the directory is 0700,
// the socket 0600), one text command per connection, one reply line back.
// It is how scripts, the end-to-end tests and an SSH session drive the app
// without the keyboard: the same commands the SDK simulator's scripts know
// (status, console, text, press/release/tap, screenshot ...) plus key
// injection through the real key router. It runs no shell commands and
// cannot read or change the device identity.
#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <thread>

#include "main_loop.hpp"

namespace cz {

class ControlSocket {
 public:
  // `handle` runs on the app thread (through `loop`) and returns the reply.
  using Handler = std::function<std::string(const std::string& line)>;
  ControlSocket(MainLoop& loop, Handler handle) : loop_(loop), handle_(std::move(handle)) {}
  ~ControlSocket() { stop(); }
  bool start(const std::string& path, std::string* error = nullptr);
  void stop();

 private:
  void run();
  MainLoop& loop_;
  Handler handle_;
  std::string path_;
  int fd_ = -1;
  int wake_[2] = {-1, -1};
  std::thread thread_;
  std::atomic<bool> stop_{false};
};

// Client side, for tools: sends one line, returns the reply (empty on failure).
std::string control_request(const std::string& path, const std::string& line, int timeout_ms = 10000);

}  // namespace cz
