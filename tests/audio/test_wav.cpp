// SPDX-License-Identifier: MIT
// WAV files and the WAV file microphone and speaker.
#include <cstring>

#include "audio/wav_file_audio.hpp"
#include "audio/wav_io.hpp"
#include "check.hpp"
#include "test_util.hpp"

using namespace cz::audio;
using cz_test::data_path;
using cz_test::ramp;
using cz_test::wait_until;

TEST("wav: write and read back; other encodings are refused") {
  const auto st = ramp(2000);
  std::string err;
  CHECK(write_wav(data_path("rt.wav"), 24000, 2, st.data(), st.size(), err));
  WavData w;
  CHECK(read_wav(data_path("rt.wav"), w, err));
  CHECK_EQ(w.rate, uint32_t{24000});
  CHECK_EQ(w.channels, 2u);
  CHECK(w.samples == st);

  // An 8-bit header.
  uint8_t h[44];
  std::FILE* f = std::fopen(data_path("rt.wav").c_str(), "rb");
  CHECK(f && std::fread(h, 1, 44, f) == 44);
  if (f) std::fclose(f);
  h[34] = 8;
  CHECK(cz_test::write_file(data_path("eight.wav"), h, sizeof h));
  CHECK(!read_wav(data_path("eight.wav"), w, err));
  CHECK(err.find("16-bit") != std::string::npos);
  CHECK(cz_test::write_file(data_path("junk.wav"), "hello world, no wave", 20));
  CHECK(!read_wav(data_path("junk.wav"), w, err));
  CHECK(!read_wav(data_path("missing.wav"), w, err));
}

TEST("wav: WavWriter keeps the header current and truncates") {
  WavWriter wr;
  std::string err;
  CHECK(wr.open(data_path("trunc.wav"), 16000, 1, err));
  const auto s = ramp(1000);
  CHECK(wr.append(s.data(), s.size()));
  CHECK(wr.truncate(400));
  CHECK(wr.append(s.data(), 100));
  wr.close();
  WavData w;
  CHECK(read_wav(data_path("trunc.wav"), w, err));
  CHECK_EQ(w.samples.size(), size_t{500});
  CHECK(std::equal(s.begin(), s.begin() + 400, w.samples.begin()));
  CHECK(std::equal(s.begin(), s.begin() + 100, w.samples.begin() + 400));
}

TEST("wav: WavFileMic delivers the file in real-time 20 ms blocks, then silence") {
  const auto pcm = ramp(6400);  // 400 ms at 16 kHz
  std::string err;
  CHECK(write_wav(data_path("mic16.wav"), 16000, 1, pcm.data(), pcm.size(), err));
  cz_test::BlockSink blocks;
  WavFileMic mic(data_path("mic16.wav"), blocks.fn(), {});
  const auto t = std::chrono::steady_clock::now();
  CHECK(mic.start(16000));
  CHECK(wait_until([&] { return blocks.count() >= 10; }, 2000));
  const double ten = cz_test::ms_since(t);
  CHECK(ten >= 190 && ten < 400);  // real time: 10 x 20 ms
  CHECK(!mic.exhausted());
  CHECK(wait_until([&] { return blocks.count() >= 25; }, 2000));
  CHECK(mic.exhausted());
  mic.stop();
  const size_t n = blocks.count();
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  CHECK_EQ(blocks.count(), n);
  bool sizes = true;
  for (auto& b : blocks.blocks) sizes = sizes && b.size() == 320;
  CHECK(sizes);
  const auto got = blocks.joined();
  CHECK(std::equal(pcm.begin(), pcm.end(), got.begin()));
  bool silent = true;
  for (size_t i = pcm.size(); i < got.size(); ++i) silent = silent && got[i] == 0;
  CHECK(silent);
}

TEST("wav: WavFileMic averages stereo and resamples to the requested rate") {
  const auto st = ramp(6400);  // 200 ms of stereo at 16 kHz
  std::string err;
  CHECK(write_wav(data_path("mic_st.wav"), 16000, 2, st.data(), st.size(), err));
  cz_test::BlockSink blocks;
  WavFileMic mic(data_path("mic_st.wav"), blocks.fn(), {});
  CHECK(mic.start(24000));
  CHECK(wait_until([&] { return blocks.count() >= 10; }, 2000));
  mic.stop();
  CHECK_EQ(blocks.blocks[0].size(), size_t{480});
  const auto want = resample_linear(to_mono(st, 2), 16000, 24000);
  CHECK_EQ(want.size(), size_t{4800});
  const auto got = blocks.joined();
  CHECK(std::equal(want.begin(), want.end(), got.begin()));
  // start() again plays the file from its beginning.
  cz_test::BlockSink again;
  WavFileMic mic2(data_path("mic_st.wav"), again.fn(), {});
  CHECK(mic2.start(24000));
  CHECK(wait_until([&] { return again.count() >= 1; }, 1000));
  mic2.stop();
  CHECK(mic2.start(24000));
  mic2.stop();
}

TEST("wav: WavFileMic refuses a file it cannot read") {
  cz_test::BlockSink blocks;
  WavFileMic mic(data_path("nope.wav"), blocks.fn(), {});
  CHECK(!mic.start(16000));
  CHECK(mic.last_error().find("nope.wav") != std::string::npos);
}

TEST("wav: WavFileSpeaker plays in real time and records each stream") {
  WavFileSpeakerOptions o;
  o.idle_close_ms = 100;
  WavFileSpeaker spk(data_path("spk.wav"), {}, o);
  CHECK_EQ(spk.buffer_bytes(), size_t{128000});
  CHECK_EQ(spk.file_name(1), data_path("spk-001.wav"));
  const auto pcm = ramp(4800);  // 300 ms
  const auto t = std::chrono::steady_clock::now();
  CHECK(spk.begin(16000));
  spk.write(pcm.data(), pcm.size());
  spk.end();
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  CHECK(spk.busy());
  CHECK(wait_until([&] { return !spk.busy(); }, 2000));
  const double took = cz_test::ms_since(t);
  CHECK(took >= 280 && took < 600);
  CHECK_EQ(spk.files_written(), 1u);
  WavData w;
  std::string err;
  CHECK(read_wav(spk.file_name(1), w, err));
  CHECK(w.rate == 16000 && w.channels == 1);
  CHECK(w.samples == pcm);
  CHECK(wait_until([&] { return !spk.device_open(); }, 1000));
}

TEST("wav: WavFileSpeaker abort() cuts at the play position; begin() right after keeps everything") {
  WavFileSpeaker spk(data_path("ab.wav"), {});
  const auto first = ramp(32000);  // 2 s
  const auto second = ramp(3200, 999);
  CHECK(spk.begin(16000));
  spk.write(first.data(), first.size());
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  spk.abort();
  CHECK(spk.begin(16000));
  spk.write(second.data(), second.size());
  spk.end();
  CHECK(wait_until([&] { return !spk.busy(); }, 2000));
  CHECK_EQ(spk.files_written(), 2u);
  WavData a, b;
  std::string err;
  CHECK(read_wav(spk.file_name(1), a, err));
  CHECK(read_wav(spk.file_name(2), b, err));
  // About 300 ms played before the abort; the second at most 100 ms of device buffer more was dropped.
  CHECK(a.samples.size() >= 3200 && a.samples.size() <= 7200);
  CHECK(std::equal(a.samples.begin(), a.samples.end(), first.begin()));
  CHECK(b.samples == second);
}

TEST("wav: WavFileSpeaker volume scales what is played") {
  WavFileSpeaker spk(data_path("vol.wav"), {});
  spk.set_volume(50);  // 0.125
  std::vector<int16_t> s(1600, 8000);
  CHECK(spk.begin(16000));
  spk.write(s.data(), s.size());
  spk.end();
  CHECK(wait_until([&] { return !spk.busy(); }, 1000));
  WavData w;
  std::string err;
  CHECK(read_wav(spk.file_name(1), w, err));
  CHECK_EQ(w.samples.size(), size_t{1600});
  CHECK(!w.samples.empty() && w.samples[0] == 1000 && w.samples.back() == 1000);
}
