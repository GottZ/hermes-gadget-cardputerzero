// LIRC character devices: the IR transmitter (gpio-ir-tx) and receiver
// (gpio_ir_recv). Their /dev/lircN numbers are not fixed, so each is found
// through /sys/class/rc/rcN: its `uevent` names the driver (DRV_NAME) and its
// lircM subdirectory names the node.
//
// LircIo is the seam between the IR logic and the kernel: LinuxLircIo talks to
// the devices, tests use a fake. send() and the rx_* calls may run on different
// threads at the same time (they use separate devices).
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "periph/common.hpp"

namespace cz::periph {

class LircIo {
 public:
  virtual ~LircIo() = default;
  virtual bool can_send() const = 0;
  virtual bool can_receive() const = 0;
  // One transmission: an odd count of µs durations (pulse first), at most
  // ir::kMaxWriteUs in all. Returns once the signal has gone out.
  virtual bool send(const std::vector<uint32_t>& pulses, uint32_t carrier_hz, uint32_t duty_pct,
                    std::string& error) = 0;
  // The receiver in MODE2 (linux/lirc.h: LIRC_MODE2_PULSE/SPACE/TIMEOUT values).
  virtual bool rx_open(std::string& error) = 0;
  // Up to `max` values, waiting at most wait_ms for the first: the count, 0 when
  // none came in time, -1 when the device failed.
  virtual int rx_read(uint32_t* out, size_t max, int wait_ms) = 0;
  virtual void rx_close() = 0;
};

// The /dev/lircN of the rc device whose driver is `driver`; empty when none.
std::string find_lirc_device(std::string_view root, std::string_view driver);

struct LircConfig {
  std::string root = "/";
  std::string tx_driver = "gpio-ir-tx";
  std::string rx_driver = "gpio_ir_recv";
  // Override the lookup with a node path.
  std::string tx_device, rx_device;
  // LIRC_SET_REC_TIMEOUT for learning, in µs; 0 leaves the driver's own value
  // (the kernel's rc-6 decoder shares the device, so the default changes nothing).
  // A set value is put back when the receiver closes.
  uint32_t rx_timeout_us = 0;
  LogFn log;
};

class LinuxLircIo final : public LircIo {
 public:
  explicit LinuxLircIo(LircConfig cfg = {});
  ~LinuxLircIo() override;

  bool can_send() const override { return !tx_path_.empty(); }
  bool can_receive() const override { return !rx_path_.empty(); }
  const std::string& tx_path() const { return tx_path_; }
  const std::string& rx_path() const { return rx_path_; }

  bool send(const std::vector<uint32_t>& pulses, uint32_t carrier_hz, uint32_t duty_pct,
            std::string& error) override;
  bool rx_open(std::string& error) override;
  int rx_read(uint32_t* out, size_t max, int wait_ms) override;
  void rx_close() override;

 private:
  LircConfig cfg_;
  std::string tx_path_, rx_path_;
  std::mutex tx_mu_;
  int rx_fd_ = -1;
  uint32_t rx_prev_timeout_ = 0;
  bool rx_timeout_changed_ = false;
  bool carrier_warned_ = false;
};

}  // namespace cz::periph
