// SPDX-License-Identifier: MIT
// Backend-independent microphone: opens the device in start() (so a failure is
// reported there), runs one capture thread that cuts the input into blocks of
// period_ms, maps the channels to mono, applies the gain and hands each block
// to the SamplesFn. stop() ends the thread and closes the device: the
// microphone is open only while it records. A CaptureSource does the I/O.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "audio_common.hpp"

namespace cz::audio {

// Device side of a microphone. read() runs on the capture thread; wake() may be
// called from any thread while the source is open.
class CaptureSource {
 public:
  virtual ~CaptureSource() = default;
  // Opens the device for interleaved PCM16 with `channels` channels at `rate`,
  // read in blocks of about `period_frames`. False with a reason in `error`.
  virtual bool open(uint32_t rate, unsigned channels, size_t period_frames, std::string& error) = 0;
  virtual void close() = 0;
  // Reads up to `frames` frames; waits up to wait_ms when none are there (wake()
  // cuts that short). Returns the frames read (0: none yet), -1 when the device failed.
  virtual long read(int16_t* out, size_t frames, int wait_ms) = 0;
  virtual void wake() = 0;
  // Overruns the device recovered from (input lost because it was read too late).
  virtual uint32_t overruns() const { return 0; }
};

struct CaptureConfig {
  unsigned channels = 1;   // channels read from the device
  int channel = -1;        // -1: average of all channels, else this channel
  float gain = 1.0f;
  unsigned period_ms = 20; // block length handed to the SamplesFn
  std::string name = "mic";
};

struct CaptureStats {
  uint64_t blocks = 0;     // blocks delivered
  uint64_t frames = 0;     // mono samples delivered
  uint32_t overruns = 0;
  uint32_t opens = 0;
};

class CaptureEngine {
 public:
  CaptureEngine(std::unique_ptr<CaptureSource> source, CaptureConfig cfg, SamplesFn on_samples, LogFn log);
  ~CaptureEngine();
  CaptureEngine(const CaptureEngine&) = delete;
  CaptureEngine& operator=(const CaptureEngine&) = delete;

  // Restarts when already running at another rate. Must not be called from the SamplesFn.
  bool start(uint32_t rate);
  // Returns after the last SamplesFn call. Must not be called from the SamplesFn.
  void stop();
  bool running() const;
  // The rate of the running (or last) capture.
  uint32_t rate() const;
  std::string last_error() const;
  CaptureStats stats() const;
  CaptureSource& source() { return *source_; }

 private:
  void run(uint32_t rate, size_t period);
  void log(hg::LogLevel level, const std::string& msg) const;

  std::unique_ptr<CaptureSource> source_;
  const CaptureConfig cfg_;
  SamplesFn on_samples_;
  LogFn log_;

  mutable std::mutex mu_;   // last_error_, stats_, rate_
  std::string last_error_;
  CaptureStats stats_;
  uint32_t rate_ = 0;
  std::atomic<bool> stop_{false};
  bool running_ = false;    // start/stop caller's state (the app thread)
  std::thread thread_;
};

}  // namespace cz::audio
