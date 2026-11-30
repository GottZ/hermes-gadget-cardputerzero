// hg::System for Linux: monotonic clocks, the kernel's random source, local
// time from the OS clock (the CardputerZero keeps it in its RX8130CE RTC and
// syncs it over the network), and a log that goes to stderr and to a bounded
// in-memory ring the `diag` report reads (no conversation content is logged
// by the core or by this port).
#pragma once

#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>

#include "hg/hal.hpp"

namespace cz {

class LinuxSystem final : public hg::System {
 public:
  LinuxSystem();
  uint32_t now_ms() override;
  uint64_t now_us() override;
  void random_bytes(uint8_t* out, size_t len) override;
  void log(hg::LogLevel level, std::string_view message) override;
  void set_dozing(bool dozing) override { dozing_ = dozing; }
  bool wall_time(hg::WallTime& out) override;

  // Thread-safe log entry point for driver threads (tag prefixes the line).
  void log_from(hg::LogLevel level, std::string_view tag, std::string_view message);
  // The newest log lines, oldest first, at most max_bytes (cut at a line start).
  std::string recent_log(size_t max_bytes = 16 * 1024) const;
  void set_min_level(hg::LogLevel level) { min_level_ = level; }
  // Also append every line to this file (nullptr: stop). The caller owns it.
  void set_mirror(std::FILE* f) {
    std::lock_guard<std::mutex> lock(mu_);
    mirror_ = f;
  }
  bool dozing() const { return dozing_; }

  // Tests: pin the wall clock (seconds since the epoch, local time zone); 0 follows the OS.
  void pin_wall_clock(int64_t epoch_s) { pinned_epoch_ = epoch_s; }

  // The OS clock counts as set from this year on (an unset RTC boots in 1970 or 2000).
  static constexpr int kFirstValidYear = 2025;

 private:
  uint64_t start_us_;
  bool dozing_ = false;
  hg::LogLevel min_level_ = hg::LogLevel::Info;
  int64_t pinned_epoch_ = 0;
  mutable std::mutex mu_;
  std::deque<std::string> ring_;
  size_t ring_bytes_ = 0;
  std::FILE* mirror_ = nullptr;
  static constexpr size_t kRingBytes = 32 * 1024;
};

}  // namespace cz
