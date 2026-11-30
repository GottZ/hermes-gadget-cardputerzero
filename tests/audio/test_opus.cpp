// SPDX-License-Identifier: MIT
// The Opus decoder against packets the test encodes with libopus: mono, one
// 40 ms frame per packet, 24 kbit/s, as the Hermes plugin sends them.
#include <opus.h>

#include <cmath>

#include "audio/opus_decoder.hpp"
#include "check.hpp"
#include "test_util.hpp"

namespace {

std::vector<std::vector<uint8_t>> encode(const std::vector<int16_t>& pcm, uint32_t rate) {
  int err = 0;
  ::OpusEncoder* enc = opus_encoder_create(static_cast<opus_int32>(rate), 1, OPUS_APPLICATION_VOIP, &err);
  std::vector<std::vector<uint8_t>> packets;
  if (!enc || err != OPUS_OK) return packets;
  opus_encoder_ctl(enc, OPUS_SET_BITRATE(24000));
  const size_t frame = rate / 25;  // 40 ms
  for (size_t i = 0; i + frame <= pcm.size(); i += frame) {
    std::vector<uint8_t> p(1500);
    const int n = opus_encode(enc, pcm.data() + i, static_cast<int>(frame), p.data(), static_cast<opus_int32>(p.size()));
    if (n <= 0) break;
    p.resize(static_cast<size_t>(n));
    packets.push_back(std::move(p));
  }
  opus_encoder_destroy(enc);
  return packets;
}

// Best normalized cross-correlation of b against a over lags 0..max_lag (b delayed).
double best_correlation(const std::vector<int16_t>& a, const std::vector<int16_t>& b, size_t from, size_t len,
                        size_t max_lag) {
  double best = -1;
  for (size_t lag = 0; lag <= max_lag; ++lag) {
    double ab = 0, aa = 0, bb = 0;
    for (size_t i = from; i < from + len; ++i) {
      ab += double(a[i]) * b[i + lag];
      aa += double(a[i]) * a[i];
      bb += double(b[i + lag]) * b[i + lag];
    }
    if (aa > 0 && bb > 0) best = std::max(best, ab / std::sqrt(aa * bb));
  }
  return best;
}

double rms(const std::vector<int16_t>& v, size_t from, size_t len) {
  double s = 0;
  for (size_t i = from; i < from + len; ++i) s += double(v[i]) * v[i];
  return std::sqrt(s / static_cast<double>(len));
}

void round_trip(uint32_t rate) {
  const auto pcm = cz_test::sine(rate, 440, rate, 8000);  // 1 s
  const auto packets = encode(pcm, rate);
  CHECK_EQ(packets.size(), size_t{25});
  cz::audio::OpusDecoder dec;
  CHECK(std::string(dec.format()) == "opus");
  CHECK(dec.begin(rate));
  std::vector<int16_t> out;
  std::vector<int16_t> buf(rate * 120 / 1000);  // the core's buffer: the longest Opus packet
  bool sizes = true;
  for (auto& p : packets) {
    const int n = dec.decode(p.data(), p.size(), buf.data(), buf.size());
    sizes = sizes && n == static_cast<int>(rate / 25);
    if (n > 0) out.insert(out.end(), buf.begin(), buf.begin() + n);
  }
  CHECK(sizes);
  CHECK_EQ(out.size(), pcm.size());
  // The codec delays by its lookahead (a few ms); compare the middle half.
  const size_t from = rate / 4, len = rate / 2, max_lag = rate / 50;
  const double corr = best_correlation(pcm, out, from, len, max_lag);
  CHECK(corr > 0.95);
  const double ratio = rms(out, from, len) / rms(pcm, from, len);
  CHECK(ratio > 0.8 && ratio < 1.25);
  std::printf("  opus %u Hz: %zu packets, correlation %.4f, level ratio %.3f\n", static_cast<unsigned>(rate),
              packets.size(), corr, ratio);
}

}  // namespace

TEST("opus: 40 ms packets decode to 40 ms of the tone at 16 kHz") { round_trip(16000); }
TEST("opus: 40 ms packets decode to 40 ms of the tone at 24 kHz") { round_trip(24000); }

TEST("opus: broken packets give -1 and the stream goes on") {
  cz::audio::OpusDecoder dec;
  CHECK(dec.begin(16000));
  std::vector<int16_t> buf(1920);
  const uint8_t code3_no_count[] = {0xFF};      // code 3 without its frame-count byte
  const uint8_t code1_odd[] = {0x09, 0x00};     // code 1 needs two equal halves
  CHECK_EQ(dec.decode(code3_no_count, 1, buf.data(), buf.size()), -1);
  CHECK_EQ(dec.decode(code1_odd, 2, buf.data(), buf.size()), -1);
  CHECK_EQ(dec.decode(code1_odd, 0, buf.data(), buf.size()), -1);
  CHECK_EQ(dec.decode(nullptr, 3, buf.data(), buf.size()), -1);
  CHECK_EQ(dec.bad_packets(), uint32_t{2});
  const auto packets = encode(cz_test::sine(640, 440, 16000, 8000), 16000);
  CHECK_EQ(packets.size(), size_t{1});
  if (packets.empty()) return;
  CHECK_EQ(dec.decode(packets[0].data(), packets[0].size(), buf.data(), 100), -1);  // does not fit
  CHECK_EQ(dec.decode(packets[0].data(), packets[0].size(), buf.data(), buf.size()), 640);
}

TEST("opus: begin() refuses rates Opus does not decode at") {
  cz::audio::OpusDecoder dec;
  CHECK(!dec.begin(44100));
  CHECK(!dec.begin(22050));
  CHECK(!dec.begin(0));
  std::vector<int16_t> buf(1920);
  const uint8_t p[] = {0xFC, 0xFF, 0xFE};
  CHECK_EQ(dec.decode(p, 3, buf.data(), buf.size()), -1);  // no stream
  for (uint32_t r : {8000u, 12000u, 16000u, 24000u, 48000u}) CHECK(dec.begin(r));
  CHECK(dec.begin(48000));  // same rate again: reset, not a new decoder
}
