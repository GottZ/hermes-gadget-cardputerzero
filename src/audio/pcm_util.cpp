// SPDX-License-Identifier: MIT
#include <algorithm>
#include <cmath>

#include "audio_common.hpp"

namespace cz::audio {

namespace {
int16_t clamp16(float v) {
  const long r = std::lrint(v);
  return static_cast<int16_t>(std::clamp<long>(r, -32768, 32767));
}
}  // namespace

float volume_gain(uint8_t percent) {
  if (percent >= 100) return 1.0f;
  const float x = static_cast<float>(percent) / 100.0f;
  return x * x * x;
}

long volume_to_db100(uint8_t percent, long min_db100, long max_db100) {
  if (max_db100 <= min_db100 || percent >= 100) return max_db100;
  if (percent == 0) return min_db100;
  const double x = percent / 100.0;
  if (max_db100 - min_db100 <= 2400) return min_db100 + std::lround(x * static_cast<double>(max_db100 - min_db100));
  // Amplitude relative to the maximum is x^3 (60 dB per decade of x), shifted so
  // that x = 0 lands on the minimum: a = x^3 * (1 - m) + m with m the minimum's amplitude.
  const double m = std::pow(10.0, static_cast<double>(min_db100 - max_db100) / 2000.0);
  const double a = x * x * x * (1.0 - m) + m;
  const long db = max_db100 + std::lround(2000.0 * std::log10(a));
  return std::clamp(db, min_db100, max_db100);
}

void downmix(const int16_t* in, size_t frames, unsigned channels, int channel, float gain, int16_t* out) {
  if (!in || !out || channels == 0) return;
  const bool unity = gain == 1.0f;
  if (channel >= 0) {
    const unsigned c = std::min(static_cast<unsigned>(channel), channels - 1);
    for (size_t i = 0; i < frames; ++i) {
      const int16_t s = in[i * channels + c];
      out[i] = unity ? s : clamp16(static_cast<float>(s) * gain);
    }
    return;
  }
  if (channels == 1) {
    for (size_t i = 0; i < frames; ++i) out[i] = unity ? in[i] : clamp16(static_cast<float>(in[i]) * gain);
    return;
  }
  const float scale = gain / static_cast<float>(channels);
  for (size_t i = 0; i < frames; ++i) {
    int32_t sum = 0;
    for (unsigned c = 0; c < channels; ++c) sum += in[i * channels + c];
    out[i] = clamp16(static_cast<float>(sum) * scale);
  }
}

void apply_gain(int16_t* samples, size_t count, float gain) {
  if (!samples || gain == 1.0f) return;
  for (size_t i = 0; i < count; ++i) samples[i] = clamp16(static_cast<float>(samples[i]) * gain);
}

void expand_mono(const int16_t* in, size_t frames, unsigned channels, int16_t* out) {
  if (!in || !out || channels == 0) return;
  for (size_t i = 0; i < frames; ++i)
    for (unsigned c = 0; c < channels; ++c) out[i * channels + c] = in[i];
}

}  // namespace cz::audio
