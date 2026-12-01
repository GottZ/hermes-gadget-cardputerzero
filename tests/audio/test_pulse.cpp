// SPDX-License-Identifier: MIT
// PulseMic and PulseSpeaker. Without a server only the failure paths run here
// (the stream logic is the engines', tested in test_engine.cpp). With
// CZ_TEST_PULSE_SERVER set (e.g. unix:/path/native) the tests play into the
// sink CZ_TEST_PULSE_SINK (default cz_null) and record what is played:
// tests/audio/pulse_server.sh runs the tests next to such a server (PipeWire's
// pulse protocol with a real-time null sink whose monitor is recorded).
#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "audio/pulse_audio.hpp"
#include "audio/pulse_sink_mixer.hpp"
#include "check.hpp"
#include "test_util.hpp"

using namespace cz::audio;
using cz_test::wait_until;

namespace {

const char* test_server() {
  const char* s = std::getenv("CZ_TEST_PULSE_SERVER");
  return s && *s ? s : nullptr;
}

std::string test_sink() {
  const char* s = std::getenv("CZ_TEST_PULSE_SINK");
  return s && *s ? s : "cz_null";
}

}  // namespace

TEST("pulse: an unreachable server is refused with a reason, quickly") {
  PulseSpeakerConfig sc;
  sc.conn.server = "unix:" + cz_test::data_path("no-such-pulse-socket");
  PulseSpeaker spk(sc, {});
  CHECK_EQ(spk.buffer_bytes(), size_t{128000});
  const auto t = std::chrono::steady_clock::now();
  CHECK(!spk.begin(16000));
  CHECK(cz_test::ms_since(t) < 1000);
  CHECK(spk.last_error().find("cannot connect") != std::string::npos);
  CHECK(!spk.busy());
  PulseMicConfig mc;
  mc.conn.server = sc.conn.server;
  cz_test::BlockSink blocks;
  PulseMic mic(mc, blocks.fn(), {});
  CHECK(!mic.start(16000));
  CHECK(mic.last_error().find("cannot connect") != std::string::npos);
}

TEST("pulse: what the speaker plays, the microphone records (needs CZ_TEST_PULSE_SERVER)") {
  const char* server = test_server();
  if (!server) {
    std::printf("  skipped: CZ_TEST_PULSE_SERVER is not set\n");
    return;
  }
  cz_test::LogSink logs;
  PulseSpeakerConfig sc;
  sc.conn.server = server;
  sc.sink = test_sink();
  sc.idle_close_ms = 100;
  PulseSpeaker spk(sc, logs.fn());
  PulseMicConfig mc;
  mc.conn.server = server;
  mc.source = test_sink() + ".monitor";
  cz_test::BlockSink blocks;
  blocks.keep = 100000;
  PulseMic mic(mc, blocks.fn(), logs.fn());

  // Play, and record the sink's monitor while it plays.
  const auto pcm = cz_test::ramp(32000);  // 2 s, no repeats
  const auto t = std::chrono::steady_clock::now();
  CHECK(spk.begin(16000));
  if (!spk.last_error().empty()) std::printf("  speaker: %s\n", spk.last_error().c_str());
  for (size_t i = 0; i < pcm.size(); i += 640) spk.write(pcm.data() + i, 640);
  spk.end();
  CHECK(spk.busy());
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  CHECK(mic.start(16000));
  CHECK(wait_until([&] { return !spk.busy(); }, 5000));
  const double took = cz_test::ms_since(t);
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  mic.stop();
  CHECK(took > 1900 && took < 3000);  // played in real time: not dropped, not hung
  CHECK(wait_until([&] { return !spk.device_open(); }, 1000));
  const auto got = blocks.joined();
  bool sizes = true;
  for (auto& b : blocks.blocks) sizes = sizes && b.size() == 320;
  CHECK(sizes);
  CHECK(got.size() >= 16000);
  // Find a window of the recording in what was played.
  const size_t from = 4000, len = 800;
  long best_err = 1 << 30;
  size_t best_at = 0;
  for (size_t k = 0; got.size() >= from + len && k + len <= pcm.size(); ++k) {
    long err = 0;
    for (size_t i = 0; i < len && err < best_err; ++i) err = std::max<long>(err, std::labs(long(got[from + i]) - pcm[k + i]));
    if (err < best_err) {
      best_err = err;
      best_at = k;
    }
  }
  std::printf("  pulse loopback: stream took %.0f ms, %zu blocks recorded, window found at %.3f s, max error %ld LSB\n",
              took, blocks.blocks.size(), best_at / 16000.0, best_err);
  CHECK(best_err <= 2);
  CHECK_EQ(spk.stats().device_errors, uint32_t{0});
  for (auto& l : logs.lines) std::printf("  log: %s\n", l.c_str());
}

TEST("pulse: abort() stops the stream at once (needs CZ_TEST_PULSE_SERVER)") {
  const char* server = test_server();
  if (!server) {
    std::printf("  skipped: CZ_TEST_PULSE_SERVER is not set\n");
    return;
  }
  PulseSpeakerConfig sc;
  sc.conn.server = server;
  sc.sink = test_sink();
  PulseSpeaker spk(sc, {});
  const auto tone = cz_test::sine(48000, 440, 16000, 8000);  // 3 s
  CHECK(spk.begin(16000));
  spk.write(tone.data(), tone.size());
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  CHECK(spk.busy());
  const auto t = std::chrono::steady_clock::now();
  spk.abort();
  CHECK(wait_until([&] { return !spk.busy(); }, 1000));
  CHECK(cz_test::ms_since(t) < 100);
  // A new stream right after plays out in full and on time.
  CHECK(spk.begin(16000));
  spk.write(tone.data(), 8000);
  spk.end();
  const auto t2 = std::chrono::steady_clock::now();
  CHECK(wait_until([&] { return !spk.busy(); }, 3000));
  const double took = cz_test::ms_since(t2);
  CHECK(took > 400 && took < 1500);
  std::printf("  pulse abort: busy() false after the abort, next 500 ms stream took %.0f ms\n", took);
}

TEST("pulse: the system volume without a server is no sink, quickly, and asks again only later") {
  PulseSinkMixerConfig c;
  c.conn.server = "unix:" + cz_test::data_path("no-such-pulse-socket");
  PulseSinkMixer m(c, {});
  const auto t = std::chrono::steady_clock::now();
  CHECK(!m.read().has_value());
  CHECK(!m.set_percent(50));
  CHECK(!m.set_muted(true));
  CHECK(!m.changed());
  CHECK(cz_test::ms_since(t) < 1000);
}

TEST("pulse: percent and PulseAudio's volume scale agree both ways") {
  for (int p = 0; p <= 100; ++p) CHECK_EQ(PulseSinkMixer::percent_from_volume(PulseSinkMixer::volume_from_percent(p)), p);
  CHECK_EQ(PulseSinkMixer::volume_from_percent(100), uint32_t{0x10000U});
  CHECK_EQ(PulseSinkMixer::percent_from_volume(49152), 75);
}

TEST("pulse: the system volume reads and sets the sink's level and mute (needs CZ_TEST_PULSE_SERVER)") {
  if (!test_server()) return;
  PulseSinkMixerConfig c;
  c.conn.server = test_server();
  PulseSinkMixer none(c, {});  // no session manager here, so no default sink: no audio device
  CHECK(!none.read().has_value());
  c.sink = test_sink();
  PulseSinkMixer m(c, {});
  PulseSinkMixer other(c, {});  // the launcher, another app
  CHECK(m.set_percent(30));
  CHECK(m.set_muted(false));
  auto l = m.read();
  CHECK(l.has_value());
  if (!l) return;
  CHECK_EQ(l->percent, 30);
  CHECK(!l->muted);
  CHECK(m.set_muted(true));
  CHECK(m.read()->muted);
  CHECK_EQ(m.read()->percent, 30);
  CHECK(m.set_muted(false));
  // A change from the other connection is reported, then read.
  wait_until([&] { return !m.changed(); }, 2000);
  CHECK(other.set_percent(70));
  CHECK(wait_until([&] { return m.changed(); }, 2000));
  CHECK_EQ(m.read()->percent, 70);
}
