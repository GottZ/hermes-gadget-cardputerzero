// SPDX-License-Identifier: MIT
#include "wav_io.hpp"

#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>

#include "audio_common.hpp"

namespace cz::audio {

namespace {

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t le32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
void put16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}
void put32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

constexpr size_t kHeaderBytes = 44;

void make_header(uint8_t* h, uint32_t rate, unsigned channels, uint64_t samples) {
  const uint64_t data = std::min<uint64_t>(samples * 2, 0xFFFFFFFFull - 36);
  std::memcpy(h, "RIFF", 4);
  put32(h + 4, static_cast<uint32_t>(36 + data));
  std::memcpy(h + 8, "WAVEfmt ", 8);
  put32(h + 16, 16);
  put16(h + 20, 1);  // PCM
  put16(h + 22, static_cast<uint16_t>(channels));
  put32(h + 24, rate);
  put32(h + 28, rate * channels * 2);
  put16(h + 32, static_cast<uint16_t>(channels * 2));
  put16(h + 34, 16);
  std::memcpy(h + 36, "data", 4);
  put32(h + 40, static_cast<uint32_t>(data));
}

// Samples are stored little-endian; this converts in place on a big-endian host.
void to_host(int16_t* s, size_t n) {
  const uint16_t probe = 1;
  if (*reinterpret_cast<const uint8_t*>(&probe) == 1) return;
  for (size_t i = 0; i < n; ++i) {
    const auto u = static_cast<uint16_t>(s[i]);
    s[i] = static_cast<int16_t>((u >> 8) | (u << 8));
  }
}

}  // namespace

bool read_wav(const std::string& path, WavData& out, std::string& error, size_t max_bytes) {
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) {
    error = path + ": " + std::strerror(errno);
    return false;
  }
  auto fail = [&](const std::string& what) {
    error = path + ": " + what;
    std::fclose(f);
    return false;
  };
  uint8_t riff[12];
  if (std::fread(riff, 1, 12, f) != 12 || std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0)
    return fail("not a RIFF/WAVE file");
  bool have_fmt = false;
  unsigned channels = 0;
  uint32_t rate = 0;
  for (;;) {
    uint8_t ch[8];
    if (std::fread(ch, 1, 8, f) != 8) return fail(have_fmt ? "no data chunk" : "no fmt chunk");
    const uint32_t size = le32(ch + 4);
    if (std::memcmp(ch, "fmt ", 4) == 0) {
      if (size < 16 || size > 1024) return fail("bad fmt chunk");
      std::vector<uint8_t> fmt(size + (size & 1));
      if (std::fread(fmt.data(), 1, fmt.size(), f) != fmt.size()) return fail("truncated fmt chunk");
      uint16_t tag = le16(fmt.data());
      if (tag == 0xFFFE && size >= 40) tag = le16(fmt.data() + 24);  // WAVE_FORMAT_EXTENSIBLE: the subformat GUID
      channels = le16(fmt.data() + 2);
      rate = le32(fmt.data() + 4);
      const uint16_t bits = le16(fmt.data() + 14);
      if (tag != 1 || bits != 16) return fail("only 16-bit PCM is supported");
      if (channels == 0 || channels > 32 || rate == 0) return fail("bad channel count or rate");
      have_fmt = true;
      continue;
    }
    if (std::memcmp(ch, "data", 4) == 0) {
      if (!have_fmt) return fail("data before fmt");
      // Streaming writers leave the size at 0 or 0xFFFFFFFF: read to the end of the file then.
      size_t want = (size == 0 || size == 0xFFFFFFFFu) ? max_bytes + 2 : size;
      if (want > max_bytes + 1) {
        const long here = std::ftell(f);
        std::fseek(f, 0, SEEK_END);
        const long end = std::ftell(f);
        std::fseek(f, here, SEEK_SET);
        want = end > here ? static_cast<size_t>(end - here) : 0;
      }
      if (want > max_bytes) return fail("more audio than " + std::to_string(max_bytes) + " bytes");
      const size_t frame = channels * 2;
      want -= want % frame;
      out.samples.assign(want / 2, 0);
      const size_t got = std::fread(out.samples.data(), 1, want, f);
      out.samples.resize((got - got % frame) / 2);
      to_host(out.samples.data(), out.samples.size());
      out.rate = rate;
      out.channels = channels;
      std::fclose(f);
      return true;
    }
    if (std::fseek(f, static_cast<long>(size + (size & 1)), SEEK_CUR) != 0) return fail("truncated chunk");
  }
}

bool write_wav(const std::string& path, uint32_t rate, unsigned channels, const int16_t* samples, size_t count,
               std::string& error) {
  WavWriter w;
  if (!w.open(path, rate, channels, error)) return false;
  if (!w.append(samples, count)) {
    error = path + ": write failed";
    return false;
  }
  w.close();
  return true;
}

bool WavWriter::open(const std::string& path, uint32_t rate, unsigned channels, std::string& error) {
  close();
  f_ = std::fopen(path.c_str(), "w+b");
  if (!f_) {
    error = path + ": " + std::strerror(errno);
    return false;
  }
  path_ = path;
  samples_ = 0;
  uint8_t h[kHeaderBytes];
  make_header(h, rate, channels, 0);
  if (std::fwrite(h, 1, sizeof h, f_) != sizeof h) {
    error = path + ": write failed";
    close();
    return false;
  }
  return true;
}

bool WavWriter::append(const int16_t* samples, size_t count) {
  if (!f_) return false;
  std::vector<int16_t> tmp(samples, samples + count);
  to_host(tmp.data(), tmp.size());  // host to little-endian is the same swap
  const size_t n = std::fwrite(tmp.data(), 2, tmp.size(), f_);
  samples_ += n;
  return n == count;
}

bool WavWriter::patch_header() {
  if (!f_) return false;
  uint8_t h[kHeaderBytes];
  std::fseek(f_, 0, SEEK_SET);
  if (std::fread(h, 1, sizeof h, f_) != sizeof h) return false;
  make_header(h, le32(h + 24), le16(h + 22), samples_);
  std::fseek(f_, 0, SEEK_SET);
  const bool ok = std::fwrite(h, 1, sizeof h, f_) == sizeof h;
  std::fseek(f_, 0, SEEK_END);
  return ok;
}

bool WavWriter::truncate(uint64_t samples) {
  if (!f_ || samples >= samples_) return f_ != nullptr;
  std::fflush(f_);
  if (ftruncate(fileno(f_), static_cast<off_t>(kHeaderBytes + samples * 2)) != 0) return false;
  samples_ = samples;
  return patch_header();
}

void WavWriter::close() {
  if (!f_) return;
  patch_header();
  std::fclose(f_);
  f_ = nullptr;
}

std::vector<int16_t> to_mono(const std::vector<int16_t>& interleaved, unsigned channels) {
  if (channels <= 1) return interleaved;
  std::vector<int16_t> out(interleaved.size() / channels);
  downmix(interleaved.data(), out.size(), channels, -1, 1.0f, out.data());
  return out;
}

std::vector<int16_t> resample_linear(const std::vector<int16_t>& in, uint32_t from_rate, uint32_t to_rate) {
  if (from_rate == to_rate || in.empty() || from_rate == 0 || to_rate == 0) return in;
  const size_t n = static_cast<size_t>(static_cast<uint64_t>(in.size()) * to_rate / from_rate);
  std::vector<int16_t> out(n);
  for (size_t i = 0; i < n; ++i) {
    // Position in the input in exact integer steps, so long files do not drift.
    const uint64_t num = static_cast<uint64_t>(i) * from_rate;
    const size_t j = static_cast<size_t>(num / to_rate);
    const double frac = static_cast<double>(num % to_rate) / to_rate;
    const double a = in[j];
    const double b = j + 1 < in.size() ? in[j + 1] : in[j];
    out[i] = static_cast<int16_t>(std::lround(a + (b - a) * frac));
  }
  return out;
}

}  // namespace cz::audio
