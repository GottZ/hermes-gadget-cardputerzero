// SPDX-License-Identifier: MIT
// ALSA microphone and speaker (alsa-lib). Each runs its own thread; the device
// is opened in start()/begin() and closed in stop() or after the speaker has
// been idle for idle_close_ms. Format S16_LE at the requested rate: `default`
// and plughw:* convert, a hw:* device that cannot run the rate is refused
// (start()/begin() false, last_error() says why).
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "audio_common.hpp"
#include "capture_engine.hpp"
#include "playback_engine.hpp"

namespace cz::audio {

struct AlsaMicConfig {
  std::string device = "default";
  unsigned channels = 1;
  int channel = -1;  // -1: average of all channels, else this channel
  float gain = 1.0f;
  unsigned period_ms = 20;
};

class AlsaMic final : public hg::AudioIn {
 public:
  AlsaMic(AlsaMicConfig cfg, SamplesFn on_samples, LogFn log);
  ~AlsaMic() override;
  bool start(uint32_t sample_rate) override;
  void stop() override;
  std::string last_error() const;
  CaptureStats stats() const;

 private:
  std::unique_ptr<CaptureEngine> engine_;
};

struct AlsaSpeakerConfig {
  std::string device = "default";
  unsigned channels = 1;      // 2: the mono stream on both channels
  // Hardware volume through this mixer control (snd_mixer simple element) when
  // mixer_control is set; mixer_card empty means "default". Without a control,
  // or when it cannot be used, the volume is a software gain.
  std::string mixer_card;
  std::string mixer_control;
  unsigned buffer_ms = 4000;  // the ring that write() fills, at the stream's rate
  // Additions to the agreed interface:
  unsigned rate = 16000;      // the profile's speaker rate: sizes buffer_bytes() before the first begin()
  unsigned period_ms = 20;    // ALSA period
  unsigned periods = 5;       // ALSA buffer = periods x period_ms
  unsigned idle_close_ms = 1000;
};

class AlsaSpeaker final : public hg::AudioOut {
 public:
  AlsaSpeaker(AlsaSpeakerConfig cfg, LogFn log);
  ~AlsaSpeaker() override;
  bool begin(uint32_t sample_rate) override;
  void write(const int16_t* samples, size_t count) override;
  void end() override;
  void abort() override;
  bool busy() const override;
  void set_volume(uint8_t percent) override;
  size_t buffer_bytes() const override;

  std::string last_error() const;
  PlaybackStats stats() const;   // underruns, frames written, ...
  bool device_open() const;
  bool hardware_volume() const;  // the mixer control took the last volume

 private:
  class Mixer;
  const AlsaSpeakerConfig cfg_;
  LogFn log_;
  std::unique_ptr<Mixer> mixer_;
  bool hw_volume_ = false;
  bool mixer_failed_ = false;
  std::unique_ptr<PlaybackEngine> engine_;
};

}  // namespace cz::audio
