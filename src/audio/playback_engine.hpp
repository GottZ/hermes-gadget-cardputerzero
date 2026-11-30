// SPDX-License-Identifier: MIT
// Backend-independent speaker: the hg::AudioOut semantics (non-blocking write
// into a ring, end() plays the rest, abort() drops at once, busy() until played
// out, begin() right after abort() keeps everything written after it), the
// playback thread, prefill, software volume, idle close and the statistics.
// A PlaybackSink does the device I/O; ALSA, PulseAudio and the WAV file speaker
// are sinks, so all of this logic is shared and tested without hardware.
#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>

#include "audio_common.hpp"
#include "sample_ring.hpp"

namespace cz::audio {

// Device side of a speaker. Every method except wake() runs on the playback
// thread only; wake() may be called from any thread at any time, also while the
// sink is closed.
class PlaybackSink {
 public:
  virtual ~PlaybackSink() = default;
  // Opens the device for mono PCM16 at `rate`. False with a reason in `error`.
  virtual bool open(uint32_t rate, std::string& error) = 0;
  virtual void close() = 0;
  virtual bool is_open() const = 0;
  // Frames the device takes now. When it takes none, waits up to wait_ms for
  // room (wake() cuts that short). -1: the device failed.
  virtual long room(int wait_ms) = 0;
  // Writes frames, at most what room() returned. Returns frames taken, -1 on failure.
  virtual long write(const int16_t* mono, size_t frames) = 0;
  // Starts playback of what is queued even below the device's start threshold.
  virtual void kick() {}
  // Frames written but not played yet; 0 once played out, -1 when unknown (failed).
  virtual long pending_frames() = 0;
  // Drops everything queued in the device at once.
  virtual void drop() = 0;
  // Interrupts a waiting room().
  virtual void wake() = 0;
  // Stream boundaries as the engine sees them (the first write of a stream, and
  // its end after playing out or dropping). Only the WAV file sink cares.
  virtual void stream_begin(uint32_t rate) { (void)rate; }
  virtual void stream_end(bool aborted) { (void)aborted; }
  // Errors the device recovered from (ALSA xruns, Pulse underflows).
  virtual uint32_t device_errors() const { return 0; }
};

struct PlaybackConfig {
  unsigned buffer_ms = 4000;      // ring size, at the stream's rate
  unsigned rate = 16000;          // expected stream rate: sizes buffer_bytes() before the first begin()
  unsigned max_rate = 48000;      // the ring's storage is reserved once for this rate; begin() refuses higher
  unsigned prefill_ms = 60;       // audio collected before playback starts (and after the ring ran dry)
  unsigned idle_close_ms = 1000;  // the device closes after this long without a stream
  unsigned open_timeout_ms = 2000;
  std::string name = "speaker";   // log prefix
};

struct PlaybackStats {
  uint64_t streams = 0;          // streams begin() opened
  uint64_t frames_queued = 0;    // samples write() accepted
  uint64_t frames_written = 0;   // samples handed to the device
  uint64_t frames_dropped = 0;   // samples write() refused because the ring was full
  uint32_t underruns = 0;        // times the ring ran dry while a stream was open and playing
  uint32_t underrun_ms = 0;      // total length of those gaps
  uint32_t device_errors = 0;    // xruns and other errors the device recovered from
  uint32_t device_opens = 0;
};

class PlaybackEngine {
 public:
  PlaybackEngine(std::unique_ptr<PlaybackSink> sink, PlaybackConfig cfg, LogFn log);
  ~PlaybackEngine();
  PlaybackEngine(const PlaybackEngine&) = delete;
  PlaybackEngine& operator=(const PlaybackEngine&) = delete;

  // hg::AudioOut semantics. begin() replaces a stream that is still playing.
  // It waits for the device only the first time a rate is used (to report an
  // unusable rate as false); later the device opens on the playback thread.
  bool begin(uint32_t rate);
  // Never blocks. When the ring is full, the samples that do not fit are
  // dropped (the newest audio), counted in stats().frames_dropped and logged
  // once per stream: overwriting the oldest instead would cut a hole into audio
  // that is about to play.
  void write(const int16_t* samples, size_t count);
  void end();
  void abort();
  bool busy() const;
  // Software gain applied in the playback thread (1 = bit-exact).
  void set_gain(float gain);
  // Bytes of mono PCM16 the ring holds at the current (or expected) stream rate.
  size_t buffer_bytes() const;

  PlaybackStats stats() const;
  std::string last_error() const;
  bool device_open() const;
  PlaybackSink& sink() { return *sink_; }

 private:
  void run();
  void abort_locked();
  bool open_device(uint32_t rate, std::string& error);
  void log(hg::LogLevel level, const std::string& msg) const;
  static uint32_t now_ms();

  std::unique_ptr<PlaybackSink> sink_;
  const PlaybackConfig cfg_;
  LogFn log_;

  mutable std::mutex mu_;
  std::condition_variable cv_;       // wakes the playback thread
  std::condition_variable done_cv_;  // open handshake answers
  SampleRing ring_;
  uint64_t gen_ = 0;                 // bumped by every begin() and abort()
  uint32_t stream_rate_ = 0;
  bool open_ = false;                // a stream takes writes
  bool draining_ = false;            // end() called, the rest still plays
  bool device_holds_ = false;        // the device has audio of the current stream
  bool drop_req_ = false;
  bool quit_ = false;
  uint64_t open_req_ = 0, open_done_ = 0;
  uint32_t req_rate_ = 0;
  bool open_ok_ = false;
  std::set<uint32_t> good_rates_;    // rates the device opened at
  bool device_open_ = false;
  float gain_ = 1.0f;
  bool warned_full_ = false;
  uint64_t stream_dropped_ = 0;
  std::string last_error_;
  PlaybackStats stats_;
  std::thread thread_;
};

}  // namespace cz::audio
