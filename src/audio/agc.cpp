#include "agc.hpp"

#include <algorithm>
#include <cmath>

namespace cz::audio {
namespace {

float to_db(float linear) { return 20.0f * std::log10(std::max(linear, 1e-9f)); }
float from_db(float db) { return std::pow(10.0f, db / 20.0f); }

}  // namespace

Agc::Agc(AgcConfig cfg) : cfg_(cfg), gain_db_(cfg.initial_gain_db) {}

void Agc::begin(uint32_t rate) {
  rate_ = rate ? rate : 16000;
  done_ = 0;
}

void Agc::process(int16_t* samples, size_t count) {
  if (!cfg_.enabled) {
    if (cfg_.fixed_gain != 1.0f)
      for (size_t i = 0; i < count; ++i) {
        const float v = samples[i] * cfg_.fixed_gain;
        samples[i] = static_cast<int16_t>(std::clamp(v, -32768.0f, 32767.0f));
      }
    return;
  }
  const size_t step = std::max<size_t>(1, rate_ / 100);  // 10 ms
  for (size_t off = 0; off < count; off += step) block(samples + off, std::min(step, count - off));
}

void Agc::block(int16_t* s, size_t n) {
  // The opening click: muted, then faded in.
  const uint64_t mute = static_cast<uint64_t>(rate_) * cfg_.start_mute_ms / 1000;
  const uint64_t fade = static_cast<uint64_t>(rate_) * cfg_.fade_ms / 1000;
  float in[512];
  n = std::min<size_t>(n, 512);
  double energy = 0;
  float peak = 0;
  for (size_t i = 0; i < n; ++i) {
    float v = s[i] * cfg_.fixed_gain;
    const uint64_t at = done_ + i;
    if (at < mute) v = 0;
    else if (at < mute + fade && fade) v *= static_cast<float>(at - mute) / static_cast<float>(fade);
    in[i] = v;
    energy += static_cast<double>(v) * v;
    peak = std::max(peak, std::fabs(v));
  }
  done_ += n;
  const float rms_db = to_db(static_cast<float>(std::sqrt(energy / std::max<size_t>(1, n))) / 32768.0f);
  const float dt = static_cast<float>(n) / static_cast<float>(rate_);
  const float before = gain_db_;
  if (done_ > mute + fade) {
    // The noise floor: follows quiet blocks down at once, creeps up slowly.
    if (rms_db < noise_db_) noise_db_ = rms_db;
    else noise_db_ += 2.0f * dt;
    if (rms_db > noise_db_ + cfg_.gate_db && rms_db > -95.0f) {
      const float want = std::clamp(cfg_.target_dbfs - rms_db, cfg_.min_gain_db, cfg_.max_gain_db);
      if (want < gain_db_) gain_db_ = std::max(want, gain_db_ - cfg_.attack_db_per_s * dt);
      else gain_db_ = std::min(want, gain_db_ + cfg_.release_db_per_s * dt);
    }
  }
  // The limiter: no sample of this block may pass the limit.
  const float limit = from_db(cfg_.limit_dbfs) * 32767.0f;
  const float cap_db = peak > 0 ? to_db(limit / peak) : cfg_.max_gain_db;
  if (gain_db_ > cap_db) gain_db_ = std::max(cfg_.min_gain_db, cap_db);
  const float g0 = from_db(std::min(before, cap_db)), g1 = from_db(gain_db_);
  for (size_t i = 0; i < n; ++i) {
    const float g = g0 + (g1 - g0) * static_cast<float>(i + 1) / static_cast<float>(n);
    float v = in[i] * g;
    if (v > 32767.0f || v < -32768.0f) ++clipped_;
    s[i] = static_cast<int16_t>(std::clamp(v, -32768.0f, 32767.0f));
  }
}

}  // namespace cz::audio
