// SPDX-License-Identifier: MIT
#include "wav_file_audio.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <vector>

#include "wav_io.hpp"

namespace cz::audio {

namespace {
using Clock = std::chrono::steady_clock;

Clock::duration seconds_f(double s) {
  return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(s));
}
}  // namespace

// --------------------------------------------------------------------------
// Microphone

class WavFileMic::Source final : public CaptureSource {
 public:
  explicit Source(std::string path) : path_(std::move(path)) {}

  bool open(uint32_t rate, unsigned channels, size_t period_frames, std::string& error) override {
    (void)period_frames;
    if (channels != 1) {
      error = "the file microphone delivers mono";
      return false;
    }
    WavData wav;
    if (!read_wav(path_, wav, error)) return false;
    std::vector<int16_t> mono = to_mono(wav.samples, wav.channels);
    std::lock_guard<std::mutex> lk(m_);
    samples_ = resample_linear(mono, wav.rate, rate);
    rate_ = rate;
    pos_ = 0;
    delivered_ = 0;
    started_ = false;
    woken_ = false;
    exhausted_ = samples_.empty();
    return true;
  }

  void close() override {
    std::lock_guard<std::mutex> lk(m_);
    samples_.clear();
    samples_.shrink_to_fit();
  }

  // Real time: frame k is due at t0 + k / rate, so blocks never drift.
  long read(int16_t* out, size_t frames, int wait_ms) override {
    std::unique_lock<std::mutex> lk(m_);
    const Clock::time_point now = Clock::now();
    if (!started_) {
      t0_ = now;
      started_ = true;
    }
    const Clock::time_point due = t0_ + seconds_f(static_cast<double>(delivered_ + frames) / rate_);
    if (now < due) {
      const Clock::time_point until = std::min(due, now + std::chrono::milliseconds(wait_ms));
      cv_.wait_until(lk, until, [&] { return woken_; });
      woken_ = false;
      if (Clock::now() < due) return 0;
    }
    for (size_t i = 0; i < frames; ++i) out[i] = pos_ < samples_.size() ? samples_[pos_++] : 0;
    delivered_ += frames;
    if (pos_ >= samples_.size()) exhausted_ = true;
    return static_cast<long>(frames);
  }

  void wake() override {
    std::lock_guard<std::mutex> lk(m_);
    woken_ = true;
    cv_.notify_all();
  }

  bool exhausted() const { return exhausted_; }

 private:
  const std::string path_;
  std::mutex m_;
  std::condition_variable cv_;
  std::vector<int16_t> samples_;
  uint32_t rate_ = 16000;
  size_t pos_ = 0;
  uint64_t delivered_ = 0;
  bool started_ = false, woken_ = false;
  Clock::time_point t0_;
  std::atomic<bool> exhausted_{false};
};

WavFileMic::WavFileMic(std::string path, SamplesFn on_samples, LogFn log) {
  auto src = std::make_unique<Source>(std::move(path));
  source_ = src.get();
  CaptureConfig cc;
  cc.name = "wav mic";
  engine_ = std::make_unique<CaptureEngine>(std::move(src), std::move(cc), std::move(on_samples), std::move(log));
}

WavFileMic::~WavFileMic() = default;
bool WavFileMic::start(uint32_t sample_rate) {
  engine_->stop();  // every start plays the file from its beginning
  return engine_->start(sample_rate);
}
void WavFileMic::stop() { engine_->stop(); }
std::string WavFileMic::last_error() const { return engine_->last_error(); }
bool WavFileMic::exhausted() const { return source_->exhausted(); }
CaptureStats WavFileMic::stats() const { return engine_->stats(); }

// --------------------------------------------------------------------------
// Speaker

class WavFileSpeaker::Sink final : public PlaybackSink {
 public:
  Sink(std::string path, unsigned device_ms, LogFn log)
      : path_(std::move(path)), device_ms_(std::max(10u, device_ms)), log_(std::move(log)) {}
  ~Sink() override { close(); }

  bool open(uint32_t rate, std::string& error) override {
    (void)error;
    std::lock_guard<std::mutex> lk(m_);
    rate_ = rate;
    cap_ = static_cast<double>(rate) * device_ms_ / 1000.0;
    period_ = std::max(1.0, rate * 0.02);
    queued_ = 0;
    last_ = Clock::now();
    open_ = true;
    return true;
  }

  void close() override {
    std::lock_guard<std::mutex> lk(m_);
    finish_file();
    open_ = false;
  }

  bool is_open() const override {
    std::lock_guard<std::mutex> lk(m_);
    return open_;
  }

  long room(int wait_ms) override {
    std::unique_lock<std::mutex> lk(m_);
    advance();
    double room = cap_ - queued_;
    if (room >= period_) return static_cast<long>(room);
    const Clock::duration need = seconds_f((period_ - room) / rate_);
    const Clock::duration limit = std::chrono::milliseconds(wait_ms);
    cv_.wait_for(lk, std::min(need, limit), [&] { return woken_; });
    woken_ = false;
    advance();
    room = cap_ - queued_;
    return room > 0 ? static_cast<long>(room) : 0;
  }

  long write(const int16_t* mono, size_t frames) override {
    std::lock_guard<std::mutex> lk(m_);
    advance();
    if (writer_.is_open() && !writer_.append(mono, frames) && !write_warned_) {
      write_warned_ = true;
      if (log_) log_(hg::LogLevel::Error, "wav speaker: cannot write " + writer_.path());
    }
    queued_ += static_cast<double>(frames);
    stream_frames_ += frames;
    return static_cast<long>(frames);
  }

  long pending_frames() override {
    std::lock_guard<std::mutex> lk(m_);
    advance();
    return static_cast<long>(std::ceil(queued_));
  }

  void drop() override {
    std::lock_guard<std::mutex> lk(m_);
    advance();
    // What the device had not played yet never reached the listener.
    const uint64_t unplayed = static_cast<uint64_t>(std::ceil(queued_));
    const uint64_t played = stream_frames_ > unplayed ? stream_frames_ - unplayed : 0;
    writer_.truncate(played);
    stream_frames_ = played;
    queued_ = 0;
  }

  void wake() override {
    std::lock_guard<std::mutex> lk(m_);
    woken_ = true;
    cv_.notify_all();
  }

  void stream_begin(uint32_t rate) override {
    std::lock_guard<std::mutex> lk(m_);
    finish_file();
    const std::string name = file_name_locked(++counter_);
    std::string err;
    write_warned_ = false;
    stream_frames_ = 0;
    if (!writer_.open(name, rate, 1, err) && log_) log_(hg::LogLevel::Error, "wav speaker: " + err);
  }

  void stream_end(bool aborted) override {
    (void)aborted;
    std::lock_guard<std::mutex> lk(m_);
    finish_file();
  }

  unsigned files_written() const {
    std::lock_guard<std::mutex> lk(m_);
    return files_;
  }

  std::string file_name(unsigned n) const {
    std::lock_guard<std::mutex> lk(m_);
    return file_name_locked(n);
  }

 private:
  // The simulated device plays `queued_` down in real time.
  void advance() {
    const Clock::time_point now = Clock::now();
    const double played = std::chrono::duration<double>(now - last_).count() * rate_;
    queued_ = std::max(0.0, queued_ - played);
    last_ = now;
  }

  void finish_file() {
    if (!writer_.is_open()) return;
    writer_.close();
    ++files_;
  }

  std::string file_name_locked(unsigned n) const {
    std::string base = path_;
    if (base.size() >= 4) {
      std::string ext = base.substr(base.size() - 4);
      std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (ext == ".wav") base.resize(base.size() - 4);
    }
    char num[16];
    std::snprintf(num, sizeof num, "-%03u.wav", n);
    return base + num;
  }

  const std::string path_;
  const unsigned device_ms_;
  LogFn log_;
  mutable std::mutex m_;
  std::condition_variable cv_;
  bool open_ = false, woken_ = false, write_warned_ = false;
  uint32_t rate_ = 16000;
  double cap_ = 0, period_ = 1, queued_ = 0;
  Clock::time_point last_;
  WavWriter writer_;
  uint64_t stream_frames_ = 0;
  unsigned counter_ = 0, files_ = 0;
};

WavFileSpeaker::WavFileSpeaker(std::string path, LogFn log, WavFileSpeakerOptions options) {
  auto sink = std::make_unique<Sink>(std::move(path), options.device_ms, log);
  sink_ = sink.get();
  PlaybackConfig pc;
  pc.buffer_ms = options.buffer_ms;
  pc.rate = options.rate;
  pc.idle_close_ms = options.idle_close_ms;
  pc.name = "wav speaker";
  engine_ = std::make_unique<PlaybackEngine>(std::move(sink), std::move(pc), std::move(log));
}

WavFileSpeaker::~WavFileSpeaker() = default;
bool WavFileSpeaker::begin(uint32_t sample_rate) { return engine_->begin(sample_rate); }
void WavFileSpeaker::write(const int16_t* samples, size_t count) { engine_->write(samples, count); }
void WavFileSpeaker::end() { engine_->end(); }
void WavFileSpeaker::abort() { engine_->abort(); }
bool WavFileSpeaker::busy() const { return engine_->busy(); }
void WavFileSpeaker::set_volume(uint8_t percent) { engine_->set_gain(volume_gain(percent)); }
size_t WavFileSpeaker::buffer_bytes() const { return engine_->buffer_bytes(); }
unsigned WavFileSpeaker::files_written() const { return sink_->files_written(); }
std::string WavFileSpeaker::file_name(unsigned n) const { return sink_->file_name(n); }
PlaybackStats WavFileSpeaker::stats() const { return engine_->stats(); }
std::string WavFileSpeaker::last_error() const { return engine_->last_error(); }
bool WavFileSpeaker::device_open() const { return engine_->device_open(); }

}  // namespace cz::audio
