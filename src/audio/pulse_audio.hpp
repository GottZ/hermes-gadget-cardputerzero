// SPDX-License-Identifier: MIT
// PulseAudio microphone and speaker (libpulse, asynchronous API on a threaded
// mainloop). Talks to PulseAudio or to PipeWire's pipewire-pulse, so the
// gadget shares the sound card with the other apps instead of holding the hw
// device. Same semantics as the ALSA classes: the connection and the stream
// exist only while recording, or while playing plus idle_close_ms.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "audio_common.hpp"
#include "capture_engine.hpp"
#include "playback_engine.hpp"

namespace cz::audio {

struct PulseConnConfig {
  std::string server;                    // empty: the default (PULSE_SERVER, $XDG_RUNTIME_DIR/pulse/native)
  std::string app_name = "Hermes Gadget";
  std::string role;  // media.role; empty (the default) sets none, as the store's own apps do: no role policy ducks or moves other streams
  unsigned connect_timeout_ms = 2000;
};

struct PulseMicConfig {
  PulseConnConfig conn;
  std::string source;                    // empty: the default source
  unsigned channels = 1;                 // the server mixes to this many channels
  int channel = -1;                      // -1: average of all channels, else this channel
  float gain = 1.0f;
  unsigned period_ms = 20;
};

class PulseMic final : public hg::AudioIn {
 public:
  PulseMic(PulseMicConfig cfg, SamplesFn on_samples, LogFn log);
  ~PulseMic() override;
  bool start(uint32_t sample_rate) override;
  void stop() override;
  std::string last_error() const;
  CaptureStats stats() const;

 private:
  std::unique_ptr<CaptureEngine> engine_;
};

struct PulseSpeakerConfig {
  PulseConnConfig conn;
  std::string sink;                      // empty: the default sink
  unsigned buffer_ms = 4000;             // the ring that write() fills, at the stream's rate
  unsigned rate = 16000;                 // the profile's speaker rate: buffer_bytes() before the first begin()
  unsigned latency_ms = 100;             // the server-side buffer (tlength)
  unsigned period_ms = 20;               // server request size (minreq)
  unsigned idle_close_ms = 1000;
};

// The volume is a software gain on the stream's samples (the cubic curve of
// volume_gain(), which is PulseAudio's own), so it never touches the sink's or
// other apps' volumes.
class PulseSpeaker final : public hg::AudioOut {
 public:
  PulseSpeaker(PulseSpeakerConfig cfg, LogFn log);
  ~PulseSpeaker() override;
  bool begin(uint32_t sample_rate) override;
  void write(const int16_t* samples, size_t count) override;
  void end() override;
  void abort() override;
  bool busy() const override;
  void set_volume(uint8_t percent) override;
  size_t buffer_bytes() const override;

  std::string last_error() const;
  PlaybackStats stats() const;
  bool device_open() const;

 private:
  std::unique_ptr<PlaybackEngine> engine_;
};

}  // namespace cz::audio
