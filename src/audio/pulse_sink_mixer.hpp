// SPDX-License-Identifier: MIT
// The volume and mute of a PulseAudio sink (PipeWire's pipewire-pulse on the
// CardputerZero): the system volume the launcher's Fn+S/D/A set. One
// connection, held while the app runs and made again when the server goes
// away; its own mainloop is run on the calling thread (the app thread), so no
// lock and no second thread. Each request waits at most timeout_ms. Between
// requests changed() dispatches what the server sent without blocking: the
// sink's and the default sink's change events.
#pragma once

#include <memory>
#include <string>

#include "audio_common.hpp"
#include "pulse_audio.hpp"
#include "system_volume.hpp"

namespace cz::audio {

struct PulseSinkMixerConfig {
  PulseConnConfig conn;
  std::string sink;              // empty: the server's default sink, looked up on every request
  unsigned timeout_ms = 1000;    // one request (connecting uses conn.connect_timeout_ms)
  unsigned retry_ms = 5000;      // after a failed connect, the next try waits this long
};

class PulseSinkMixer final : public SinkMixer {
 public:
  PulseSinkMixer(PulseSinkMixerConfig cfg, LogFn log);
  ~PulseSinkMixer() override;
  std::optional<SinkLevel> read() override;
  bool set_percent(int percent) override;
  bool set_muted(bool muted) override;
  bool changed() override;

  // PulseAudio's volume scale: PA_VOLUME_NORM is 100 %; rounded like
  // pa_cvolume_snprint(), so a written percent reads back unchanged (and
  // `wpctl get-volume` shows percent / 100).
  static int percent_from_volume(uint32_t volume);
  static uint32_t volume_from_percent(int percent);

 private:
  struct Impl;
  std::unique_ptr<Impl> d_;
};

}  // namespace cz::audio
