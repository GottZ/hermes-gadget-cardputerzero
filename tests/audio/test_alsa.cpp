// SPDX-License-Identifier: MIT
// AlsaMic and AlsaSpeaker without sound hardware. The test points
// ALSA_CONFIG_PATH at data/alsa-test.conf, which includes the system's
// alsa.conf and adds
//   czin:IN=<file>   a capture PCM of type file over the null PCM, reading <file>
//   czfixed48k       a plug PCM whose slave runs only at 48 kHz and that has no
//                    rate converter: it refuses other rates like a hw device
// and the speaker writes through the system's file:FILE=<file> PCM. The null
// PCM takes and gives audio in zero time (first test), so these tests check
// content, block sizes, channel mapping, state and errors; timing (busy() over
// real time, abort() before the audio played) is covered by the engine tests
// and the WAV speaker, which share the code.
#include <alsa/asoundlib.h>

#include <cstdio>
#include <cstdlib>

#include "audio/alsa_audio.hpp"
#include "check.hpp"
#include "test_util.hpp"

using namespace cz::audio;
using cz_test::data_path;
using cz_test::ramp;
using cz_test::wait_until;

namespace {

void quiet_alsa(const char*, int, const char*, int, const char*, ...) {}

void use_test_config() {
  static bool done = false;
  if (done) return;
  done = true;
  const std::string conf = data_path("alsa-test.conf");
  const std::string text = std::string("<") + snd_config_topdir() + "/alsa.conf>\n" +
                           "pcm.czin {\n"
                           "  @args [ IN ]\n"
                           "  @args.IN { type string }\n"
                           "  type file\n"
                           "  slave.pcm \"null\"\n"
                           "  file \"/dev/null\"\n"
                           "  infile $IN\n"
                           "  format \"raw\"\n"
                           "}\n"
                           "pcm.czfixed48k {\n"
                           "  type plug\n"
                           "  slave { pcm \"null\" rate 48000 }\n"
                           "  rate_converter \"cz_no_such_converter\"\n"
                           "}\n";
  cz_test::write_file(conf, text.data(), text.size());
  setenv("ALSA_CONFIG_PATH", conf.c_str(), 1);
  // alsa-lib reports the deliberately failing converter on stderr; keep the test log readable.
  snd_lib_error_set_handler(&quiet_alsa);
}

AlsaSpeakerConfig speaker_to(const std::string& file, unsigned channels = 1) {
  std::remove(file.c_str());
  AlsaSpeakerConfig c;
  c.device = "file:FILE=" + file;
  c.channels = channels;
  c.idle_close_ms = 50;  // closing flushes the file plugin's buffer
  return c;
}

// Plays a stream and waits until it has played and the device is closed again.
bool play(AlsaSpeaker& spk, const std::vector<int16_t>& pcm, uint32_t rate = 16000) {
  if (!spk.begin(rate)) return false;
  for (size_t i = 0; i < pcm.size(); i += 640) spk.write(pcm.data() + i, std::min<size_t>(640, pcm.size() - i));
  spk.end();
  return wait_until([&] { return !spk.busy(); }, 2000) && wait_until([&] { return !spk.device_open(); }, 2000);
}

}  // namespace

TEST("alsa: the null PCM takes audio in zero time (what the test device does)") {
  use_test_config();
  snd_pcm_t* pcm = nullptr;
  CHECK(snd_pcm_open(&pcm, "null", SND_PCM_STREAM_PLAYBACK, 0) == 0);
  if (!pcm) return;
  CHECK(snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 1, 16000, 1, 100000) == 0);
  const auto s = ramp(320);
  const auto t = std::chrono::steady_clock::now();
  for (int i = 0; i < 50; ++i) snd_pcm_writei(pcm, s.data(), s.size());  // 1 s of audio
  snd_pcm_drain(pcm);
  CHECK(cz_test::ms_since(t) < 100);
  snd_pcm_close(pcm);
}

TEST("alsa: AlsaSpeaker writes bit-exact; end() delivers everything; busy() and the device follow the stream") {
  use_test_config();
  const std::string out = data_path("alsa_out.raw");
  AlsaSpeaker spk(speaker_to(out), {});
  CHECK(!spk.busy());
  CHECK(!spk.device_open());
  CHECK_EQ(spk.buffer_bytes(), size_t{128000});
  CHECK(spk.begin(16000));
  CHECK(spk.busy());
  CHECK(spk.device_open());  // opened by begin()
  const auto pcm = ramp(16000);
  for (size_t i = 0; i < pcm.size(); i += 640) spk.write(pcm.data() + i, 640);
  CHECK(spk.busy());
  spk.end();
  CHECK(wait_until([&] { return !spk.busy(); }, 2000));
  CHECK(wait_until([&] { return !spk.device_open(); }, 2000));  // closed after idle_close_ms
  CHECK(cz_test::read_raw(out) == pcm);
  const PlaybackStats st = spk.stats();
  CHECK_EQ(st.frames_written, uint64_t{16000});
  CHECK_EQ(st.frames_dropped, uint64_t{0});
}

TEST("alsa: AlsaSpeaker puts the mono stream on both channels of a stereo device") {
  use_test_config();
  const std::string out = data_path("alsa_out_st.raw");
  AlsaSpeaker spk(speaker_to(out, 2), {});
  const auto pcm = ramp(4800);
  CHECK(play(spk, pcm, 24000));
  const auto got = cz_test::read_raw(out);
  CHECK_EQ(got.size(), pcm.size() * 2);
  bool same = got.size() == pcm.size() * 2;
  for (size_t i = 0; same && i < pcm.size(); ++i) same = got[2 * i] == pcm[i] && got[2 * i + 1] == pcm[i];
  CHECK(same);
}

TEST("alsa: audio written right after abort() and begin() is played whole") {
  use_test_config();
  const std::string out = data_path("alsa_abort.raw");
  AlsaSpeaker spk(speaker_to(out), {});
  const auto first = ramp(16000);
  const auto second = ramp(4000, 4242);
  CHECK(spk.begin(16000));
  for (size_t i = 0; i < first.size(); i += 640) spk.write(first.data() + i, 640);
  spk.abort();
  CHECK(spk.begin(16000));
  spk.write(second.data(), second.size());
  spk.end();
  CHECK(wait_until([&] { return !spk.busy(); }, 2000));
  CHECK(wait_until([&] { return !spk.device_open(); }, 2000));
  const auto got = cz_test::read_raw(out);
  // The zero-time device may have taken some of the first stream before the
  // abort; whatever it took is a prefix, and the second stream follows complete.
  CHECK(got.size() >= second.size() && got.size() <= first.size() + second.size());
  if (got.size() >= second.size()) {
    const size_t pre = got.size() - second.size();
    CHECK(std::equal(second.begin(), second.end(), got.begin() + static_cast<std::ptrdiff_t>(pre)));
    CHECK(std::equal(got.begin(), got.begin() + static_cast<std::ptrdiff_t>(pre), first.begin()));
  }
}

TEST("alsa: software volume scales; a mixer control that is missing falls back to it") {
  use_test_config();
  const std::string out = data_path("alsa_vol.raw");
  cz_test::LogSink logs;
  AlsaSpeakerConfig c = speaker_to(out);
  c.mixer_card = "hw:7";
  c.mixer_control = "Cz No Such Control";
  AlsaSpeaker spk(c, logs.fn());
  spk.set_volume(50);
  CHECK(!spk.hardware_volume());
  CHECK(logs.contains("software volume"));
  const std::vector<int16_t> pcm(3200, 8000);
  CHECK(play(spk, pcm));
  const auto got = cz_test::read_raw(out);
  CHECK_EQ(got.size(), pcm.size());
  CHECK(!got.empty() && got.front() == 1000 && got.back() == 1000);  // 8000 x 0.5^3
  spk.set_volume(100);
  CHECK(play(spk, pcm));
  const auto full = cz_test::read_raw(out);
  CHECK(!full.empty() && full.front() == 8000);
}

TEST("alsa: a device that cannot run the rate, or is missing, is refused with a reason") {
  use_test_config();
  AlsaSpeakerConfig c;
  c.device = "czfixed48k";
  AlsaSpeaker fixed(c, {});
  CHECK(!fixed.begin(16000));
  CHECK(fixed.last_error().find("16000") != std::string::npos);
  CHECK(!fixed.busy());
  CHECK(fixed.begin(48000));
  fixed.abort();
  c.device = "hw:7,0";
  AlsaSpeaker missing(c, {});
  CHECK(!missing.begin(16000));
  CHECK(missing.last_error().find("cannot open") != std::string::npos);
}

TEST("alsa: AlsaMic reads known samples in 20 ms blocks, then stop() ends the thread") {
  use_test_config();
  const std::string in = data_path("alsa_in_mono.raw");
  const auto pcm = ramp(8000);
  CHECK(cz_test::write_file(in, pcm.data(), pcm.size() * 2));
  cz_test::BlockSink blocks;
  AlsaMicConfig c;
  c.device = "czin:IN=" + in;
  AlsaMic mic(c, blocks.fn(), {});
  CHECK(mic.start(16000));
  CHECK(wait_until([&] { return blocks.count() >= 40; }, 2000));
  mic.stop();
  const size_t n = blocks.count();
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  CHECK_EQ(blocks.count(), n);
  bool sizes = true;
  for (auto& b : blocks.blocks) sizes = sizes && b.size() == 320;
  CHECK(sizes);
  const auto got = blocks.joined();
  CHECK(got.size() >= 12800);
  CHECK(std::equal(pcm.begin(), pcm.end(), got.begin()));
  bool silent = true;
  for (size_t i = pcm.size(); i < 12800; ++i) silent = silent && got[i] == 0;  // after the end of the file
  CHECK(silent);
}

TEST("alsa: AlsaMic averages or picks the channels of a stereo device (24 kHz)") {
  use_test_config();
  const std::string in = data_path("alsa_in_st.raw");
  std::vector<int16_t> st;
  for (int i = 0; i < 4800; ++i) {
    st.push_back(static_cast<int16_t>(2 * i));
    st.push_back(static_cast<int16_t>(-4 * i));
  }
  CHECK(cz_test::write_file(in, st.data(), st.size() * 2));
  for (int channel : {-1, 1}) {
    cz_test::BlockSink blocks;
    AlsaMicConfig c;
    c.device = "czin:IN=" + in;
    c.channels = 2;
    c.channel = channel;
    AlsaMic mic(c, blocks.fn(), {});
    CHECK(mic.start(24000));
    CHECK(wait_until([&] { return blocks.count() >= 10; }, 2000));
    mic.stop();
    CHECK_EQ(blocks.blocks[0].size(), size_t{480});
    const auto got = blocks.joined();
    bool ok = got.size() >= 4800;
    for (int i = 0; ok && i < 4800; ++i) ok = got[i] == static_cast<int16_t>(channel < 0 ? -i : -4 * i);
    CHECK(ok);
  }
}

TEST("alsa: AlsaMic refuses a missing device and a channel the device lacks") {
  use_test_config();
  cz_test::BlockSink blocks;
  AlsaMicConfig c;
  c.device = "hw:7,0";
  AlsaMic mic(c, blocks.fn(), {});
  CHECK(!mic.start(16000));
  CHECK(mic.last_error().find("cannot open") != std::string::npos);
  AlsaMicConfig c2;
  c2.device = "null";
  c2.channel = 1;  // one channel configured
  AlsaMic bad(c2, blocks.fn(), {});
  CHECK(!bad.start(16000));
  CHECK(!bad.last_error().empty());
}
