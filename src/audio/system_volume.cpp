// SPDX-License-Identifier: MIT
#include "system_volume.hpp"

#include "text/strings.hpp"

#include <algorithm>

namespace cz::audio {

int round_volume_percent(int percent) {
  const int p = std::clamp(percent, 0, 100);
  return std::min(100, (p + kVolumeStepPercent / 2) / kVolumeStepPercent * kVolumeStepPercent);
}

SinkLevel level_after(const SinkLevel& now, VolumeKey key) {
  SinkLevel next = now;
  if (key == VolumeKey::Mute) {
    next.muted = !now.muted;
    return next;
  }
  next.muted = false;
  const int step = key == VolumeKey::Up ? kVolumeStepPercent : -kVolumeStepPercent;
  next.percent = std::clamp(round_volume_percent(now.percent) + step, 0, 100);
  return next;
}

int core_percent(const SinkLevel& level) { return level.muted ? 0 : std::clamp(level.percent, 0, 100); }

std::string volume_notice(const std::optional<SinkLevel>& level) {
  if (!level) return tr(Str::NoAudioDevice);
  if (level->muted) return tr(Str::Muted);
  return tr(Str::Volume, {std::to_string(std::clamp(level->percent, 0, 100))});
}

SystemVolume::SystemVolume(SinkMixer* mixer) : mixer_(mixer) {}

void SystemVolume::set_core_writer(std::function<void(int)> write) { write_core_ = std::move(write); }

void SystemVolume::hold(int percent) {
  if (percent == held_) return;
  held_ = percent;  // first: the core's reload hands this value back to from_core()
  if (write_core_) write_core_(percent);
}

std::optional<SinkLevel> SystemVolume::key(VolumeKey key) {
  if (!mixer_) return std::nullopt;
  const auto now = mixer_->read();
  if (!now) return std::nullopt;
  armed_ = true;
  const SinkLevel next = level_after(*now, key);
  if (next.muted != now->muted && !mixer_->set_muted(next.muted)) return std::nullopt;
  if (next.percent != now->percent && !mixer_->set_percent(next.percent)) return std::nullopt;
  hold(core_percent(next));
  return next;
}

void SystemVolume::from_core(int percent) {
  percent = std::clamp(percent, 0, 100);
  if (!mixer_ || !armed_ || percent == held_) return;  // before the first sync, or the core re-applying its value
  const auto now = mixer_->read();
  if (!now) return;
  held_ = percent;
  if (percent == 0) {
    if (!now->muted) mixer_->set_muted(true);
    return;
  }
  if (now->percent != percent) mixer_->set_percent(percent);
  if (now->muted) mixer_->set_muted(false);
}

void SystemVolume::sync() {
  if (!mixer_) return;
  const auto now = mixer_->read();
  if (!now) return;
  armed_ = true;
  hold(core_percent(*now));
}

void SystemVolume::poll() {
  if (mixer_ && mixer_->changed()) sync();
}

SystemVolumeSpeaker::SystemVolumeSpeaker(std::unique_ptr<hg::AudioOut> inner, SystemVolume& volume)
    : inner_(std::move(inner)), volume_(volume) {
  inner_->set_volume(100);  // one control: the system's
}

}  // namespace cz::audio
