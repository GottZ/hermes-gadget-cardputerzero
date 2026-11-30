// Infrared for Hermes: the `ir.send` and `ir.learn` device actions, and an
// optional passive receiver that reports every NEC code it decodes.
//
// - ir.send runs on the app thread and returns when the code has gone out (an
//   NEC frame takes ~70 ms; five repeat frames ~600 ms; raw sequences at most 1 s).
// - ir.learn answers at once ({listening: true, until_s}) and listens on the
//   IR thread for up to 15 s; the outcome reaches set_on_learned's callback,
//   which the port sends to Hermes as the `ir.learned` event (LearnResult::to_json).
// - Passive mode (off by default) calls set_on_code's callback for each decoded
//   NEC code, rate limited; learning takes precedence while it runs.
// Callbacks run on the IR thread: hand them to the app thread.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "hg/app.hpp"
#include "hg/json.hpp"
#include "periph/common.hpp"
#include "periph/ir_codec.hpp"
#include "periph/lirc_io.hpp"

namespace cz::periph {

struct IrServiceConfig {
  uint32_t duty_pct = ir::kDefaultDutyPct;
  uint32_t learn_default_s = 10;
  uint32_t learn_max_s = 15;
  // A space this long, a timeout report, or no edge for quiet_end_ms ends a received burst.
  uint32_t end_gap_us = 120000;
  uint32_t quiet_end_ms = 150;
  // Bursts shorter than this are noise (or a lone NEC repeat frame) to learning.
  size_t learn_min_pulses = 7;
  bool passive = false;
  uint32_t passive_min_interval_ms = 200;
  uint32_t passive_same_code_ms = 600;
  // After a receiver failure in passive mode, try again this much later.
  uint32_t passive_retry_ms = 5000;
  LogFn log;
};

struct IrCode {
  std::string protocol;  // "nec" or "nec32"
  uint16_t address = 0;
  uint8_t command = 0;
  bool extended = false;
  uint32_t raw = 0;
  hg::json::Value to_json() const;
};

struct LearnResult {
  bool received = false;
  std::vector<uint32_t> pulses;   // replayable with ir.send {pulses}
  std::optional<IrCode> code;     // when the burst starts with an NEC frame
  int repeat_frames = 0;          // NEC repeat frames that followed it
  std::string error;              // why nothing was learned
  // {received, pulses, carrier_hz, protocol, address, command, extended, code, repeats}
  // or {received: false, error}.
  hg::json::Value to_json() const;
};

class IrService {
 public:
  using LearnedFn = std::function<void(const LearnResult&)>;
  using CodeFn = std::function<void(const IrCode&)>;

  explicit IrService(LircIo& io, IrServiceConfig cfg = {});
  ~IrService();
  IrService(const IrService&) = delete;
  IrService& operator=(const IrService&) = delete;

  void set_on_learned(LearnedFn fn);
  void set_on_code(CodeFn fn);

  hg::Action make_send_action();
  hg::Action make_learn_action();
  // The action handlers themselves (the actions call these).
  bool handle_send(const hg::json::Value& args, hg::json::Value& result, std::string& error);
  bool handle_learn(const hg::json::Value& args, hg::json::Value& result, std::string& error);

  bool send_nec(uint16_t address, uint8_t command, int repeats, std::string& error);
  bool send_nec32(uint32_t raw, int repeats, std::string& error);
  bool send_raw(const std::vector<uint32_t>& pulses, uint32_t carrier_hz, std::string& error);

  // Starts (or restarts) a learning window of `seconds` (clamped to 1..learn_max_s).
  bool start_learning(uint32_t seconds, std::string& error);
  bool learning() const;
  void set_passive(bool on);
  bool passive() const;
  // Ends the IR thread; the actions still answer (learning then fails).
  void stop();

 private:
  void ensure_thread();
  void run();
  void on_burst(std::vector<uint32_t> pulses);
  void finish_learning(LearnResult r);
  bool transmit(const std::vector<uint32_t>& pulses, uint32_t carrier_hz, std::string& error);
  void log(hg::LogLevel level, const std::string& msg) const;

  LircIo& io_;
  IrServiceConfig cfg_;
  mutable std::mutex mu_;
  std::condition_variable cv_;
  std::thread thread_;
  bool quit_ = false;
  bool learning_ = false;
  uint64_t learn_deadline_ms_ = 0;
  uint32_t learn_seconds_ = 0;
  bool passive_ = false;
  LearnedFn on_learned_;
  CodeFn on_code_;
  // Passive rate limiting (IR thread only).
  uint64_t last_code_ms_ = 0;
  uint32_t last_code_raw_ = 0;
  bool have_last_code_ = false;
};

}  // namespace cz::periph
