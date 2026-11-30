// Infrared logic without I/O: the NEC protocol both ways, raw pulse sequences
// (checking and limiting them, splitting them into separate transmissions) and
// turning the LIRC receiver's MODE2 stream into pulse sequences.
//
// A pulse sequence is a list of durations in microseconds, alternating carrier
// on ("pulse", "mark") and off ("space"), starting and ending with a pulse, so
// it always has an odd number of entries: the LIRC_MODE_PULSE transmit format.
//
// NEC: a 9 ms mark and 4.5 ms space, 32 bits sent least significant bit first
// (each a 562.5 µs mark, then a 562.5 µs space for 0 or 1687.5 µs for 1) and a
// closing mark. The bytes are address, ~address, command, ~command; extended
// NEC puts a 16-bit address (low byte first) in place of the address byte and
// its complement. While a button is held, a repeat frame (9 ms mark, 2.25 ms
// space, closing mark) follows every 108 ms from the start of the previous frame.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cz::periph::ir {

constexpr uint32_t kNecCarrierHz = 38000;
constexpr uint32_t kDefaultDutyPct = 33;
// Accepted raw sequences. The kernel takes at most 1024 values and 500 ms of
// signal per write (lirc_dev); the sender splits a sequence at long spaces, so
// a whole sequence may run longer than one write.
constexpr size_t kMaxPulses = 511;
constexpr uint32_t kMaxPulseUs = 200000;
constexpr uint32_t kMaxTotalUs = 1000000;
constexpr uint32_t kMaxWriteUs = 500000;
constexpr uint32_t kMinCarrierHz = 20000, kMaxCarrierHz = 60000;
// Spaces at least this long separate transmissions (frames, repeat frames).
constexpr uint32_t kSplitGapUs = 20000;
constexpr int kMaxNecRepeats = 5;
constexpr uint32_t kNecPeriodUs = 108000;

struct NecFrame {
  uint32_t raw = 0;      // the 32 bits in the order sent (bit 0 first)
  uint16_t address = 0;  // 8-bit for standard NEC, 16-bit for extended
  uint8_t command = 0;
  bool extended = false;
  // False when the fourth byte is not the command's complement ("nec32"):
  // address and command are then not meaningful, `raw` is.
  bool command_checked = true;
};

// The 32-bit frame for an address and command: standard NEC (address,
// ~address) when address <= 0xFF, extended NEC otherwise.
uint32_t nec_raw(uint16_t address, uint8_t command);
// Splits a 32-bit frame back into its fields.
NecFrame nec_fields(uint32_t raw);

// A frame plus `repeats` repeat frames, with the spaces between them that keep
// the 108 ms period. repeats is clamped to 0..kMaxNecRepeats.
std::vector<uint32_t> nec_encode_raw(uint32_t raw, int repeats);
std::vector<uint32_t> nec_encode(uint16_t address, uint8_t command, int repeats);

enum class NecKind { None, Frame, Repeat };

struct NecDecoded {
  NecKind kind = NecKind::None;
  NecFrame frame;       // valid for Frame
  size_t consumed = 0;  // durations used, including the closing mark
};

// Decodes the frame or repeat frame that starts at durations[0] (a mark).
// Tolerant of receiver timing (marks stretched and spaces shortened by a few
// hundred µs); anything else is NecKind::None.
NecDecoded nec_decode(const uint32_t* durations, size_t n);
inline NecDecoded nec_decode(const std::vector<uint32_t>& d) { return nec_decode(d.data(), d.size()); }

// A raw sequence fit to send: 1..kMaxPulses entries, an odd count, every entry
// 1..kMaxPulseUs, the whole at most kMaxTotalUs, and no single transmission
// (between spaces of kSplitGapUs or more) longer than kMaxWriteUs.
bool validate_pulses(const std::vector<uint32_t>& pulses, std::string& error);

uint64_t total_us(const std::vector<uint32_t>& pulses);

// Splits at spaces of at least gap_us: each burst starts and ends with a mark;
// gap_after_us is the space that followed it (0 for the last).
struct Burst {
  std::vector<uint32_t> pulses;
  uint32_t gap_after_us = 0;
};
std::vector<Burst> split_bursts(const std::vector<uint32_t>& pulses, uint32_t gap_us = kSplitGapUs);

// Turns LIRC MODE2 values (linux/lirc.h: LIRC_MODE2_PULSE/SPACE/TIMEOUT/...)
// into pulse sequences. A sequence ends at a timeout report, at a space of at
// least end_gap_us, when the caller calls finish() after a quiet period, or
// when it reaches the limits above (cut back to a complete mark).
class Mode2Collector {
 public:
  explicit Mode2Collector(uint32_t end_gap_us = 120000) : end_gap_us_(end_gap_us) {}
  // True when a sequence is complete; take it with take().
  bool feed(uint32_t mode2_value);
  // Ends the current sequence (e.g. no edge for a while). True when it held a mark.
  bool finish();
  bool has_data() const { return !cur_.empty(); }
  std::vector<uint32_t> take();
  void reset();

 private:
  bool close_current();
  void add(bool pulse, uint32_t us);
  uint32_t end_gap_us_;
  std::vector<uint32_t> cur_;  // alternating, starts with a mark
  uint64_t cur_total_ = 0;
  bool last_pulse_ = false;
  bool full_ = false;          // limits reached: ignore the rest of this burst
  std::vector<uint32_t> done_;
  bool ready_ = false;
};

}  // namespace cz::periph::ir
