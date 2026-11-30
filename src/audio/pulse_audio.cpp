// SPDX-License-Identifier: MIT
//
// Why the asynchronous API and not pa_simple: abort() must drop at once, and
// pa_simple_write() blocks until its whole buffer is queued, with no way to
// interrupt it from another thread. Here the playback thread only asks for the
// writable size and waits on its own condition variable, which wake() cuts
// short; the flush, the trigger for a short last stream and the latency query
// that busy() rests on are all available. The I/O stays thin: the ring, the
// thread, the volume and the stream state machine are the shared engines'.
#include "pulse_audio.hpp"

#include <pulse/pulseaudio.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <mutex>

namespace cz::audio {

namespace {

// A threaded mainloop and a connected context.
class PulseLink {
 public:
  ~PulseLink() { disconnect(nullptr); }

  bool connect(const PulseConnConfig& cfg, std::string& error) {
    disconnect(nullptr);
    timeout_ms_ = cfg.connect_timeout_ms;
    ml_ = pa_threaded_mainloop_new();
    if (!ml_) {
      error = "pulse: no mainloop";
      return false;
    }
    pa_proplist* pl = pa_proplist_new();
    pa_proplist_sets(pl, PA_PROP_APPLICATION_NAME, cfg.app_name.c_str());
    pa_proplist_sets(pl, PA_PROP_APPLICATION_ID, "hermes-gadget");
    ctx_ = pa_context_new_with_proplist(pa_threaded_mainloop_get_api(ml_), cfg.app_name.c_str(), pl);
    pa_proplist_free(pl);
    if (!ctx_ || pa_threaded_mainloop_start(ml_) < 0) {
      error = "pulse: no context";
      disconnect(nullptr);
      return false;
    }
    pa_context_set_state_callback(ctx_, &PulseLink::signal_cb, ml_);
    lock();
    const char* server = cfg.server.empty() ? nullptr : cfg.server.c_str();
    const int r = pa_context_connect(ctx_, server, PA_CONTEXT_NOAUTOSPAWN, nullptr);
    bool ok = r >= 0 && wait([&] {
      const pa_context_state_t st = pa_context_get_state(ctx_);
      return st == PA_CONTEXT_READY || !PA_CONTEXT_IS_GOOD(st);
    });
    ok = ok && pa_context_get_state(ctx_) == PA_CONTEXT_READY;
    if (!ok) {
      const int e = pa_context_errno(ctx_);
      error = "pulse: cannot connect to " + (cfg.server.empty() ? std::string("the default server") : cfg.server) +
              ": " + (e ? pa_strerror(e) : "timed out");
    }
    unlock();
    if (!ok) disconnect(nullptr);
    return ok;
  }

  // Stops the mainloop thread first; then nothing runs concurrently with the teardown.
  void disconnect(pa_stream** stream) {
    if (ml_) pa_threaded_mainloop_stop(ml_);
    if (stream && *stream) {
      pa_stream_set_state_callback(*stream, nullptr, nullptr);
      pa_stream_unref(*stream);
      *stream = nullptr;
    }
    if (ctx_) {
      pa_context_set_state_callback(ctx_, nullptr, nullptr);
      pa_context_disconnect(ctx_);
      pa_context_unref(ctx_);
      ctx_ = nullptr;
    }
    if (ml_) pa_threaded_mainloop_free(ml_);
    ml_ = nullptr;
  }

  bool connected() const { return ctx_ != nullptr; }
  pa_context* ctx() const { return ctx_; }
  pa_threaded_mainloop* ml() const { return ml_; }
  void lock() { pa_threaded_mainloop_lock(ml_); }
  void unlock() { pa_threaded_mainloop_unlock(ml_); }

  // With the lock held: waits for done(), woken by the state callbacks, at most the connect timeout.
  bool wait(const std::function<bool()>& done) {
    if (done()) return true;
    struct Timer {
      pa_threaded_mainloop* ml;
      bool expired;
    } t{ml_, false};
    pa_mainloop_api* api = pa_threaded_mainloop_get_api(ml_);
    pa_time_event* ev = pa_context_rttime_new(
        ctx_, pa_rtclock_now() + static_cast<pa_usec_t>(timeout_ms_) * PA_USEC_PER_MSEC,
        [](pa_mainloop_api*, pa_time_event*, const timeval*, void* ud) {
          auto* t = static_cast<Timer*>(ud);
          t->expired = true;
          pa_threaded_mainloop_signal(t->ml, 0);
        },
        &t);
    while (!done() && !t.expired) pa_threaded_mainloop_wait(ml_);
    if (ev) api->time_free(ev);
    return done();
  }

  static void signal_cb(pa_context*, void* ml) { pa_threaded_mainloop_signal(static_cast<pa_threaded_mainloop*>(ml), 0); }
  static void stream_signal_cb(pa_stream*, void* ml) {
    pa_threaded_mainloop_signal(static_cast<pa_threaded_mainloop*>(ml), 0);
  }

 private:
  pa_threaded_mainloop* ml_ = nullptr;
  pa_context* ctx_ = nullptr;
  unsigned timeout_ms_ = 2000;
};

bool stream_ready(pa_stream* s) { return s && pa_stream_get_state(s) == PA_STREAM_READY; }

// Connects a stream and waits until it is ready. Called with the lock held.
bool wait_stream(PulseLink& link, pa_stream* s, const char* what, std::string& error) {
  const bool ok = link.wait([&] {
    const pa_stream_state_t st = pa_stream_get_state(s);
    return st == PA_STREAM_READY || !PA_STREAM_IS_GOOD(st);
  }) && stream_ready(s);
  if (!ok) {
    const int e = pa_context_errno(link.ctx());
    error = std::string("pulse: ") + what + " stream failed: " + (e ? pa_strerror(e) : "timed out");
  }
  return ok;
}

// Waits on a flag a mainloop callback sets; wake() cuts it short.
class Notifier {
 public:
  void notify() {
    {
      std::lock_guard<std::mutex> lk(m_);
      flag_ = true;
    }
    cv_.notify_all();
  }
  void wait(int wait_ms) {
    std::unique_lock<std::mutex> lk(m_);
    cv_.wait_for(lk, std::chrono::milliseconds(wait_ms), [&] { return flag_; });
    flag_ = false;
  }

 private:
  std::mutex m_;
  std::condition_variable cv_;
  bool flag_ = false;
};

class PulseSink final : public PlaybackSink {
 public:
  explicit PulseSink(PulseSpeakerConfig cfg) : cfg_(std::move(cfg)) {}
  ~PulseSink() override { close(); }

  bool open(uint32_t rate, std::string& error) override {
    close();
    if (!link_.connect(cfg_.conn, error)) return false;
    rate_ = rate;
    period_frames_ = std::max<size_t>(1, static_cast<size_t>(rate) * cfg_.period_ms / 1000);
    const pa_sample_spec ss{PA_SAMPLE_S16LE, rate, 1};
    pa_proplist* pl = pa_proplist_new();
    if (!cfg_.conn.role.empty()) pa_proplist_sets(pl, PA_PROP_MEDIA_ROLE, cfg_.conn.role.c_str());
    link_.lock();
    stream_ = pa_stream_new_with_proplist(link_.ctx(), "speaker", &ss, nullptr, pl);
    pa_proplist_free(pl);
    bool ok = stream_ != nullptr;
    if (ok) {
      pa_stream_set_state_callback(stream_, &PulseLink::stream_signal_cb, link_.ml());
      pa_stream_set_write_callback(stream_, [](pa_stream*, size_t, void* ud) { static_cast<PulseSink*>(ud)->room_.notify(); }, this);
      pa_stream_set_underflow_callback(stream_, [](pa_stream* s, void* ud) {
        auto* self = static_cast<PulseSink*>(ud);
        if (!self->draining_) {
          ++self->underflows_;
          return;
        }
        // Running empty after the last write is the end of the stream: it has
        // played out once the sink has played what it holds.
        const pa_timing_info* ti = pa_stream_get_timing_info(s);
        const pa_usec_t sink = ti ? ti->sink_usec : 0;
        self->played_out_at_ = static_cast<int64_t>(pa_rtclock_now() + sink);
      }, this);
      const uint32_t period_bytes = static_cast<uint32_t>(period_frames_ * 2);
      pa_buffer_attr attr{};
      attr.maxlength = static_cast<uint32_t>(-1);
      attr.tlength = std::max<uint32_t>(2 * period_bytes, rate * cfg_.latency_ms / 1000 * 2);
      attr.prebuf = std::min(attr.tlength, 2 * period_bytes);
      attr.minreq = period_bytes;
      attr.fragsize = static_cast<uint32_t>(-1);
      const auto flags = static_cast<pa_stream_flags_t>(PA_STREAM_ADJUST_LATENCY | PA_STREAM_AUTO_TIMING_UPDATE |
                                                        PA_STREAM_INTERPOLATE_TIMING);
      const char* dev = cfg_.sink.empty() ? nullptr : cfg_.sink.c_str();
      ok = pa_stream_connect_playback(stream_, dev, &attr, flags, nullptr, nullptr) >= 0 &&
           wait_stream(link_, stream_, "playback", error);
    } else {
      error = "pulse: cannot create the playback stream";
    }
    link_.unlock();
    if (!ok) close();
    return ok;
  }

  void close() override {
    if (link_.connected()) link_.disconnect(&stream_);
    draining_ = false;
  }

  bool is_open() const override { return link_.connected(); }

  long room(int wait_ms) override {
    long n = writable();
    if (n < 0 || static_cast<size_t>(n) >= period_frames_) return n;
    room_.wait(wait_ms);
    return writable();
  }

  long write(const int16_t* mono, size_t frames) override {
    if (!link_.connected()) return -1;
    link_.lock();
    const int r = stream_ready(stream_) ? pa_stream_write(stream_, mono, frames * 2, nullptr, 0, PA_SEEK_RELATIVE) : -1;
    link_.unlock();
    return r < 0 ? -1 : static_cast<long>(frames);
  }

  void kick() override {
    if (draining_ || !link_.connected()) return;
    played_out_at_ = -1;
    draining_ = true;
    link_.lock();
    if (stream_ready(stream_))
      if (pa_operation* op = pa_stream_trigger(stream_, nullptr, nullptr)) pa_operation_unref(op);
    link_.unlock();
  }

  long pending_frames() override {
    if (!link_.connected()) return -1;
    const int64_t at = played_out_at_;
    if (draining_ && at >= 0) {
      // PipeWire keeps reporting the sink's latency after the end; the underflow is the better signal.
      const int64_t left = at - static_cast<int64_t>(pa_rtclock_now());
      return left > 0 ? static_cast<long>(left * rate_ / 1000000 + 1) : 0;
    }
    link_.lock();
    long r = -1;
    if (stream_ready(stream_)) {
      pa_usec_t us = 0;
      int negative = 0;
      if (pa_stream_get_latency(stream_, &us, &negative) < 0) r = 1;  // no timing data yet: not played out
      else r = negative ? 0 : static_cast<long>(us * rate_ / 1000000);
    }
    link_.unlock();
    return r;
  }

  void drop() override {
    if (!link_.connected()) return;
    link_.lock();
    if (stream_ready(stream_))
      if (pa_operation* op = pa_stream_flush(stream_, nullptr, nullptr)) pa_operation_unref(op);
    link_.unlock();
    draining_ = false;
  }

  void wake() override { room_.notify(); }
  void stream_begin(uint32_t) override {
    draining_ = false;
    played_out_at_ = -1;
  }
  uint32_t device_errors() const override { return underflows_.load(); }

 private:
  long writable() {
    if (!link_.connected()) return -1;
    link_.lock();
    long r = -1;
    if (stream_ready(stream_)) {
      const size_t b = pa_stream_writable_size(stream_);
      r = b == static_cast<size_t>(-1) ? -1 : static_cast<long>(b / 2);
    }
    link_.unlock();
    return r;
  }

  const PulseSpeakerConfig cfg_;
  PulseLink link_;
  pa_stream* stream_ = nullptr;
  uint32_t rate_ = 16000;
  size_t period_frames_ = 320;
  Notifier room_;
  std::atomic<bool> draining_{false};
  std::atomic<int64_t> played_out_at_{-1};  // pa_rtclock time the stream has played out, after the final underflow
  std::atomic<uint32_t> underflows_{0};
};

class PulseSource final : public CaptureSource {
 public:
  explicit PulseSource(PulseMicConfig cfg) : cfg_(std::move(cfg)) {}
  ~PulseSource() override { close(); }

  bool open(uint32_t rate, unsigned channels, size_t period_frames, std::string& error) override {
    close();
    if (channels == 0 || channels > PA_CHANNELS_MAX) {
      error = "pulse: unsupported channel count";
      return false;
    }
    if (!link_.connect(cfg_.conn, error)) return false;
    frame_bytes_ = channels * 2;
    const pa_sample_spec ss{PA_SAMPLE_S16LE, rate, static_cast<uint8_t>(channels)};
    pa_channel_map map;
    pa_channel_map_init_extend(&map, channels, PA_CHANNEL_MAP_DEFAULT);
    pa_proplist* pl = pa_proplist_new();
    if (!cfg_.conn.role.empty()) pa_proplist_sets(pl, PA_PROP_MEDIA_ROLE, cfg_.conn.role.c_str());
    link_.lock();
    stream_ = pa_stream_new_with_proplist(link_.ctx(), "microphone", &ss, &map, pl);
    pa_proplist_free(pl);
    bool ok = stream_ != nullptr;
    if (ok) {
      pa_stream_set_state_callback(stream_, &PulseLink::stream_signal_cb, link_.ml());
      pa_stream_set_read_callback(stream_, [](pa_stream*, size_t, void* ud) { static_cast<PulseSource*>(ud)->readable_.notify(); }, this);
      pa_stream_set_overflow_callback(stream_, [](pa_stream*, void* ud) { ++static_cast<PulseSource*>(ud)->overruns_; }, this);
      pa_buffer_attr attr{};
      attr.maxlength = static_cast<uint32_t>(-1);
      attr.fragsize = static_cast<uint32_t>(period_frames * frame_bytes_);
      attr.tlength = attr.prebuf = attr.minreq = static_cast<uint32_t>(-1);
      const char* dev = cfg_.source.empty() ? nullptr : cfg_.source.c_str();
      ok = pa_stream_connect_record(stream_, dev, &attr, PA_STREAM_ADJUST_LATENCY) >= 0 &&
           wait_stream(link_, stream_, "record", error);
    } else {
      error = "pulse: cannot create the record stream";
    }
    link_.unlock();
    if (!ok) close();
    return ok;
  }

  void close() override {
    if (link_.connected()) link_.disconnect(&stream_);  // a fragment still peeked goes with the stream
    frag_ = nullptr;
    frag_len_ = frag_off_ = 0;
  }

  long read(int16_t* out, size_t frames, int wait_ms) override {
    if (!link_.connected()) return -1;
    const size_t want = frames * frame_bytes_;
    size_t got = 0;
    auto* dst = reinterpret_cast<uint8_t*>(out);
    for (int attempt = 0; attempt < 2; ++attempt) {
      link_.lock();
      if (!stream_ready(stream_)) {
        link_.unlock();
        return -1;
      }
      while (got < want) {
        if (frag_len_ == 0) {
          const void* data = nullptr;
          size_t n = 0;
          if (pa_stream_peek(stream_, &data, &n) < 0) {
            link_.unlock();
            return -1;
          }
          if (n == 0) break;  // nothing buffered
          frag_ = static_cast<const uint8_t*>(data);  // null: a hole, read as silence
          frag_len_ = n;
          frag_off_ = 0;
        }
        const size_t c = std::min(want - got, frag_len_ - frag_off_);
        if (frag_) std::memcpy(dst + got, frag_ + frag_off_, c);
        else std::memset(dst + got, 0, c);
        got += c;
        frag_off_ += c;
        if (frag_off_ == frag_len_) {
          pa_stream_drop(stream_);
          frag_ = nullptr;
          frag_len_ = frag_off_ = 0;
        }
      }
      link_.unlock();
      if (got > 0 || attempt == 1) break;
      readable_.wait(wait_ms);
    }
    return static_cast<long>(got / frame_bytes_);
  }

  void wake() override { readable_.notify(); }
  uint32_t overruns() const override { return overruns_.load(); }

 private:
  const PulseMicConfig cfg_;
  PulseLink link_;
  pa_stream* stream_ = nullptr;
  size_t frame_bytes_ = 2;
  const uint8_t* frag_ = nullptr;
  size_t frag_len_ = 0, frag_off_ = 0;
  Notifier readable_;
  std::atomic<uint32_t> overruns_{0};
};

}  // namespace

// --------------------------------------------------------------------------

PulseMic::PulseMic(PulseMicConfig cfg, SamplesFn on_samples, LogFn log) {
  CaptureConfig cc;
  cc.channels = cfg.channels;
  cc.channel = cfg.channel;
  cc.gain = cfg.gain;
  cc.period_ms = cfg.period_ms;
  cc.name = "pulse mic";
  engine_ = std::make_unique<CaptureEngine>(std::make_unique<PulseSource>(std::move(cfg)), std::move(cc),
                                            std::move(on_samples), std::move(log));
}
PulseMic::~PulseMic() = default;
bool PulseMic::start(uint32_t sample_rate) { return engine_->start(sample_rate); }
void PulseMic::stop() { engine_->stop(); }
std::string PulseMic::last_error() const { return engine_->last_error(); }
CaptureStats PulseMic::stats() const { return engine_->stats(); }

PulseSpeaker::PulseSpeaker(PulseSpeakerConfig cfg, LogFn log) {
  PlaybackConfig pc;
  pc.buffer_ms = cfg.buffer_ms;
  pc.rate = cfg.rate;
  pc.idle_close_ms = cfg.idle_close_ms;
  pc.open_timeout_ms = cfg.conn.connect_timeout_ms * 2 + 500;  // connect, then the stream
  pc.name = "pulse speaker";
  engine_ = std::make_unique<PlaybackEngine>(std::make_unique<PulseSink>(std::move(cfg)), std::move(pc), std::move(log));
}
PulseSpeaker::~PulseSpeaker() = default;
bool PulseSpeaker::begin(uint32_t sample_rate) { return engine_->begin(sample_rate); }
void PulseSpeaker::write(const int16_t* samples, size_t count) { engine_->write(samples, count); }
void PulseSpeaker::end() { engine_->end(); }
void PulseSpeaker::abort() { engine_->abort(); }
bool PulseSpeaker::busy() const { return engine_->busy(); }
void PulseSpeaker::set_volume(uint8_t percent) { engine_->set_gain(volume_gain(percent)); }
size_t PulseSpeaker::buffer_bytes() const { return engine_->buffer_bytes(); }
std::string PulseSpeaker::last_error() const { return engine_->last_error(); }
PlaybackStats PulseSpeaker::stats() const { return engine_->stats(); }
bool PulseSpeaker::device_open() const { return engine_->device_open(); }

}  // namespace cz::audio
