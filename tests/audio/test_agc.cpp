// The microphone's automatic gain: quiet speech comes up to the target, loud
// speech is limited without clipping, the opening click is muted, silence
// does not pump the gain.
#include <cmath>
#include <vector>

#include "audio/agc.hpp"
#include "check.hpp"

namespace {

std::vector<int16_t> tone(double dbfs, double seconds, uint32_t rate = 16000, double hz = 440) {
  std::vector<int16_t> x(static_cast<size_t>(seconds * rate));
  const double a = 32767.0 * std::pow(10.0, dbfs / 20.0) * std::sqrt(2.0);  // RMS dbfs
  for (size_t i = 0; i < x.size(); ++i) x[i] = static_cast<int16_t>(a * std::sin(2 * M_PI * hz * i / rate));
  return x;
}

double rms_dbfs(const int16_t* x, size_t n) {
  double e = 0;
  for (size_t i = 0; i < n; ++i) e += static_cast<double>(x[i]) * x[i];
  return 20 * std::log10(std::sqrt(e / std::max<size_t>(1, n)) / 32768.0 + 1e-12);
}

void feed(cz::audio::Agc& agc, std::vector<int16_t>& x) {
  for (size_t off = 0; off < x.size(); off += 320) agc.process(x.data() + off, std::min<size_t>(320, x.size() - off));
}

}  // namespace

TEST("agc: speech at -70 dBFS comes up to about -20 dBFS within two seconds") {
  cz::audio::Agc agc;
  agc.begin(16000);
  auto x = tone(-70, 3.0);
  feed(agc, x);
  const double end = rms_dbfs(x.data() + 2 * 16000, 16000);  // the last second
  CHECK(end > -24 && end < -17);
  CHECK_EQ(agc.clipped(), 0u);
}

TEST("agc: a loud voice is limited, never clipped") {
  cz::audio::Agc agc;
  agc.begin(16000);
  auto x = tone(-6, 2.0);
  feed(agc, x);
  int16_t peak = 0;
  for (int16_t v : x) peak = std::max<int16_t>(peak, static_cast<int16_t>(std::abs(v)));
  CHECK(peak <= 29300);  // -1 dBFS
  CHECK_EQ(agc.clipped(), 0u);
  CHECK(rms_dbfs(x.data() + 16000, 16000) < -14);
}

TEST("agc: the opening click is muted and the gain carries over to the next recording") {
  cz::audio::Agc agc;
  agc.begin(16000);
  auto x = tone(-5, 0.5);  // a click as loud as the codec's
  feed(agc, x);
  CHECK(rms_dbfs(x.data(), 16000 * 150 / 1000) < -120);  // the first 150 ms: silent
  auto y = tone(-70, 2.5);
  feed(agc, y);
  const float g = agc.gain_db();
  agc.begin(16000);  // the next recording
  CHECK_EQ(agc.gain_db(), g);
}

TEST("agc: silence after speech leaves the gain where it is") {
  cz::audio::Agc agc;
  agc.begin(16000);
  auto x = tone(-50, 2.0);
  feed(agc, x);
  const float g = agc.gain_db();
  std::vector<int16_t> quiet(16000 * 2, 0);
  for (size_t i = 0; i < quiet.size(); ++i) quiet[i] = static_cast<int16_t>((i * 7919) % 5) - 2;  // a noise floor
  feed(agc, quiet);
  CHECK(std::fabs(agc.gain_db() - g) < 1.0f);
}
