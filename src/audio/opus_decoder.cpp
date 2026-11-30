// SPDX-License-Identifier: MIT
#include "opus_decoder.hpp"

#include <opus.h>

#include <climits>
#include <string>

namespace cz::audio {

OpusDecoder::OpusDecoder(LogFn log) : log_(std::move(log)) {}

OpusDecoder::~OpusDecoder() {
  if (dec_) opus_decoder_destroy(dec_);
}

bool OpusDecoder::begin(uint32_t sample_rate) {
  if (sample_rate != 8000 && sample_rate != 12000 && sample_rate != 16000 && sample_rate != 24000 &&
      sample_rate != 48000)
    return false;
  warned_ = false;
  if (dec_ && sample_rate == rate_) return opus_decoder_ctl(dec_, OPUS_RESET_STATE) == OPUS_OK;
  if (dec_) opus_decoder_destroy(dec_);
  rate_ = 0;
  int err = OPUS_OK;
  dec_ = opus_decoder_create(static_cast<opus_int32>(sample_rate), 1, &err);
  if (!dec_ || err != OPUS_OK) {
    if (dec_) opus_decoder_destroy(dec_);
    dec_ = nullptr;
    if (log_) log_(hg::LogLevel::Error, std::string("opus: no decoder at ") + std::to_string(sample_rate) + " Hz: " +
                                            opus_strerror(err));
    return false;
  }
  rate_ = sample_rate;
  return true;
}

int OpusDecoder::decode(const uint8_t* packet, size_t len, int16_t* pcm, size_t max_samples) {
  if (!dec_ || !packet || len == 0 || len > INT_MAX || !pcm) return -1;
  const int frame = static_cast<int>(max_samples > INT_MAX ? INT_MAX : max_samples);
  const int n = opus_decode(dec_, packet, static_cast<opus_int32>(len), pcm, frame, 0);
  if (n < 0) {
    ++bad_packets_;
    // Once per stream: a broken stream would otherwise log every 40 ms.
    if (!warned_ && log_)
      log_(hg::LogLevel::Warn, "opus: packet of " + std::to_string(len) + " bytes: " + opus_strerror(n));
    warned_ = true;
    return -1;
  }
  return n;
}

}  // namespace cz::audio
