// An in-memory LircIo: records every transmission and plays MODE2 values the
// test queues to the receiver side.
#pragma once

#include <linux/lirc.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "periph/lirc_io.hpp"

class FakeLircIo final : public cz::periph::LircIo {
 public:
  struct Sent {
    std::vector<uint32_t> pulses;
    uint32_t carrier_hz;
    uint32_t duty_pct;
  };

  bool tx = true, rx = true;
  bool fail_open = false;

  bool can_send() const override { return tx; }
  bool can_receive() const override { return rx; }

  bool send(const std::vector<uint32_t>& pulses, uint32_t carrier_hz, uint32_t duty_pct, std::string& error) override {
    std::lock_guard<std::mutex> lock(mu_);
    if (pulses.size() % 2 == 0) {
      error = "even";
      return false;
    }
    sent_.push_back({pulses, carrier_hz, duty_pct});
    return true;
  }

  bool rx_open(std::string& error) override {
    std::lock_guard<std::mutex> lock(mu_);
    if (fail_open) {
      error = "fake receiver refused";
      return false;
    }
    open_ = true;
    ++opens_;
    return true;
  }

  int rx_read(uint32_t* out, size_t max, int wait_ms) override {
    std::unique_lock<std::mutex> lock(mu_);
    if (!open_) return -1;
    cv_.wait_for(lock, std::chrono::milliseconds(wait_ms), [&] { return !queue_.empty(); });
    size_t n = 0;
    while (n < max && !queue_.empty()) {
      out[n++] = queue_.front();
      queue_.pop_front();
    }
    return static_cast<int>(n);
  }

  void rx_close() override {
    std::lock_guard<std::mutex> lock(mu_);
    open_ = false;
  }

  // Queues a pulse sequence as MODE2 values (pulse/space flags), then a timeout report.
  void inject(const std::vector<uint32_t>& pulses, bool timeout = true) {
    {
      std::lock_guard<std::mutex> lock(mu_);
      queue_.push_back(LIRC_SPACE(50000));  // the idle space before a burst
      for (size_t i = 0; i < pulses.size(); ++i)
        queue_.push_back(i % 2 == 0 ? LIRC_PULSE(pulses[i]) : LIRC_SPACE(pulses[i]));
      if (timeout) queue_.push_back(LIRC_TIMEOUT(125000));
    }
    cv_.notify_all();
  }

  std::vector<Sent> sent() const {
    std::lock_guard<std::mutex> lock(mu_);
    return sent_;
  }
  bool is_open() const {
    std::lock_guard<std::mutex> lock(mu_);
    return open_;
  }
  int opens() const {
    std::lock_guard<std::mutex> lock(mu_);
    return opens_;
  }

 private:
  mutable std::mutex mu_;
  std::condition_variable cv_;
  std::deque<uint32_t> queue_;
  std::vector<Sent> sent_;
  bool open_ = false;
  int opens_ = 0;
};
