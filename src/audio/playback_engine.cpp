// SPDX-License-Identifier: MIT
#include "playback_engine.hpp"

#include <algorithm>
#include <chrono>
#include <vector>

#include "speaker_underruns.hpp"  // SDK firmware/drivers: gap accounting shared with the ESP32 ports

namespace cz::audio {

namespace {
constexpr int kRoomWaitMs = 50;          // longest wait for device room before re-checking the state
constexpr size_t kChunkFrames = 2048;    // most frames handed to the device at once
constexpr uint32_t kDrainStallMs = 2000; // a drain that makes no progress this long is dropped
constexpr uint32_t kSettleMarginMs = 200; // see "settled" in run()
}  // namespace

uint32_t PlaybackEngine::now_ms() {
  using namespace std::chrono;
  return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

PlaybackEngine::PlaybackEngine(std::unique_ptr<PlaybackSink> sink, PlaybackConfig cfg, LogFn log)
    : sink_(std::move(sink)),
      cfg_(std::move(cfg)),
      log_(std::move(log)),
      ring_(static_cast<size_t>(cfg_.buffer_ms) * cfg_.max_rate / 1000) {
  ring_.reset(static_cast<size_t>(cfg_.buffer_ms) * std::min(cfg_.rate, cfg_.max_rate) / 1000);
  thread_ = std::thread([this] { run(); });
}

PlaybackEngine::~PlaybackEngine() {
  {
    std::lock_guard<std::mutex> lk(mu_);
    quit_ = true;
  }
  cv_.notify_all();
  done_cv_.notify_all();
  sink_->wake();
  if (thread_.joinable()) thread_.join();
  if (sink_->is_open()) sink_->close();
}

void PlaybackEngine::log(hg::LogLevel level, const std::string& msg) const {
  if (log_) log_(level, cfg_.name + ": " + msg);
}

bool PlaybackEngine::begin(uint32_t rate) {
  std::unique_lock<std::mutex> lk(mu_);
  if (rate == 0 || rate > cfg_.max_rate) {
    last_error_ = "unsupported rate " + std::to_string(rate) + " Hz (at most " + std::to_string(cfg_.max_rate) + ")";
    return false;
  }
  if (open_ || draining_ || !ring_.empty() || device_holds_) abort_locked();
  if (!good_rates_.count(rate)) {
    // First use of this rate: open the device now so an unusable rate is refused here.
    req_rate_ = rate;
    const uint64_t req = ++open_req_;
    cv_.notify_all();
    sink_->wake();
    const bool answered = done_cv_.wait_for(lk, std::chrono::milliseconds(cfg_.open_timeout_ms),
                                            [&] { return open_done_ >= req || quit_; });
    if (quit_) return false;
    if (!answered) {
      last_error_ = "opening the device timed out";
      return false;
    }
    if (!open_ok_) return false;  // last_error_ says why
    good_rates_.insert(rate);
  }
  ring_.reset(static_cast<size_t>(cfg_.buffer_ms) * rate / 1000);
  stream_rate_ = rate;
  ++gen_;
  open_ = true;
  draining_ = false;
  warned_full_ = false;
  stream_dropped_ = 0;
  ++stats_.streams;
  cv_.notify_all();
  return true;
}

void PlaybackEngine::write(const int16_t* samples, size_t count) {
  if (!samples || count == 0) return;
  bool warn = false;
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (!open_) return;
    const size_t pushed = ring_.push(samples, count);
    stats_.frames_queued += pushed;
    if (pushed < count) {
      stats_.frames_dropped += count - pushed;
      stream_dropped_ += count - pushed;
      warn = !warned_full_;
      warned_full_ = true;
    }
  }
  cv_.notify_all();
  if (warn) log(hg::LogLevel::Warn, "playback buffer full, dropping new audio");
}

void PlaybackEngine::end() {
  std::lock_guard<std::mutex> lk(mu_);
  if (!open_) return;
  open_ = false;
  draining_ = true;
  cv_.notify_all();
}

void PlaybackEngine::abort() {
  std::lock_guard<std::mutex> lk(mu_);
  abort_locked();
}

void PlaybackEngine::abort_locked() {
  ring_.clear();
  open_ = false;
  draining_ = false;
  if (device_holds_) drop_req_ = true;
  ++gen_;
  cv_.notify_all();
  sink_->wake();
}

bool PlaybackEngine::busy() const {
  std::lock_guard<std::mutex> lk(mu_);
  return open_ || draining_ || !ring_.empty() || device_holds_ || drop_req_;
}

void PlaybackEngine::set_gain(float gain) {
  std::lock_guard<std::mutex> lk(mu_);
  gain_ = std::clamp(gain, 0.0f, 1.0f);
}

size_t PlaybackEngine::buffer_bytes() const {
  std::lock_guard<std::mutex> lk(mu_);
  const uint32_t rate = stream_rate_ ? stream_rate_ : std::min(cfg_.rate, cfg_.max_rate);
  const size_t samples = std::min(ring_.storage(), static_cast<size_t>(cfg_.buffer_ms) * rate / 1000);
  return samples * sizeof(int16_t);
}

PlaybackStats PlaybackEngine::stats() const {
  std::lock_guard<std::mutex> lk(mu_);
  PlaybackStats s = stats_;
  s.device_errors += sink_->device_errors();
  return s;
}

std::string PlaybackEngine::last_error() const {
  std::lock_guard<std::mutex> lk(mu_);
  return last_error_;
}

bool PlaybackEngine::device_open() const {
  std::lock_guard<std::mutex> lk(mu_);
  return device_open_;
}

// Playback thread only, called without the lock.
bool PlaybackEngine::open_device(uint32_t rate, std::string& error) {
  if (sink_->is_open()) sink_->close();
  {
    std::lock_guard<std::mutex> lk(mu_);
    device_open_ = false;
  }
  if (!sink_->open(rate, error)) {
    if (error.empty()) error = "device unavailable";
    return false;
  }
  std::lock_guard<std::mutex> lk(mu_);
  device_open_ = true;
  ++stats_.device_opens;
  return true;
}

void PlaybackEngine::run() {
  std::vector<int16_t> chunk(kChunkFrames);
  uint32_t sink_rate = 0;       // the rate the sink is open at
  uint64_t prefilled_gen = 0;   // the stream whose prefill is done
  uint64_t announced_gen = 0;   // the stream the sink was told about (stream_begin)
  uint32_t idle_since = now_ms();
  uint64_t drain_gen = 0;       // the stream being drained, its last pending_frames() and when that changed
  long drain_pending = -1;
  uint32_t drain_moved = 0;
  hg::SpeakerUnderruns gaps;

  std::unique_lock<std::mutex> lk(mu_);
  // The device failed mid-stream: close it, end the stream, refuse the rate
  // until it opens again. Called with the lock held; returns with it held.
  auto device_failed = [&](const std::string& what, uint32_t rate) {
    const bool announced = announced_gen != 0;
    announced_gen = 0;
    ++stats_.device_errors;
    good_rates_.erase(rate);
    last_error_ = what;
    ring_.clear();
    open_ = draining_ = device_holds_ = false;
    ++gen_;
    lk.unlock();
    gaps.finish();
    if (announced) sink_->stream_end(true);
    sink_->close();
    sink_rate = 0;
    log(hg::LogLevel::Error, what);
    lk.lock();
    device_open_ = false;
    idle_since = now_ms();
  };

  for (;;) {
    if (quit_) break;

    if (drop_req_) {
      drop_req_ = false;
      device_holds_ = false;
      const bool announced = announced_gen != 0;
      announced_gen = 0;
      lk.unlock();
      gaps.finish();  // an aborted stream is not reported
      if (sink_->is_open()) sink_->drop();
      if (announced) sink_->stream_end(true);
      lk.lock();
      idle_since = now_ms();
      continue;
    }

    if (open_req_ != open_done_) {
      const uint64_t req = open_req_;
      const uint32_t rate = req_rate_;
      lk.unlock();
      std::string err;
      bool ok = sink_->is_open() && sink_rate == rate;
      if (!ok) {
        ok = open_device(rate, err);
        sink_rate = ok ? rate : 0;
      }
      lk.lock();
      open_done_ = req;
      open_ok_ = ok;
      if (!ok) last_error_ = err;
      idle_since = now_ms();
      done_cv_.notify_all();
      continue;
    }

    const uint64_t gen = gen_;
    const bool have = !ring_.empty();
    const size_t prefill = static_cast<size_t>(cfg_.prefill_ms) * stream_rate_ / 1000;
    if (have && (prefilled_gen == gen || draining_ || ring_.size() >= prefill)) {
      prefilled_gen = gen;
      const uint32_t rate = stream_rate_;
      lk.unlock();
      if (!sink_->is_open() || sink_rate != rate) {
        std::string err;
        const bool ok = open_device(rate, err);
        sink_rate = ok ? rate : 0;
        if (!ok) {
          lk.lock();
          if (gen == gen_) device_failed("device unavailable: " + err, rate);
          continue;
        }
      }
      const long room = sink_->room(kRoomWaitMs);
      lk.lock();
      if (room < 0) {
        device_failed("device failed while playing", rate);
        continue;
      }
      if (gen != gen_ || drop_req_ || quit_ || open_req_ != open_done_ || room == 0) continue;
      const size_t n = ring_.pop(chunk.data(), std::min(static_cast<size_t>(room), chunk.size()));
      if (n == 0) continue;
      device_holds_ = true;
      const float gain = gain_;
      const bool announce = announced_gen != gen;
      announced_gen = gen;
      lk.unlock();
      if (announce) sink_->stream_begin(rate);
      gaps.resumed(now_ms());
      apply_gain(chunk.data(), n, gain);
      const long w = sink_->write(chunk.data(), n);
      lk.lock();
      if (w < 0) {
        device_failed("device failed while playing", rate);
        continue;
      }
      stats_.frames_written += static_cast<uint64_t>(w);
      continue;
    }

    // Below this point nothing is handed to the device right now.
    if (!have && open_ && device_holds_) gaps.ran_dry(now_ms());

    if (draining_ && !have) {
      if (!device_holds_) {  // nothing of this stream reached the device
        draining_ = false;
        idle_since = now_ms();
        continue;
      }
      const uint32_t rate = stream_rate_;
      lk.unlock();
      sink_->kick();
      const long pending = sink_->pending_frames();
      lk.lock();
      if (gen != gen_ || drop_req_ || quit_) continue;
      const uint32_t now = now_ms();
      if (drain_gen != gen || pending != drain_pending) {
        drain_gen = gen;
        drain_pending = pending;
        drain_moved = now;
      } else if (pending > 0 && now - drain_moved > kDrainStallMs) {
        // The device stopped consuming (a stalled server, a stuck stream): give up on the rest.
        drop_req_ = true;
        draining_ = false;
        lk.unlock();
        log(hg::LogLevel::Warn, "playback stalled while draining, dropping the rest");
        lk.lock();
        continue;
      }
      // A count that has not moved for longer than it takes to play is no audio
      // waiting (PipeWire's pulse server reports its sink latency after the end):
      // played out. The drop below only clears what a stuck device might hold.
      const uint32_t pending_ms = static_cast<uint32_t>(pending * 1000 / static_cast<long>(rate ? rate : 1));
      bool settled = false;
      if (pending > 0 && now - drain_moved > pending_ms + kSettleMarginMs) {
        settled = true;
        lk.unlock();
        sink_->drop();
        lk.lock();
        if (gen != gen_ || drop_req_ || quit_) continue;
      }
      if (pending <= 0 || settled) {
        draining_ = false;
        device_holds_ = false;
        const bool announced = announced_gen != 0;
        announced_gen = 0;
        const hg::SpeakerUnderruns::Totals t = gaps.finish();
        stats_.underruns += t.count;
        stats_.underrun_ms += t.total_ms;
        const uint64_t dropped = stream_dropped_;
        lk.unlock();
        if (announced) sink_->stream_end(false);
        const std::string msg = "playback ended: " + std::to_string(t.count) + " underruns, " +
                                std::to_string(t.total_ms) + " ms in total, longest " + std::to_string(t.longest_ms) +
                                " ms; " + std::to_string(dropped) + " samples dropped (buffer full)";
        log(t.count || dropped ? hg::LogLevel::Info : hg::LogLevel::Debug, msg);
        lk.lock();
        idle_since = now_ms();
        continue;
      }
      const long wait = std::clamp<long>(pending * 1000 / static_cast<long>(rate ? rate : 1), 1, 20);
      cv_.wait_for(lk, std::chrono::milliseconds(wait));
      continue;
    }

    if (!open_ && !draining_ && !have && sink_->is_open()) {
      const uint32_t idle = now_ms() - idle_since;
      if (idle >= cfg_.idle_close_ms) {
        lk.unlock();
        sink_->close();
        lk.lock();
        device_open_ = false;
        sink_rate = 0;
        continue;
      }
      cv_.wait_for(lk, std::chrono::milliseconds(cfg_.idle_close_ms - idle));
      continue;
    }

    cv_.wait(lk);  // a stream waiting for audio (or its prefill), or nothing at all
  }
}

}  // namespace cz::audio
