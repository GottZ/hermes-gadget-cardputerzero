#include "periph/ir_service.hpp"

#include <chrono>
#include <cmath>
#include <utility>

namespace cz::periph {

namespace {

// A whole JSON number in [lo, hi].
bool get_uint(const hg::json::Value& v, double lo, double hi, uint64_t& out) {
  if (!v.is_number()) return false;
  const double d = v.as_number();
  if (!std::isfinite(d) || std::floor(d) != d || d < lo || d > hi) return false;
  out = static_cast<uint64_t>(d);
  return true;
}

IrCode code_from(const ir::NecFrame& f) {
  IrCode c;
  c.raw = f.raw;
  if (f.command_checked) {
    c.protocol = "nec";
    c.address = f.address;
    c.command = f.command;
    c.extended = f.extended;
  } else {
    c.protocol = "nec32";
  }
  return c;
}

constexpr const char* kSendSchema = R"({
  "type": "object",
  "properties": {
    "protocol": {"type": "string", "enum": ["nec", "nec32"],
                 "description": "nec: address + command. nec32: code, the 32-bit frame as ir.learn reported it."},
    "address": {"type": "integer", "minimum": 0, "maximum": 65535,
                "description": "NEC address: 0-255 standard NEC, 256-65535 extended NEC."},
    "command": {"type": "integer", "minimum": 0, "maximum": 255, "description": "NEC command byte."},
    "code": {"type": "integer", "minimum": 0, "maximum": 4294967295, "description": "nec32 frame."},
    "repeats": {"type": "integer", "minimum": 0, "maximum": 5,
                "description": "NEC repeat frames after the code, as while a button is held (default 0)."},
    "pulses": {"type": "array", "items": {"type": "integer", "minimum": 1, "maximum": 200000}, "maxItems": 511,
               "description": "Raw signal instead of a protocol: microseconds, alternating on and off, starting and ending with on."},
    "carrier_hz": {"type": "integer", "minimum": 20000, "maximum": 60000,
                   "description": "Carrier for pulses (default 38000)."}
  }
})";

constexpr const char* kLearnSchema = R"({
  "type": "object",
  "properties": {
    "seconds": {"type": "integer", "minimum": 1, "maximum": 15,
                "description": "How long to listen (default 10)."}
  }
})";

}  // namespace

hg::json::Value IrCode::to_json() const {
  hg::json::Value v = hg::json::Value::object();
  v.set("protocol", protocol);
  if (protocol == "nec") {
    v.set("address", static_cast<unsigned>(address));
    v.set("command", static_cast<unsigned>(command));
    v.set("extended", extended);
  }
  v.set("code", static_cast<unsigned long long>(raw));
  return v;
}

hg::json::Value LearnResult::to_json() const {
  hg::json::Value v = hg::json::Value::object();
  v.set("received", received);
  if (!received) {
    v.set("error", error);
    return v;
  }
  hg::json::Value arr = hg::json::Value::array();
  for (uint32_t p : pulses) arr.push(static_cast<unsigned>(p));
  v.set("pulses", std::move(arr));
  // The receiver demodulates: the carrier is not measured. 38 kHz fits most remotes.
  v.set("carrier_hz", static_cast<unsigned>(ir::kNecCarrierHz));
  if (code) {
    const hg::json::Value fields = code->to_json();
    for (const auto& m : fields.members()) v.set(m.first, m.second);
    v.set("repeats", repeat_frames);
  }
  return v;
}

IrService::IrService(LircIo& io, IrServiceConfig cfg) : io_(io), cfg_(std::move(cfg)) {
  if (cfg_.learn_max_s == 0) cfg_.learn_max_s = 15;
  if (cfg_.learn_default_s == 0 || cfg_.learn_default_s > cfg_.learn_max_s) cfg_.learn_default_s = cfg_.learn_max_s;
  if (cfg_.passive) set_passive(true);
}

IrService::~IrService() { stop(); }

void IrService::log(hg::LogLevel level, const std::string& msg) const {
  if (cfg_.log) cfg_.log(level, "ir: " + msg);
}

void IrService::set_on_learned(LearnedFn fn) {
  std::lock_guard<std::mutex> lock(mu_);
  on_learned_ = std::move(fn);
}

void IrService::set_on_code(CodeFn fn) {
  std::lock_guard<std::mutex> lock(mu_);
  on_code_ = std::move(fn);
}

// --- sending ---------------------------------------------------------------

bool IrService::transmit(const std::vector<uint32_t>& pulses, uint32_t carrier_hz, std::string& error) {
  if (!io_.can_send()) {
    error = "this device has no IR transmitter";
    return false;
  }
  if (!ir::validate_pulses(pulses, error)) return false;
  // Each stretch between long spaces is its own write: the kernel takes at most
  // 500 ms per write, and the write returns once the signal is out, so sleeping
  // the space afterwards keeps the timing (e.g. NEC's 108 ms repeat period).
  const auto bursts = ir::split_bursts(pulses);
  for (size_t i = 0; i < bursts.size(); ++i) {
    if (!io_.send(bursts[i].pulses, carrier_hz, cfg_.duty_pct, error)) return false;
    if (i + 1 < bursts.size()) std::this_thread::sleep_for(std::chrono::microseconds(bursts[i].gap_after_us));
  }
  return true;
}

bool IrService::send_nec(uint16_t address, uint8_t command, int repeats, std::string& error) {
  return transmit(ir::nec_encode(address, command, repeats), ir::kNecCarrierHz, error);
}

bool IrService::send_nec32(uint32_t raw, int repeats, std::string& error) {
  return transmit(ir::nec_encode_raw(raw, repeats), ir::kNecCarrierHz, error);
}

bool IrService::send_raw(const std::vector<uint32_t>& pulses, uint32_t carrier_hz, std::string& error) {
  if (carrier_hz < ir::kMinCarrierHz || carrier_hz > ir::kMaxCarrierHz) {
    error = "carrier_hz must be 20000-60000";
    return false;
  }
  return transmit(pulses, carrier_hz, error);
}

bool IrService::handle_send(const hg::json::Value& args, hg::json::Value& result, std::string& error) {
  if (!args.is_object() && !args.is_null()) {
    error = "arguments must be an object";
    return false;
  }
  const auto& proto = args["protocol"];
  const auto& pulses = args["pulses"];
  if (!proto.is_null() && !pulses.is_null()) {
    error = "give either protocol or pulses, not both";
    return false;
  }
  if (!proto.is_null()) {
    if (!proto.is_string() || (proto.as_string() != "nec" && proto.as_string() != "nec32")) {
      error = "protocol must be \"nec\" or \"nec32\"";
      return false;
    }
    uint64_t repeats = 0;
    if (!args["repeats"].is_null() && !get_uint(args["repeats"], 0, ir::kMaxNecRepeats, repeats)) {
      error = "repeats must be an integer from 0 to " + std::to_string(ir::kMaxNecRepeats);
      return false;
    }
    std::vector<uint32_t> seq;
    if (proto.as_string() == "nec") {
      uint64_t address = 0, command = 0;
      if (!get_uint(args["address"], 0, 65535, address)) {
        error = "address must be an integer from 0 to 65535";
        return false;
      }
      if (!get_uint(args["command"], 0, 255, command)) {
        error = "command must be an integer from 0 to 255";
        return false;
      }
      seq = ir::nec_encode(static_cast<uint16_t>(address), static_cast<uint8_t>(command), static_cast<int>(repeats));
      if (!transmit(seq, ir::kNecCarrierHz, error)) return false;
      result.set("protocol", "nec");
      result.set("address", static_cast<unsigned>(address));
      result.set("command", static_cast<unsigned>(command));
      result.set("extended", address > 0xFF);
    } else {
      uint64_t code = 0;
      if (!get_uint(args["code"], 0, 4294967295.0, code)) {
        error = "code must be an integer from 0 to 4294967295";
        return false;
      }
      seq = ir::nec_encode_raw(static_cast<uint32_t>(code), static_cast<int>(repeats));
      if (!transmit(seq, ir::kNecCarrierHz, error)) return false;
      result.set("protocol", "nec32");
      result.set("code", static_cast<unsigned long long>(code));
    }
    result.set("sent", true);
    result.set("repeats", static_cast<unsigned>(repeats));
    result.set("duration_ms", static_cast<unsigned>((ir::total_us(seq) + 999) / 1000));
    return true;
  }
  if (!pulses.is_null()) {
    if (!pulses.is_array()) {
      error = "pulses must be an array of microsecond durations";
      return false;
    }
    if (pulses.size() > ir::kMaxPulses) {
      error = "too many pulses (at most " + std::to_string(ir::kMaxPulses) + ")";
      return false;
    }
    std::vector<uint32_t> seq;
    seq.reserve(pulses.size());
    for (const auto& p : pulses.elements()) {
      uint64_t us = 0;
      if (!get_uint(p, 1, ir::kMaxPulseUs, us)) {
        error = "each pulse must be an integer from 1 to " + std::to_string(ir::kMaxPulseUs) + " microseconds";
        return false;
      }
      seq.push_back(static_cast<uint32_t>(us));
    }
    uint64_t carrier = ir::kNecCarrierHz;
    if (!args["carrier_hz"].is_null() && !get_uint(args["carrier_hz"], ir::kMinCarrierHz, ir::kMaxCarrierHz, carrier)) {
      error = "carrier_hz must be an integer from 20000 to 60000";
      return false;
    }
    if (!send_raw(seq, static_cast<uint32_t>(carrier), error)) return false;
    result.set("sent", true);
    result.set("pulses", static_cast<unsigned>(seq.size()));
    result.set("carrier_hz", static_cast<unsigned>(carrier));
    result.set("duration_ms", static_cast<unsigned>((ir::total_us(seq) + 999) / 1000));
    return true;
  }
  error = "give protocol (nec: address and command; nec32: code) or pulses";
  return false;
}

hg::Action IrService::make_send_action() {
  hg::Action a;
  a.name = "ir.send";
  a.description =
      "Send an infrared remote-control signal from the device's IR LED (point the device at the appliance). "
      "Either protocol \"nec\" with address (0-255, or 256-65535 for extended NEC) and command (0-255), "
      "optionally repeats (0-5 repeat frames, as while a button is held); or protocol \"nec32\" with code; "
      "or pulses: raw microsecond durations, alternating on and off, starting and ending with on (odd count, "
      "at most 511 values, 1 s in all), with carrier_hz (default 38000). A code reported by ir.learn can be "
      "sent back exactly as reported.";
  hg::json::parse(kSendSchema, a.params);
  a.handler = [this](const hg::json::Value& args, hg::json::Value& result, std::string& error) {
    return handle_send(args, result, error);
  };
  return a;
}

// --- learning and receiving ----------------------------------------------------

bool IrService::handle_learn(const hg::json::Value& args, hg::json::Value& result, std::string& error) {
  uint64_t seconds = cfg_.learn_default_s;
  if (args.is_object() && !args["seconds"].is_null() && !get_uint(args["seconds"], 1, cfg_.learn_max_s, seconds)) {
    error = "seconds must be an integer from 1 to " + std::to_string(cfg_.learn_max_s);
    return false;
  }
  if (!start_learning(static_cast<uint32_t>(seconds), error)) return false;
  result.set("listening", true);
  result.set("until_s", static_cast<unsigned>(seconds));
  return true;
}

hg::Action IrService::make_learn_action() {
  hg::Action a;
  a.name = "ir.learn";
  a.description =
      "Listen with the device's IR receiver for one button press of a remote control, for up to `seconds` "
      "(1-15, default 10). Answers at once with {listening: true, until_s}; tell the user to point the remote "
      "at the device and press the button. The result arrives later as the device event ir.learned: "
      "{received: true, pulses (microseconds, replayable with ir.send), carrier_hz, and for an NEC remote "
      "protocol, address, command, code} or {received: false, error}.";
  hg::json::parse(kLearnSchema, a.params);
  a.handler = [this](const hg::json::Value& args, hg::json::Value& result, std::string& error) {
    return handle_learn(args, result, error);
  };
  return a;
}

bool IrService::start_learning(uint32_t seconds, std::string& error) {
  if (!io_.can_receive()) {
    error = "this device has no IR receiver";
    return false;
  }
  if (seconds < 1) seconds = 1;
  if (seconds > cfg_.learn_max_s) seconds = cfg_.learn_max_s;
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (quit_) {
      error = "the IR receiver is stopped";
      return false;
    }
    learning_ = true;  // a running window starts over
    learn_seconds_ = seconds;
    learn_deadline_ms_ = mono_ms() + seconds * 1000ull;
    ensure_thread();
  }
  cv_.notify_all();
  log(hg::LogLevel::Info, "learning for " + std::to_string(seconds) + " s");
  return true;
}

bool IrService::learning() const {
  std::lock_guard<std::mutex> lock(mu_);
  return learning_;
}

void IrService::set_passive(bool on) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (quit_) return;
    passive_ = on;
    if (on && io_.can_receive()) ensure_thread();
  }
  cv_.notify_all();
}

bool IrService::passive() const {
  std::lock_guard<std::mutex> lock(mu_);
  return passive_;
}

// Called with mu_ held.
void IrService::ensure_thread() {
  if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
}

void IrService::stop() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    quit_ = true;
  }
  cv_.notify_all();
  if (thread_.joinable()) thread_.join();
  bool was_learning;
  {
    std::lock_guard<std::mutex> lock(mu_);
    was_learning = learning_;
    learning_ = false;
  }
  if (was_learning) {
    LearnResult r;
    r.error = "the IR receiver stopped";
    finish_learning(std::move(r));
  }
}

void IrService::finish_learning(LearnResult r) {
  LearnedFn fn;
  {
    std::lock_guard<std::mutex> lock(mu_);
    fn = on_learned_;
  }
  if (r.received)
    log(hg::LogLevel::Info, "learned " + std::to_string(r.pulses.size()) + " durations" +
                                (r.code ? " (" + r.code->protocol + ")" : std::string()));
  else
    log(hg::LogLevel::Info, "nothing learned: " + r.error);
  if (fn) fn(r);
}

void IrService::on_burst(std::vector<uint32_t> pulses) {
  bool learning, passive;
  CodeFn code_fn;
  {
    std::lock_guard<std::mutex> lock(mu_);
    learning = learning_;
    passive = passive_;
    code_fn = on_code_;
  }
  const ir::NecDecoded d = ir::nec_decode(pulses);
  if (learning) {
    if (pulses.size() < cfg_.learn_min_pulses) return;  // noise, or a lone repeat frame
    LearnResult r;
    r.received = true;
    if (d.kind == ir::NecKind::Frame) {
      r.code = code_from(d.frame);
      size_t at = d.consumed;
      while (at + 3 < pulses.size()) {  // a space, then perhaps a repeat frame
        const ir::NecDecoded rep = ir::nec_decode(pulses.data() + at + 1, pulses.size() - at - 1);
        if (rep.kind != ir::NecKind::Repeat) break;
        ++r.repeat_frames;
        at += 1 + rep.consumed;
      }
    }
    r.pulses = std::move(pulses);
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (!learning_) return;  // the window closed meanwhile
      learning_ = false;
    }
    finish_learning(std::move(r));
    return;
  }
  if (!passive || d.kind != ir::NecKind::Frame || !code_fn) return;
  const uint64_t now = mono_ms();
  if (have_last_code_) {
    if (now - last_code_ms_ < cfg_.passive_min_interval_ms) return;
    if (d.frame.raw == last_code_raw_ && now - last_code_ms_ < cfg_.passive_same_code_ms) return;
  }
  have_last_code_ = true;
  last_code_ms_ = now;
  last_code_raw_ = d.frame.raw;
  code_fn(code_from(d.frame));
}

void IrService::run() {
  ir::Mode2Collector collector(cfg_.end_gap_us);
  bool rx_open = false;
  uint64_t last_edge_ms = 0, retry_at_ms = 0;
  uint32_t buf[128];
  std::unique_lock<std::mutex> lock(mu_);
  while (!quit_) {
    if (!learning_ && !passive_) {
      if (rx_open) {
        lock.unlock();
        io_.rx_close();
        lock.lock();
        rx_open = false;
        collector.reset();
      }
      cv_.wait(lock, [&] { return quit_ || learning_ || passive_; });
      continue;
    }
    if (learning_ && mono_ms() >= learn_deadline_ms_) {
      learning_ = false;
      const uint32_t secs = learn_seconds_;
      lock.unlock();
      LearnResult r;
      r.error = "no IR signal within " + std::to_string(secs) + " s";
      finish_learning(std::move(r));
      lock.lock();
      continue;
    }
    if (!rx_open) {
      if (!learning_ && mono_ms() < retry_at_ms) {
        cv_.wait_for(lock, std::chrono::milliseconds(200));
        continue;
      }
      lock.unlock();
      std::string err;
      const bool ok = io_.rx_open(err);
      lock.lock();
      if (!ok) {
        log(hg::LogLevel::Warn, "receiver: " + err);
        retry_at_ms = mono_ms() + cfg_.passive_retry_ms;
        if (learning_) {
          learning_ = false;
          lock.unlock();
          LearnResult r;
          r.error = err;
          finish_learning(std::move(r));
          lock.lock();
        }
        continue;
      }
      rx_open = true;
      collector.reset();
    }
    lock.unlock();
    const int n = io_.rx_read(buf, sizeof(buf) / sizeof(buf[0]), 50);
    const uint64_t now = mono_ms();
    if (n < 0) {
      io_.rx_close();
      collector.reset();
      lock.lock();
      rx_open = false;
      retry_at_ms = now + cfg_.passive_retry_ms;
      log(hg::LogLevel::Warn, "receiver read failed");
      if (learning_) {
        learning_ = false;
        lock.unlock();
        LearnResult r;
        r.error = "the IR receiver failed";
        finish_learning(std::move(r));
        lock.lock();
      }
      continue;
    }
    if (n > 0) last_edge_ms = now;
    for (int i = 0; i < n; ++i)
      if (collector.feed(buf[i])) on_burst(collector.take());
    if (n == 0 && collector.has_data() && now - last_edge_ms >= cfg_.quiet_end_ms && collector.finish())
      on_burst(collector.take());
    lock.lock();
  }
  lock.unlock();
  if (rx_open) io_.rx_close();
}

}  // namespace cz::periph
