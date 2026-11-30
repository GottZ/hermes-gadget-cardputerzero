#include "periph/ir_codec.hpp"

#include <linux/lirc.h>

#include <algorithm>

namespace cz::periph::ir {

namespace {

constexpr uint32_t kHdrMark = 9000, kHdrSpace = 4500, kRptSpace = 2250;
constexpr uint32_t kBitMark = 562, kZeroSpace = 562, kOneSpace = 1687;

bool within(uint32_t v, uint32_t lo, uint32_t hi) { return v >= lo && v <= hi; }

// Receiver tolerances: demodulating receivers stretch marks and shorten spaces
// by up to ~200 µs; the windows below still never overlap.
bool hdr_mark(uint32_t v) { return within(v, 7000, 11000); }
bool hdr_space(uint32_t v) { return within(v, 3500, 5600); }
bool rpt_space(uint32_t v) { return within(v, 1700, 2800); }
bool bit_mark(uint32_t v) { return within(v, 250, 1000); }
bool zero_space(uint32_t v) { return within(v, 250, 900); }
bool one_space(uint32_t v) { return within(v, 1200, 2400); }

}  // namespace

uint32_t nec_raw(uint16_t address, uint8_t command) {
  uint8_t b0, b1;
  if (address <= 0xFF) {
    b0 = static_cast<uint8_t>(address);
    b1 = static_cast<uint8_t>(~b0);
  } else {
    b0 = static_cast<uint8_t>(address & 0xFF);
    b1 = static_cast<uint8_t>(address >> 8);
  }
  const uint8_t b2 = command, b3 = static_cast<uint8_t>(~command);
  return static_cast<uint32_t>(b0) | static_cast<uint32_t>(b1) << 8 | static_cast<uint32_t>(b2) << 16 |
         static_cast<uint32_t>(b3) << 24;
}

NecFrame nec_fields(uint32_t raw) {
  NecFrame f;
  f.raw = raw;
  const uint8_t b0 = raw & 0xFF, b1 = (raw >> 8) & 0xFF, b2 = (raw >> 16) & 0xFF, b3 = (raw >> 24) & 0xFF;
  f.command = b2;
  f.command_checked = b3 == static_cast<uint8_t>(~b2);
  if (b1 == static_cast<uint8_t>(~b0)) {
    f.address = b0;
    f.extended = false;
  } else {
    f.address = static_cast<uint16_t>(b0 | b1 << 8);
    f.extended = true;
  }
  return f;
}

std::vector<uint32_t> nec_encode_raw(uint32_t raw, int repeats) {
  repeats = std::clamp(repeats, 0, kMaxNecRepeats);
  std::vector<uint32_t> out;
  out.reserve(67 + static_cast<size_t>(repeats) * 4);
  out.push_back(kHdrMark);
  out.push_back(kHdrSpace);
  for (int i = 0; i < 32; ++i) {
    out.push_back(kBitMark);
    out.push_back(((raw >> i) & 1u) ? kOneSpace : kZeroSpace);
  }
  out.push_back(kBitMark);
  uint64_t frame_us = total_us(out);
  for (int r = 0; r < repeats; ++r) {
    out.push_back(static_cast<uint32_t>(kNecPeriodUs - frame_us));  // the rest of the 108 ms period
    out.push_back(kHdrMark);
    out.push_back(kRptSpace);
    out.push_back(kBitMark);
    frame_us = kHdrMark + kRptSpace + kBitMark;
  }
  return out;
}

std::vector<uint32_t> nec_encode(uint16_t address, uint8_t command, int repeats) {
  return nec_encode_raw(nec_raw(address, command), repeats);
}

NecDecoded nec_decode(const uint32_t* d, size_t n) {
  NecDecoded r;
  if (n < 3 || !hdr_mark(d[0])) return r;
  if (rpt_space(d[1]) && bit_mark(d[2])) {
    r.kind = NecKind::Repeat;
    r.consumed = 3;
    return r;
  }
  if (!hdr_space(d[1]) || n < 67) return r;
  uint32_t raw = 0;
  for (int i = 0; i < 32; ++i) {
    const uint32_t mark = d[2 + 2 * i], space = d[3 + 2 * i];
    if (!bit_mark(mark)) return r;
    if (one_space(space)) raw |= 1u << i;
    else if (!zero_space(space)) return r;
  }
  if (!bit_mark(d[66])) return r;
  r.kind = NecKind::Frame;
  r.frame = nec_fields(raw);
  r.consumed = 67;
  return r;
}

uint64_t total_us(const std::vector<uint32_t>& pulses) {
  uint64_t t = 0;
  for (uint32_t v : pulses) t += v;
  return t;
}

bool validate_pulses(const std::vector<uint32_t>& pulses, std::string& error) {
  if (pulses.empty()) {
    error = "pulses is empty";
    return false;
  }
  if (pulses.size() > kMaxPulses) {
    error = "too many pulses (at most " + std::to_string(kMaxPulses) + ")";
    return false;
  }
  if (pulses.size() % 2 == 0) {
    error = "pulses needs an odd count: it starts and ends with a pulse";
    return false;
  }
  for (uint32_t v : pulses) {
    if (v == 0 || v > kMaxPulseUs) {
      error = "each duration must be 1.." + std::to_string(kMaxPulseUs) + " us";
      return false;
    }
  }
  if (total_us(pulses) > kMaxTotalUs) {
    error = "the sequence is longer than " + std::to_string(kMaxTotalUs / 1000) + " ms";
    return false;
  }
  for (const auto& b : split_bursts(pulses)) {
    if (total_us(b.pulses) > kMaxWriteUs) {
      error = "a stretch without a pause of " + std::to_string(kSplitGapUs / 1000) + " ms is longer than " +
              std::to_string(kMaxWriteUs / 1000) + " ms";
      return false;
    }
  }
  return true;
}

std::vector<Burst> split_bursts(const std::vector<uint32_t>& pulses, uint32_t gap_us) {
  std::vector<Burst> out;
  Burst cur;
  for (size_t i = 0; i < pulses.size(); ++i) {
    const bool space = i % 2 == 1;
    if (space && pulses[i] >= gap_us && i + 1 < pulses.size()) {
      cur.gap_after_us = pulses[i];
      out.push_back(std::move(cur));
      cur = Burst{};
      continue;
    }
    cur.pulses.push_back(pulses[i]);
  }
  if (!cur.pulses.empty()) {
    if (cur.pulses.size() % 2 == 0) cur.pulses.pop_back();  // a trailing space is not sent
    if (!cur.pulses.empty()) out.push_back(std::move(cur));
  }
  return out;
}

void Mode2Collector::reset() {
  cur_.clear();
  cur_total_ = 0;
  last_pulse_ = false;
  full_ = false;
}

void Mode2Collector::add(bool pulse, uint32_t us) {
  if (full_ || us == 0) return;
  if (cur_.empty() && !pulse) return;  // a sequence starts with a mark
  if (!cur_.empty() && pulse == last_pulse_) {
    const uint64_t merged = static_cast<uint64_t>(cur_.back()) + us;
    if (merged > kMaxPulseUs || cur_total_ + us > kMaxTotalUs) {
      full_ = true;
      return;
    }
    cur_.back() = static_cast<uint32_t>(merged);
    cur_total_ += us;
    return;
  }
  if (cur_.size() + 1 > kMaxPulses || us > kMaxPulseUs || cur_total_ + us > kMaxTotalUs) {
    full_ = true;
    return;
  }
  cur_.push_back(us);
  cur_total_ += us;
  last_pulse_ = pulse;
}

bool Mode2Collector::close_current() {
  if (!cur_.empty() && cur_.size() % 2 == 0) cur_.pop_back();  // drop a trailing space
  if (cur_.empty()) {
    reset();
    return false;
  }
  done_ = std::move(cur_);
  ready_ = true;
  reset();
  return true;
}

bool Mode2Collector::feed(uint32_t v) {
  const uint32_t mode = v & LIRC_MODE2_MASK, val = v & LIRC_VALUE_MASK;
  switch (mode) {
    case LIRC_MODE2_PULSE:
      add(true, val);
      return false;
    case LIRC_MODE2_SPACE:
      if (cur_.empty()) return false;
      if (val >= end_gap_us_) return close_current();
      add(false, val);
      return false;
    case LIRC_MODE2_TIMEOUT:
      return close_current();
    case LIRC_MODE2_OVERFLOW:
      reset();  // the receiver lost edges: what was collected is not trustworthy
      return false;
    default:
      return false;  // LIRC_MODE2_FREQUENCY and anything newer
  }
}

bool Mode2Collector::finish() { return close_current(); }

std::vector<uint32_t> Mode2Collector::take() {
  ready_ = false;
  return std::move(done_);
}

}  // namespace cz::periph::ir
