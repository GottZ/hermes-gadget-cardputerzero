// SPDX-License-Identifier: MIT
// WAV file stand-ins for the microphone and the speaker, for headless and
// end-to-end runs. They share the engines of the real devices, so they behave
// like them (threads, buffering, busy(), volume), only the I/O is a file.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "audio_common.hpp"
#include "capture_engine.hpp"
#include "playback_engine.hpp"

namespace cz::audio {

// Plays a WAV file into the app as if spoken into the microphone. start(rate)
// reads the whole file (16-bit PCM, at most 64 MB of audio): several channels
// are averaged to mono, another rate is resampled linearly to `rate`. Blocks of
// 20 ms then arrive on the capture thread in real time; after the end of the
// file, silence follows until stop(). Every start() plays the file from its start.
class WavFileMic final : public hg::AudioIn {
 public:
  WavFileMic(std::string path, SamplesFn on_samples, LogFn log);
  ~WavFileMic() override;
  bool start(uint32_t sample_rate) override;
  void stop() override;
  std::string last_error() const;
  // The whole file has been delivered (silence comes now).
  bool exhausted() const;
  CaptureStats stats() const;

 private:
  class Source;
  Source* source_ = nullptr;  // owned by engine_
  std::unique_ptr<CaptureEngine> engine_;
};

struct WavFileSpeakerOptions {
  unsigned buffer_ms = 4000;      // the ring, as on the device
  unsigned rate = 16000;          // expected stream rate (buffer_bytes() before the first begin())
  unsigned device_ms = 100;       // the simulated device buffer, played out in real time
  unsigned idle_close_ms = 1000;
};

// Records what the speaker plays. Every stream (begin() to its end) that
// played audio becomes its own mono WAV file at the stream's rate: `path` with
// a counter before the extension, out.wav -> out-001.wav, out-002.wav, ...
// The device consumes audio in real time, so busy() and end() behave as on
// hardware; the file holds the samples as played (after the volume). abort()
// cuts the file at the simulated play position, so audio still buffered at
// that moment is not in it. Underrun gaps are not recorded as silence.
class WavFileSpeaker final : public hg::AudioOut {
 public:
  WavFileSpeaker(std::string path, LogFn log, WavFileSpeakerOptions options = {});
  ~WavFileSpeaker() override;
  bool begin(uint32_t sample_rate) override;
  void write(const int16_t* samples, size_t count) override;
  void end() override;
  void abort() override;
  bool busy() const override;
  void set_volume(uint8_t percent) override;
  size_t buffer_bytes() const override;

  // Files finished so far, and the name of the n-th (1-based).
  unsigned files_written() const;
  std::string file_name(unsigned n) const;
  PlaybackStats stats() const;
  std::string last_error() const;
  bool device_open() const;

 private:
  class Sink;
  Sink* sink_ = nullptr;  // owned by engine_
  std::unique_ptr<PlaybackEngine> engine_;
};

}  // namespace cz::audio
