// SPDX-License-Identifier: MIT
// Opus speaker audio (libopus): one packet per binary audio frame, mono, at
// 8, 12, 16, 24 or 48 kHz (docs/protocol.md, "Audio to the device").
#pragma once

#include <cstddef>
#include <cstdint>

#include "audio_common.hpp"

struct OpusDecoder;  // libopus

namespace cz::audio {

class OpusDecoder final : public hg::AudioDecoder {
 public:
  explicit OpusDecoder(LogFn log = {});
  ~OpusDecoder() override;
  OpusDecoder(const OpusDecoder&) = delete;
  OpusDecoder& operator=(const OpusDecoder&) = delete;

  const char* format() const override { return "opus"; }
  // A new stream: false for a rate Opus does not decode at.
  bool begin(uint32_t sample_rate) override;
  // Samples written to pcm, or -1 for a packet that does not decode (or does not fit).
  int decode(const uint8_t* packet, size_t len, int16_t* pcm, size_t max_samples) override;

  uint32_t bad_packets() const { return bad_packets_; }

 private:
  ::OpusDecoder* dec_ = nullptr;
  uint32_t rate_ = 0;
  uint32_t bad_packets_ = 0;
  bool warned_ = false;
  LogFn log_;
};

}  // namespace cz::audio
