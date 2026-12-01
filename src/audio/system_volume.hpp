// SPDX-License-Identifier: MIT
// The one volume of the app: the volume of the sound server's sink the app
// plays into (the system's default sink unless the configuration names one).
// Fn+S/D/A, the core's volume setting (its settings list) and the agent's
// speaker.volume action all read and write it; the app's own stream stays at
// 100 %, so the launcher, the other apps and this app show the same number.
//
// The core keeps its own copy of the setting and applies it through
// hg::AudioOut::set_volume on every reload of its settings (any `set` on its
// console). SystemVolume tells a reload from a change: it remembers the value
// the core holds and lets only a different value through to the sink, and it
// writes the sink's value into the core whenever the sink changes.
//
// The core knows no mute: muted reads as 0 % there, and 0 % from the core
// mutes the sink (keeping its level); any other value unmutes it.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "hg/hal.hpp"

namespace cz::audio {

struct SinkLevel {
  int percent = 0;  // 0..100 (a sink above 100 % reads as more)
  bool muted = false;
};

// The volume and mute of one sink of the sound server. App thread only.
class SinkMixer {
 public:
  virtual ~SinkMixer() = default;
  virtual std::optional<SinkLevel> read() = 0;  // nullopt: no server or no sink
  virtual bool set_percent(int percent) = 0;    // every channel to this level
  virtual bool set_muted(bool muted) = 0;
  // Whether the server reported a change of the sink (or of the default sink)
  // since the last call. Does not block.
  virtual bool changed() { return false; }
};

// The launcher's volume keys (APPLaunch, launcher_media_controls): steps of
// 10 % from the level rounded to the step, a step unmutes first.
inline constexpr int kVolumeStepPercent = 10;
int round_volume_percent(int percent);

enum class VolumeKey { Down, Up, Mute };
SinkLevel level_after(const SinkLevel& now, VolumeKey key);
// What the core's 0..100 setting shows for a sink level.
int core_percent(const SinkLevel& level);
// The notice after a key: "Volume 70%", "Muted", "No audio device".
std::string volume_notice(const std::optional<SinkLevel>& level);

class SystemVolume {
 public:
  // mixer may be null (no sound server): the keys then say "No audio device"
  // and the core's setting changes nothing.
  explicit SystemVolume(SinkMixer* mixer);

  // How the core's "volume" setting is written (App::console("set volume N")).
  void set_core_writer(std::function<void(int)> write);

  // A volume key: reads the sink now (the launcher or another app may have
  // changed it), steps it, and brings the core's setting along. nullopt when
  // there is no sink.
  std::optional<SinkLevel> key(VolumeKey key);

  // hg::AudioOut::set_volume: the core's setting → the sink. Ignored until the
  // first sync(), so the core's stored value never overrides the system's at
  // start.
  void from_core(int percent);

  // The sink → the core's setting (and from_core armed). After App::begin.
  void sync();

  // From the main loop: syncs when the server reported a change.
  void poll();

  int held() const { return held_; }  // what the core holds as far as known, -1: unknown

 private:
  void hold(int percent);

  SinkMixer* mixer_;
  std::function<void(int)> write_core_;
  int held_ = -1;
  bool armed_ = false;
};

// The speaker the core sees: the app's stream at 100 %, set_volume → the sink.
class SystemVolumeSpeaker final : public hg::AudioOut {
 public:
  SystemVolumeSpeaker(std::unique_ptr<hg::AudioOut> inner, SystemVolume& volume);
  bool begin(uint32_t sample_rate) override { return inner_->begin(sample_rate); }
  void write(const int16_t* samples, size_t count) override { inner_->write(samples, count); }
  void end() override { inner_->end(); }
  void abort() override { inner_->abort(); }
  bool busy() const override { return inner_->busy(); }
  void set_volume(uint8_t percent) override { volume_.from_core(percent); }
  size_t buffer_bytes() const override { return inner_->buffer_bytes(); }

  hg::AudioOut* inner() { return inner_.get(); }

 private:
  std::unique_ptr<hg::AudioOut> inner_;
  SystemVolume& volume_;
};

}  // namespace cz::audio
