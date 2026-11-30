// SPDX-License-Identifier: MIT
#include "alsa_audio.hpp"

#include <alsa/asoundlib.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <vector>

namespace cz::audio {

namespace {

std::string alsa_error(const std::string& device, const std::string& what, int err) {
  return device + ": " + what + " (" + snd_strerror(err) + ")";
}

// Opens `device` non-blocking (a busy device fails at once instead of hanging)
// for interleaved S16_LE with `channels` channels at exactly `rate`. Plugin
// devices (default, plughw) may resample; a hw device without the rate fails.
snd_pcm_t* open_pcm(const std::string& device, snd_pcm_stream_t dir, unsigned rate, unsigned channels,
                    snd_pcm_uframes_t& period, snd_pcm_uframes_t& buffer, std::string& error) {
  snd_pcm_t* pcm = nullptr;
  int err = snd_pcm_open(&pcm, device.c_str(), dir, SND_PCM_NONBLOCK);
  if (err < 0) {
    error = alsa_error(device, "cannot open", err);
    return nullptr;
  }
  auto fail = [&](const std::string& what, int e) -> snd_pcm_t* {
    error = alsa_error(device, what, e);
    snd_pcm_close(pcm);
    return nullptr;
  };
  snd_pcm_hw_params_t* hw = nullptr;
  snd_pcm_hw_params_alloca(&hw);
  if ((err = snd_pcm_hw_params_any(pcm, hw)) < 0) return fail("no hardware parameters", err);
  if ((err = snd_pcm_hw_params_set_access(pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0)
    return fail("no interleaved access", err);
  if ((err = snd_pcm_hw_params_set_format(pcm, hw, SND_PCM_FORMAT_S16_LE)) < 0) return fail("no S16_LE", err);
  if ((err = snd_pcm_hw_params_set_channels(pcm, hw, channels)) < 0)
    return fail(std::to_string(channels) + " channels unsupported", err);
  snd_pcm_hw_params_set_rate_resample(pcm, hw, 1);
  if ((err = snd_pcm_hw_params_set_rate(pcm, hw, rate, 0)) < 0)
    return fail(std::to_string(rate) + " Hz unsupported", err);
  int sub = 0;
  if ((err = snd_pcm_hw_params_set_period_size_near(pcm, hw, &period, &sub)) < 0)
    return fail("period size unsupported", err);
  if ((err = snd_pcm_hw_params_set_buffer_size_near(pcm, hw, &buffer)) < 0)
    return fail("buffer size unsupported", err);
  if ((err = snd_pcm_hw_params(pcm, hw)) < 0)
    return fail("cannot run at " + std::to_string(rate) + " Hz, " + std::to_string(channels) + " ch, S16_LE", err);
  snd_pcm_hw_params_get_period_size(hw, &period, &sub);
  snd_pcm_hw_params_get_buffer_size(hw, &buffer);

  snd_pcm_sw_params_t* sw = nullptr;
  snd_pcm_sw_params_alloca(&sw);
  snd_pcm_sw_params_current(pcm, sw);
  snd_pcm_sw_params_set_avail_min(pcm, sw, period);
  // Playback starts with the first write: the engine prefills before it writes.
  snd_pcm_sw_params_set_start_threshold(pcm, sw, 1);
  if ((err = snd_pcm_sw_params(pcm, sw)) < 0) return fail("software parameters refused", err);
  if ((err = snd_pcm_prepare(pcm)) < 0) return fail("cannot prepare", err);
  return pcm;
}

// Poll descriptors of a PCM plus an eventfd that interrupts the wait.
class PcmWaiter {
 public:
  PcmWaiter() : wake_fd_(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) {}
  ~PcmWaiter() {
    if (wake_fd_ >= 0) ::close(wake_fd_);
  }
  PcmWaiter(const PcmWaiter&) = delete;
  PcmWaiter& operator=(const PcmWaiter&) = delete;

  void attach(snd_pcm_t* pcm) {
    pcm_ = pcm;
    const int n = pcm ? snd_pcm_poll_descriptors_count(pcm) : 0;
    fds_.assign(static_cast<size_t>(std::max(n, 0)) + 1, pollfd{});
    if (n > 0) snd_pcm_poll_descriptors(pcm, fds_.data(), static_cast<unsigned>(n));
    fds_.back() = pollfd{wake_fd_, POLLIN, 0};
  }
  void detach() {
    pcm_ = nullptr;
    fds_.clear();
  }
  // Waits until the PCM is ready, wake() is called, or wait_ms pass.
  void wait(int wait_ms) {
    if (fds_.empty()) return;
    const int r = ::poll(fds_.data(), fds_.size(), wait_ms);
    if (r <= 0) return;
    if (fds_.back().revents & POLLIN) {
      uint64_t v = 0;
      while (::read(wake_fd_, &v, sizeof v) > 0) {
      }
    }
    if (pcm_ && fds_.size() > 1) {
      // Plugins (dmix, the pulse/pipewire ioplug) need their events translated.
      unsigned short revents = 0;
      snd_pcm_poll_descriptors_revents(pcm_, fds_.data(), static_cast<unsigned>(fds_.size() - 1), &revents);
    }
  }
  void wake() {
    const uint64_t one = 1;
    if (wake_fd_ >= 0) {
      const ssize_t r = ::write(wake_fd_, &one, sizeof one);
      (void)r;
    }
  }

 private:
  int wake_fd_ = -1;
  snd_pcm_t* pcm_ = nullptr;
  std::vector<pollfd> fds_;
};

class AlsaSink final : public PlaybackSink {
 public:
  AlsaSink(const AlsaSpeakerConfig& cfg) : device_(cfg.device), channels_(std::max(1u, cfg.channels)),
                                          period_ms_(std::max(1u, cfg.period_ms)), periods_(std::max(2u, cfg.periods)) {}
  ~AlsaSink() override { close(); }

  bool open(uint32_t rate, std::string& error) override {
    close();
    period_ = std::max<snd_pcm_uframes_t>(16, static_cast<snd_pcm_uframes_t>(rate) * period_ms_ / 1000);
    buffer_ = period_ * periods_;
    pcm_ = open_pcm(device_, SND_PCM_STREAM_PLAYBACK, rate, channels_, period_, buffer_, error);
    if (!pcm_) return false;
    scratch_.assign(static_cast<size_t>(buffer_) * channels_, 0);
    waiter_.attach(pcm_);
    return true;
  }

  void close() override {
    if (!pcm_) return;
    waiter_.detach();
    snd_pcm_close(pcm_);
    pcm_ = nullptr;
  }

  bool is_open() const override { return pcm_ != nullptr; }

  long room(int wait_ms) override {
    if (!pcm_) return -1;
    for (int attempt = 0; attempt < 2; ++attempt) {
      const snd_pcm_sframes_t avail = snd_pcm_avail_update(pcm_);
      if (avail < 0) {
        if (!recover(static_cast<int>(avail))) return -1;
        continue;
      }
      if (static_cast<snd_pcm_uframes_t>(avail) >= period_ || attempt == 1) return static_cast<long>(avail);
      waiter_.wait(wait_ms);
    }
    return 0;
  }

  long write(const int16_t* mono, size_t frames) override {
    if (!pcm_) return -1;
    size_t done = 0;
    int stalls = 0;
    const size_t max_frames = scratch_.size() / channels_;
    while (done < frames) {
      const size_t n = std::min(frames - done, max_frames);
      const int16_t* data = mono + done;
      if (channels_ > 1) {
        expand_mono(mono + done, n, channels_, scratch_.data());
        data = scratch_.data();
      }
      const snd_pcm_sframes_t w = snd_pcm_writei(pcm_, data, n);
      if (w == -EAGAIN || w == 0) {
        if (++stalls > 3) break;  // room() said otherwise; keep what went in
        waiter_.wait(10);
        continue;
      }
      if (w < 0) {
        if (!recover(static_cast<int>(w))) return -1;
        if (++stalls > 3) break;
        continue;
      }
      done += static_cast<size_t>(w);
    }
    return static_cast<long>(done);
  }

  void kick() override {
    if (pcm_ && snd_pcm_state(pcm_) == SND_PCM_STATE_PREPARED) {
      const snd_pcm_sframes_t avail = snd_pcm_avail_update(pcm_);
      if (avail >= 0 && static_cast<snd_pcm_uframes_t>(avail) < buffer_) snd_pcm_start(pcm_);
    }
  }

  long pending_frames() override {
    if (!pcm_) return -1;
    const snd_pcm_state_t st = snd_pcm_state(pcm_);
    if (st == SND_PCM_STATE_XRUN || st == SND_PCM_STATE_SETUP) {
      // Ran empty at the end of the stream: played out. Ready the next one.
      snd_pcm_prepare(pcm_);
      return 0;
    }
    if (st == SND_PCM_STATE_SUSPENDED) {
      snd_pcm_recover(pcm_, -ESTRPIPE, 1);
      return 0;
    }
    if (st == SND_PCM_STATE_DISCONNECTED) return -1;
    snd_pcm_sframes_t delay = 0;
    const int err = snd_pcm_delay(pcm_, &delay);
    if (err == -EPIPE) {
      snd_pcm_prepare(pcm_);
      return 0;
    }
    if (err < 0) return -1;
    return delay > 0 ? static_cast<long>(delay) : 0;
  }

  void drop() override {
    if (!pcm_) return;
    snd_pcm_drop(pcm_);
    snd_pcm_prepare(pcm_);
  }

  void wake() override { waiter_.wake(); }

  uint32_t device_errors() const override { return xruns_.load(); }

 private:
  bool recover(int err) {
    if (err == -EPIPE) ++xruns_;
    if (err != -EPIPE && err != -ESTRPIPE && err != -EINTR) return false;
    return snd_pcm_recover(pcm_, err, 1) >= 0;
  }

  const std::string device_;
  const unsigned channels_, period_ms_, periods_;
  snd_pcm_t* pcm_ = nullptr;
  snd_pcm_uframes_t period_ = 0, buffer_ = 0;
  std::vector<int16_t> scratch_;
  PcmWaiter waiter_;
  std::atomic<uint32_t> xruns_{0};
};

class AlsaSource final : public CaptureSource {
 public:
  explicit AlsaSource(std::string device) : device_(std::move(device)) {}
  ~AlsaSource() override { close(); }

  bool open(uint32_t rate, unsigned channels, size_t period_frames, std::string& error) override {
    close();
    channels_ = channels;
    snd_pcm_uframes_t period = period_frames;
    snd_pcm_uframes_t buffer = period_frames * 8;  // 160 ms of slack for a late capture thread
    pcm_ = open_pcm(device_, SND_PCM_STREAM_CAPTURE, rate, channels, period, buffer, error);
    if (!pcm_) return false;
    const int err = snd_pcm_start(pcm_);
    if (err < 0) {
      error = alsa_error(device_, "cannot start capture", err);
      close();
      return false;
    }
    waiter_.attach(pcm_);
    return true;
  }

  void close() override {
    if (!pcm_) return;
    waiter_.detach();
    snd_pcm_drop(pcm_);
    snd_pcm_close(pcm_);
    pcm_ = nullptr;
  }

  long read(int16_t* out, size_t frames, int wait_ms) override {
    if (!pcm_) return -1;
    for (int attempt = 0; attempt < 2; ++attempt) {
      const snd_pcm_sframes_t avail = snd_pcm_avail_update(pcm_);
      if (avail < 0) {
        if (!recover(static_cast<int>(avail))) return -1;
        continue;
      }
      if (avail > 0) {
        const size_t n = std::min(frames, static_cast<size_t>(avail));
        // Zeroed first: a plugin that delivers no data (the null PCM) yields silence, not stale samples.
        std::memset(out, 0, n * channels_ * sizeof(int16_t));
        const snd_pcm_sframes_t r = snd_pcm_readi(pcm_, out, n);
        if (r == -EAGAIN) return 0;
        if (r < 0) {
          if (!recover(static_cast<int>(r))) return -1;
          return 0;
        }
        return static_cast<long>(r);
      }
      if (attempt == 0) waiter_.wait(wait_ms);
    }
    return 0;
  }

  void wake() override { waiter_.wake(); }
  uint32_t overruns() const override { return overruns_.load(); }

 private:
  bool recover(int err) {
    if (err == -EPIPE) ++overruns_;
    if (err != -EPIPE && err != -ESTRPIPE && err != -EINTR) return false;
    if (snd_pcm_recover(pcm_, err, 1) < 0) return false;
    return snd_pcm_start(pcm_) >= 0 || snd_pcm_state(pcm_) == SND_PCM_STATE_RUNNING;
  }

  const std::string device_;
  unsigned channels_ = 1;
  snd_pcm_t* pcm_ = nullptr;
  PcmWaiter waiter_;
  std::atomic<uint32_t> overruns_{0};
};

}  // namespace

// --------------------------------------------------------------------------
// Microphone

AlsaMic::AlsaMic(AlsaMicConfig cfg, SamplesFn on_samples, LogFn log) {
  CaptureConfig cc;
  cc.channels = cfg.channels;
  cc.channel = cfg.channel;
  cc.gain = cfg.gain;
  cc.period_ms = cfg.period_ms;
  cc.name = "alsa mic";
  engine_ = std::make_unique<CaptureEngine>(std::make_unique<AlsaSource>(cfg.device), std::move(cc),
                                            std::move(on_samples), std::move(log));
}

AlsaMic::~AlsaMic() = default;
bool AlsaMic::start(uint32_t sample_rate) { return engine_->start(sample_rate); }
void AlsaMic::stop() { engine_->stop(); }
std::string AlsaMic::last_error() const { return engine_->last_error(); }
CaptureStats AlsaMic::stats() const { return engine_->stats(); }

// --------------------------------------------------------------------------
// Mixer: one simple element, opened on first use and kept (it holds no PCM).

class AlsaSpeaker::Mixer {
 public:
  Mixer(std::string card, std::string control) : card_(card.empty() ? "default" : std::move(card)),
                                                 control_(std::move(control)) {}
  ~Mixer() {
    if (mixer_) snd_mixer_close(mixer_);
  }

  // False with a reason when the control is missing or refuses the value.
  bool set(uint8_t percent, std::string& error) {
    if (!elem_ && !open(error)) return false;
    percent = std::min<uint8_t>(percent, 100);
    int err = 0;
    long min = 0, max = 0;
    if (snd_mixer_selem_get_playback_dB_range(elem_, &min, &max) == 0 && min < max) {
      // dB-aware control: the perceptual curve, rounded down to the next step.
      err = snd_mixer_selem_set_playback_dB_all(elem_, volume_to_db100(percent, min, max), -1);
    } else if (snd_mixer_selem_get_playback_volume_range(elem_, &min, &max) == 0 && min < max) {
      // No dB information: linear over the raw steps.
      err = snd_mixer_selem_set_playback_volume_all(elem_, min + (max - min) * percent / 100);
    } else {
      error = control_ + ": no playback volume range";
      return false;
    }
    if (err < 0) {
      error = control_ + ": " + snd_strerror(err);
      return false;
    }
    if (snd_mixer_selem_has_playback_switch(elem_)) snd_mixer_selem_set_playback_switch_all(elem_, percent > 0);
    return true;
  }

 private:
  bool open(std::string& error) {
    int err = snd_mixer_open(&mixer_, 0);
    if (err >= 0) err = snd_mixer_attach(mixer_, card_.c_str());
    if (err >= 0) err = snd_mixer_selem_register(mixer_, nullptr, nullptr);
    if (err >= 0) err = snd_mixer_load(mixer_);
    if (err < 0) {
      error = "mixer " + card_ + ": " + snd_strerror(err);
      if (mixer_) snd_mixer_close(mixer_);
      mixer_ = nullptr;
      return false;
    }
    snd_mixer_selem_id_t* id = nullptr;
    snd_mixer_selem_id_alloca(&id);
    snd_mixer_selem_id_set_index(id, 0);
    snd_mixer_selem_id_set_name(id, control_.c_str());
    elem_ = snd_mixer_find_selem(mixer_, id);
    if (!elem_ || !snd_mixer_selem_has_playback_volume(elem_)) {
      error = "mixer " + card_ + ": no playback control '" + control_ + "'";
      elem_ = nullptr;
      snd_mixer_close(mixer_);
      mixer_ = nullptr;
      return false;
    }
    return true;
  }

  const std::string card_, control_;
  snd_mixer_t* mixer_ = nullptr;
  snd_mixer_elem_t* elem_ = nullptr;
};

// --------------------------------------------------------------------------
// Speaker

AlsaSpeaker::AlsaSpeaker(AlsaSpeakerConfig cfg, LogFn log) : cfg_(std::move(cfg)), log_(std::move(log)) {
  if (!cfg_.mixer_control.empty()) mixer_ = std::make_unique<Mixer>(cfg_.mixer_card, cfg_.mixer_control);
  PlaybackConfig pc;
  pc.buffer_ms = cfg_.buffer_ms;
  pc.rate = cfg_.rate;
  pc.idle_close_ms = cfg_.idle_close_ms;
  pc.name = "alsa speaker";
  engine_ = std::make_unique<PlaybackEngine>(std::make_unique<AlsaSink>(cfg_), std::move(pc), log_);
}

AlsaSpeaker::~AlsaSpeaker() = default;

bool AlsaSpeaker::begin(uint32_t sample_rate) { return engine_->begin(sample_rate); }
void AlsaSpeaker::write(const int16_t* samples, size_t count) { engine_->write(samples, count); }
void AlsaSpeaker::end() { engine_->end(); }
void AlsaSpeaker::abort() { engine_->abort(); }
bool AlsaSpeaker::busy() const { return engine_->busy(); }
size_t AlsaSpeaker::buffer_bytes() const { return engine_->buffer_bytes(); }
std::string AlsaSpeaker::last_error() const { return engine_->last_error(); }
PlaybackStats AlsaSpeaker::stats() const { return engine_->stats(); }
bool AlsaSpeaker::device_open() const { return engine_->device_open(); }
bool AlsaSpeaker::hardware_volume() const { return hw_volume_; }

void AlsaSpeaker::set_volume(uint8_t percent) {
  percent = std::min<uint8_t>(percent, 100);
  if (mixer_ && !mixer_failed_) {
    std::string err;
    if (mixer_->set(percent, err)) {
      hw_volume_ = true;
      engine_->set_gain(1.0f);
      return;
    }
    // Not retried: a missing control stays missing. The software gain takes over.
    mixer_failed_ = true;
    if (log_) log_(hg::LogLevel::Warn, "alsa speaker: " + err + "; using software volume");
  }
  hw_volume_ = false;
  engine_->set_gain(volume_gain(percent));
}

}  // namespace cz::audio
