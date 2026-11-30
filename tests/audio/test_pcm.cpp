// SPDX-License-Identifier: MIT
// Sample helpers, the ring, the volume curves, WAV resampling.
#include <cmath>

#include "audio/audio_common.hpp"
#include "audio/sample_ring.hpp"
#include "audio/wav_io.hpp"
#include "check.hpp"
#include "test_util.hpp"

using namespace cz::audio;

TEST("audio: volume_gain is cubic, 100 % is unity") {
  CHECK(volume_gain(100) == 1.0f);
  CHECK(volume_gain(0) == 0.0f);
  CHECK(std::fabs(volume_gain(50) - 0.125f) < 1e-6f);
  CHECK(volume_gain(200) == 1.0f);
}

TEST("audio: volume_to_db100 spans the control's range") {
  CHECK_EQ(volume_to_db100(100, -9550, 0), 0L);
  CHECK_EQ(volume_to_db100(0, -9550, 0), -9550L);
  // 50 % on a wide range lands where the software gain does: 20*log10(0.125) = -18.06 dB.
  const long half = volume_to_db100(50, -9550, 0);
  CHECK(half <= -1795 && half >= -1815);
  // Monotonic.
  long prev = -100000;
  bool monotonic = true;
  for (int p = 0; p <= 100; ++p) {
    const long v = volume_to_db100(static_cast<uint8_t>(p), -9550, 0);
    if (v < prev) monotonic = false;
    prev = v;
  }
  CHECK(monotonic);
  // A narrow range (<= 24 dB) is linear in dB.
  CHECK_EQ(volume_to_db100(50, -2000, 0), -1000L);
  // A degenerate range returns its maximum.
  CHECK_EQ(volume_to_db100(30, 0, 0), 0L);
}

TEST("audio: downmix averages, picks a channel, applies gain with clamping") {
  const int16_t st[] = {1000, 3000, -2000, 4000, 32767, 32767};
  int16_t out[3];
  downmix(st, 3, 2, -1, 1.0f, out);
  CHECK_EQ(out[0], 2000);
  CHECK_EQ(out[1], 1000);
  CHECK_EQ(out[2], 32767);
  downmix(st, 3, 2, 1, 1.0f, out);
  CHECK_EQ(out[0], 3000);
  CHECK_EQ(out[1], 4000);
  downmix(st, 3, 2, 0, 2.0f, out);
  CHECK_EQ(out[0], 2000);
  CHECK_EQ(out[1], -4000);
  CHECK_EQ(out[2], 32767);  // clamped
  const int16_t mono[] = {-32768, 5, -7};
  downmix(mono, 3, 1, -1, 1.0f, out);
  CHECK_EQ(out[0], -32768);
  CHECK_EQ(out[2], -7);
}

TEST("audio: apply_gain and expand_mono") {
  int16_t s[] = {100, -100, 30000, -30000};
  apply_gain(s, 4, 1.0f);
  CHECK_EQ(s[2], 30000);
  apply_gain(s, 4, 0.5f);
  CHECK_EQ(s[0], 50);
  CHECK_EQ(s[3], -15000);
  apply_gain(s, 4, 4.0f);
  CHECK_EQ(s[2], 32767);
  CHECK_EQ(s[3], -32768);
  const int16_t m[] = {1, 2};
  int16_t st[4];
  expand_mono(m, 2, 2, st);
  CHECK(st[0] == 1 && st[1] == 1 && st[2] == 2 && st[3] == 2);
}

TEST("audio: SampleRing wraps, caps, keeps order") {
  SampleRing r(10);
  CHECK_EQ(r.capacity(), size_t{10});
  r.reset(6);
  const auto a = cz_test::ramp(5);
  CHECK_EQ(r.push(a.data(), 5), size_t{5});
  int16_t out[16];
  CHECK_EQ(r.pop(out, 3), size_t{3});
  CHECK(out[0] == a[0] && out[2] == a[2]);
  const auto b = cz_test::ramp(8, 100);
  CHECK_EQ(r.push(b.data(), 8), size_t{4});  // 2 left + 4 = capacity 6
  CHECK_EQ(r.free(), size_t{0});
  CHECK_EQ(r.pop(out, 16), size_t{6});
  CHECK(out[0] == a[3] && out[1] == a[4] && out[2] == b[0] && out[5] == b[3]);
  CHECK(r.empty());
  r.reset(100);  // never past the storage
  CHECK_EQ(r.capacity(), size_t{10});
}

TEST("audio: resample_linear keeps length ratio and shape; to_mono averages") {
  const auto s16 = cz_test::sine(1600, 440, 16000, 10000);
  const auto s24 = resample_linear(s16, 16000, 24000);
  CHECK_EQ(s24.size(), size_t{2400});
  const auto ref = cz_test::sine(2400, 440, 24000, 10000);
  double err = 0;
  // The last output samples lie past the last input sample (held, not extrapolated): left out.
  for (size_t i = 0; i + 2 < ref.size(); ++i) err = std::max(err, std::fabs(double(ref[i]) - s24[i]));
  CHECK(err < 100);  // linear interpolation of a 440 Hz tone at 16 kHz: about 40 (0.4 %)
  CHECK(resample_linear(s16, 16000, 16000) == s16);
  const std::vector<int16_t> st = {10, 20, -10, -30};
  const auto m = to_mono(st, 2);
  CHECK(m.size() == 2 && m[0] == 15 && m[1] == -20);
}
