// SPDX-License-Identifier: MIT
// PCM16 WAV files: whole-file reading, a streaming writer, and a linear
// resampler for the file microphone.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace cz::audio {

struct WavData {
  uint32_t rate = 0;
  unsigned channels = 0;
  std::vector<int16_t> samples;  // interleaved
};

// Reads a 16-bit PCM WAV (format 1, or WAVE_FORMAT_EXTENSIBLE with the PCM
// subformat), any channel count. Refuses other encodings and files with more
// than max_bytes of audio. False with a reason in `error`.
bool read_wav(const std::string& path, WavData& out, std::string& error, size_t max_bytes = 64u << 20);

// Writes interleaved PCM16 in one go.
bool write_wav(const std::string& path, uint32_t rate, unsigned channels, const int16_t* samples, size_t count,
               std::string& error);

// Appends PCM16 to a WAV file; the header's sizes are kept current on close()
// (and on truncate()), so a file left by a crash still opens with its header's length.
class WavWriter {
 public:
  WavWriter() = default;
  ~WavWriter() { close(); }
  WavWriter(const WavWriter&) = delete;
  WavWriter& operator=(const WavWriter&) = delete;

  bool open(const std::string& path, uint32_t rate, unsigned channels, std::string& error);
  bool append(const int16_t* samples, size_t count);
  // Keeps the first `samples` samples and drops the rest.
  bool truncate(uint64_t samples);
  void close();
  bool is_open() const { return f_ != nullptr; }
  uint64_t samples() const { return samples_; }
  const std::string& path() const { return path_; }

 private:
  bool patch_header();
  std::FILE* f_ = nullptr;
  std::string path_;
  uint64_t samples_ = 0;
};

// Mono to mono at another rate by linear interpolation. Adequate for test
// speech; it does not low-pass, so downsampling aliases what lies above the new Nyquist.
std::vector<int16_t> resample_linear(const std::vector<int16_t>& in, uint32_t from_rate, uint32_t to_rate);

// Interleaved to mono by averaging the channels.
std::vector<int16_t> to_mono(const std::vector<int16_t>& interleaved, unsigned channels);

}  // namespace cz::audio
