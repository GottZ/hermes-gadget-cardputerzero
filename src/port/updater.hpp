// Updates over the Hermes connection (`hermes gadget update`, protocol
// "Firmware updates"), for a Linux app instead of an ESP32 flash slot.
//
// The image carries the new app binary as its payload, in one of two formats:
//
//  - the envelope: an ESP32 image header with the app description (project
//    "hermes_gadget", the version) and an HGBOARD= tag, which every released
//    Hermes plugin accepts as firmware (plugin/ota.py up to SDK 0.6.0 knows
//    nothing else). tools/make-update.py writes it by default.
//  - HGIMG1, the SDK's format for devices that are not ESP32s (SDK #349,
//    docs/protocol.md "Update images"): "HGIMG1\0\0", the version in 32 bytes,
//    the board in 64, the payload length as u32 LE, the payload. Plugins from
//    the SDK release after 0.6.0 on take it; make-update.py --format hgimg1.
//
// The core authorizes and checks either as for any board (the host's MAC over
// nonce, SHA-256 and size); this updater reads the header as the plugin does,
// checks the board and that the payload is an executable for this CPU, then
// keeps the payload as a slot under the app's own data directory. The packaged
// binary (/usr/bin, owned by the package manager) is never touched.
//
// At start the packaged binary runs a newer confirmed slot, or a new slot on
// probation: a slot that does not reach Hermes (welcome) within five minutes,
// or that crashes first, is dropped at the next start and the previous
// version runs again. A store update to a version at least as new as the slot
// wins: the slots are removed.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "hg/hal.hpp"

namespace cz {

struct Envelope {
  std::string version, board;
  std::vector<uint8_t> payload;
};

// Builds and parses the envelope (tools/make-update.py builds the same bytes).
std::vector<uint8_t> make_envelope(const std::string& version, const std::string& board,
                                   const std::vector<uint8_t>& payload);
bool parse_envelope(const std::vector<uint8_t>& image, Envelope& out, std::string& error);
// Builds and parses an HGIMG1 image (make-update.py --format hgimg1 and the SDK's
// `hermes-gadget pack-update` build the same bytes). make_hgimg1 returns nothing for a
// version or board the format cannot carry (empty, too long, a zero byte in it).
std::vector<uint8_t> make_hgimg1(const std::string& version, const std::string& board,
                                 const std::vector<uint8_t>& payload);
bool parse_hgimg1(const std::vector<uint8_t>& image, Envelope& out, std::string& error);
// Either format, told apart by HGIMG1's magic.
bool parse_image(const std::vector<uint8_t>& image, Envelope& out, std::string& error);
// Whether `elf` is an ELF executable for the CPU this program runs on.
bool elf_for_this_cpu(const std::vector<uint8_t>& elf, std::string& error);
// Dotted numeric versions: true when a > b ("0.1.10" > "0.1.9").
bool version_greater(const std::string& a, const std::string& b);

struct SlotState {
  std::string current, pending;
  int attempts = 0;
};
bool read_slot_state(const std::string& dir, SlotState& st);
bool write_slot_state(const std::string& dir, const SlotState& st);

// What the packaged binary does at start: the slot binary to exec (empty: run
// itself) and whether it runs on probation. May update the state on disk.
struct BootChoice {
  std::string exec_path;
  bool pending = false;
  std::string note;  // for the log
};
BootChoice choose_boot(const std::string& dir, const std::string& packaged_version);
std::string slot_binary(const std::string& dir, const std::string& version);

class SlotUpdater final : public hg::Updater {
 public:
  SlotUpdater(std::string dir, std::string board, bool pending, std::vector<std::string> relaunch_argv);
  size_t capacity() const override { return kCapacity; }
  bool begin(size_t size, std::string& error) override;
  bool write(const uint8_t* data, size_t len, std::string& error) override;
  bool finish(std::string& error) override;
  void abort() override;
  void restart() override;
  bool pending_verify() const override { return pending_; }
  void confirm() override;

  static constexpr size_t kCapacity = 48u << 20;
  static constexpr uint32_t kProbationMs = 5 * 60 * 1000;
  const std::string& installed_version() const { return installed_; }

 private:
  std::string dir_, board_;
  bool pending_;
  std::vector<std::string> relaunch_;
  int fd_ = -1;
  size_t expected_ = 0, got_ = 0;
  std::string installed_;
};

}  // namespace cz
