// SPDX-License-Identifier: MIT
// The backend-independent engines against fake devices the test controls:
// everything ALSA, Pulse and the WAV speaker share is checked here.
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <set>

#include "audio/capture_engine.hpp"
#include "audio/playback_engine.hpp"
#include "check.hpp"
#include "test_util.hpp"

using namespace cz::audio;
using cz_test::ramp;
using cz_test::wait_until;

namespace {

// A speaker the test plays out by hand (or instantly with auto_play).
struct FakeDevice {
  std::mutex m;
  std::condition_variable cv;
  bool open = false, woken = false, auto_play = true, fail_write = false;
  uint32_t rate = 0;
  int opens = 0, closes = 0, drops = 0;
  std::set<uint32_t> refuse;
  size_t capacity = 100000, queued = 0;
  std::vector<int16_t> all;
  std::vector<std::vector<int16_t>> streams;
  std::vector<bool> aborted;

  void play_all() {
    std::lock_guard<std::mutex> lk(m);
    queued = 0;
    cv.notify_all();
  }
  void set_capacity(size_t c) {
    std::lock_guard<std::mutex> lk(m);
    capacity = c;
    cv.notify_all();
  }
  template <class F>
  auto with(F f) {
    std::lock_guard<std::mutex> lk(m);
    return f();
  }
};

class FakeSink final : public PlaybackSink {
 public:
  explicit FakeSink(FakeDevice& d) : d_(d) {}
  bool open(uint32_t rate, std::string& error) override {
    std::lock_guard<std::mutex> lk(d_.m);
    if (d_.refuse.count(rate)) {
      error = "fake device refused " + std::to_string(rate) + " Hz";
      return false;
    }
    d_.open = true;
    d_.rate = rate;
    ++d_.opens;
    return true;
  }
  void close() override {
    std::lock_guard<std::mutex> lk(d_.m);
    if (d_.open) ++d_.closes;
    d_.open = false;
  }
  bool is_open() const override {
    std::lock_guard<std::mutex> lk(d_.m);
    return d_.open;
  }
  long room(int wait_ms) override {
    std::unique_lock<std::mutex> lk(d_.m);
    if (!d_.open) return -1;
    if (d_.auto_play) d_.queued = 0;
    if (d_.capacity > d_.queued) return static_cast<long>(d_.capacity - d_.queued);
    d_.cv.wait_for(lk, std::chrono::milliseconds(wait_ms), [&] { return d_.woken || d_.capacity > d_.queued; });
    d_.woken = false;
    return d_.capacity > d_.queued ? static_cast<long>(d_.capacity - d_.queued) : 0;
  }
  long write(const int16_t* s, size_t n) override {
    std::lock_guard<std::mutex> lk(d_.m);
    if (d_.fail_write) return -1;
    d_.all.insert(d_.all.end(), s, s + n);
    if (!d_.streams.empty()) d_.streams.back().insert(d_.streams.back().end(), s, s + n);
    d_.queued += n;
    return static_cast<long>(n);
  }
  long pending_frames() override {
    std::lock_guard<std::mutex> lk(d_.m);
    if (d_.auto_play) d_.queued = 0;
    return static_cast<long>(d_.queued);
  }
  void drop() override {
    std::lock_guard<std::mutex> lk(d_.m);
    d_.queued = 0;
    ++d_.drops;
  }
  void wake() override {
    std::lock_guard<std::mutex> lk(d_.m);
    d_.woken = true;
    d_.cv.notify_all();
  }
  void stream_begin(uint32_t) override {
    std::lock_guard<std::mutex> lk(d_.m);
    d_.streams.emplace_back();
  }
  void stream_end(bool aborted) override {
    std::lock_guard<std::mutex> lk(d_.m);
    d_.aborted.push_back(aborted);
  }

 private:
  FakeDevice& d_;
};

PlaybackConfig config(unsigned idle_close_ms = 10000) {
  PlaybackConfig c;
  c.idle_close_ms = idle_close_ms;
  c.name = "test speaker";
  return c;
}

void write_chunks(PlaybackEngine& e, const std::vector<int16_t>& s, size_t chunk) {
  for (size_t i = 0; i < s.size(); i += chunk) e.write(s.data() + i, std::min(chunk, s.size() - i));
}

}  // namespace

TEST("engine: a stream reaches the device bit-exact; busy() until it has played out") {
  FakeDevice dev;
  dev.auto_play = false;
  PlaybackEngine e(std::make_unique<FakeSink>(dev), config(), {});
  CHECK(!e.busy());
  CHECK(e.begin(16000));
  CHECK(e.busy());
  const auto pcm = ramp(16000);
  write_chunks(e, pcm, 640);
  e.end();
  CHECK(wait_until([&] { return dev.with([&] { return dev.all.size(); }) == pcm.size(); }, 2000));
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  CHECK(e.busy());  // in the device, not played yet
  dev.play_all();
  CHECK(wait_until([&] { return !e.busy(); }, 500));
  CHECK(dev.all == pcm);
  CHECK_EQ(dev.streams.size(), size_t{1});
  CHECK(dev.aborted == std::vector<bool>{false});
  const PlaybackStats s = e.stats();
  CHECK_EQ(s.frames_written, uint64_t{16000});
  CHECK_EQ(s.frames_dropped, uint64_t{0});
  CHECK_EQ(s.streams, uint64_t{1});
}

TEST("engine: playback waits for 60 ms of prefill; end() plays a shorter stream") {
  FakeDevice dev;
  PlaybackEngine e(std::make_unique<FakeSink>(dev), config(), {});
  CHECK(e.begin(16000));
  const auto pcm = ramp(1000);
  e.write(pcm.data(), 100);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  CHECK_EQ(dev.with([&] { return dev.all.size(); }), size_t{0});  // 100 < 960 samples
  e.write(pcm.data() + 100, 900);
  CHECK(wait_until([&] { return dev.with([&] { return dev.all.size(); }) == 1000; }, 1000));
  e.end();
  CHECK(wait_until([&] { return !e.busy(); }, 500));
  CHECK(e.begin(16000));
  e.write(pcm.data(), 50);
  e.end();
  CHECK(wait_until([&] { return !e.busy(); }, 500));
  CHECK_EQ(dev.all.size(), size_t{1050});
  CHECK_EQ(dev.streams.size(), size_t{2});
}

TEST("engine: write() never blocks; a full ring drops the newest audio and logs once") {
  FakeDevice dev;
  dev.capacity = 0;  // the device takes nothing until the test opens it up
  cz_test::LogSink logs;
  PlaybackConfig c = config();
  c.buffer_ms = 100;  // 1600 samples at 16 kHz
  PlaybackEngine e(std::make_unique<FakeSink>(dev), c, logs.fn());
  CHECK(e.begin(16000));
  CHECK_EQ(e.buffer_bytes(), size_t{3200});
  const auto pcm = ramp(3000);
  const auto t = std::chrono::steady_clock::now();
  write_chunks(e, pcm, 500);
  CHECK(cz_test::ms_since(t) < 50);
  PlaybackStats s = e.stats();
  CHECK_EQ(s.frames_queued, uint64_t{1600});
  CHECK_EQ(s.frames_dropped, uint64_t{1400});
  size_t full_lines = 0;
  for (auto& l : logs.lines)
    if (l.find("buffer full") != std::string::npos) ++full_lines;
  CHECK_EQ(full_lines, size_t{1});
  dev.set_capacity(100000);
  e.end();
  CHECK(wait_until([&] { return !e.busy(); }, 1000));
  CHECK(dev.all == std::vector<int16_t>(pcm.begin(), pcm.begin() + 1600));
}

TEST("engine: abort() drops at once; audio written right after begin() survives it") {
  FakeDevice dev;
  dev.auto_play = false;
  dev.capacity = 1000;
  PlaybackEngine e(std::make_unique<FakeSink>(dev), config(), {});
  CHECK(e.begin(16000));
  const auto first = ramp(16000);
  write_chunks(e, first, 640);
  CHECK(wait_until([&] { return dev.with([&] { return dev.all.size(); }) == 1000; }, 1000));
  const auto second = ramp(3000, 5000);
  const auto t = std::chrono::steady_clock::now();
  e.abort();
  CHECK(e.begin(16000));  // no wait in between
  write_chunks(e, second, 640);
  e.end();
  CHECK(cz_test::ms_since(t) < 20);  // none of it blocks
  CHECK(wait_until([&] { return dev.with([&] { return dev.drops; }) == 1; }, 200));
  dev.with([&] {
    dev.auto_play = true;
    dev.cv.notify_all();
    return 0;
  });
  CHECK(wait_until([&] { return !e.busy(); }, 1000));
  CHECK_EQ(dev.streams.size(), size_t{2});
  CHECK(dev.aborted == (std::vector<bool>{true, false}));
  CHECK_EQ(dev.streams[0].size(), size_t{1000});  // only what the device held before the abort
  CHECK(dev.streams[1] == second);                 // nothing of the old stream, nothing lost
}

TEST("engine: busy() turns false right after abort()") {
  FakeDevice dev;
  dev.auto_play = false;
  PlaybackEngine e(std::make_unique<FakeSink>(dev), config(), {});
  CHECK(e.begin(16000));
  const auto pcm = ramp(8000);
  write_chunks(e, pcm, 640);
  e.end();
  CHECK(wait_until([&] { return dev.with([&] { return dev.all.size(); }) == pcm.size(); }, 1000));
  CHECK(e.busy());
  e.abort();
  CHECK(wait_until([&] { return !e.busy(); }, 50));
}

TEST("engine: begin() replaces a stream that is still playing") {
  FakeDevice dev;
  dev.auto_play = false;
  dev.capacity = 2000;
  PlaybackEngine e(std::make_unique<FakeSink>(dev), config(), {});
  CHECK(e.begin(16000));
  write_chunks(e, ramp(8000), 640);
  CHECK(wait_until([&] { return dev.with([&] { return dev.all.size(); }) == 2000; }, 1000));
  CHECK(e.begin(16000));
  const auto next = ramp(2000, 333);
  e.write(next.data(), next.size());
  e.end();
  CHECK(wait_until([&] { return dev.with([&] { return dev.streams.size() == 2 && dev.streams[1].size() == 2000; }); },
                   1000));
  dev.play_all();
  CHECK(wait_until([&] { return !e.busy(); }, 500));
  CHECK(dev.streams[1] == next);
  CHECK_EQ(dev.aborted.size(), size_t{2});
  CHECK(dev.aborted[0]);
}

TEST("engine: an unusable rate is refused by begin() with a reason") {
  FakeDevice dev;
  dev.refuse = {24000};
  PlaybackEngine e(std::make_unique<FakeSink>(dev), config(), {});
  CHECK(!e.begin(24000));
  CHECK(e.last_error().find("refused 24000") != std::string::npos);
  CHECK(!e.busy());
  CHECK(e.begin(16000));
  e.end();
  CHECK(!e.begin(96000));  // above max_rate: the ring is not reserved for it
  CHECK(e.last_error().find("96000") != std::string::npos);
  CHECK_EQ(e.stats().device_opens, uint32_t{1});
}

TEST("engine: buffer_bytes() follows the stream rate") {
  FakeDevice dev;
  PlaybackEngine e(std::make_unique<FakeSink>(dev), config(), {});
  CHECK_EQ(e.buffer_bytes(), size_t{128000});  // 4000 ms at the expected 16 kHz
  CHECK(e.begin(24000));
  CHECK_EQ(e.buffer_bytes(), size_t{192000});
  CHECK(e.begin(48000));
  CHECK_EQ(e.buffer_bytes(), size_t{384000});
  e.abort();
}

TEST("engine: software gain scales the samples, 1.0 leaves them bit-exact") {
  FakeDevice dev;
  PlaybackEngine e(std::make_unique<FakeSink>(dev), config(), {});
  e.set_gain(0.5f);
  CHECK(e.begin(16000));
  const int16_t s[] = {1000, -1000, 3, 32767};
  e.write(s, 4);
  e.end();
  CHECK(wait_until([&] { return !e.busy(); }, 500));
  CHECK(dev.all == (std::vector<int16_t>{500, -500, 2, 16384}));
}

TEST("engine: the device closes after idle_close_ms and reopens for the next stream") {
  FakeDevice dev;
  PlaybackEngine e(std::make_unique<FakeSink>(dev), config(50), {});
  CHECK(!e.device_open());
  CHECK(e.begin(16000));
  CHECK(e.device_open());
  const auto pcm = ramp(2000);
  e.write(pcm.data(), pcm.size());
  e.end();
  CHECK(wait_until([&] { return !e.busy(); }, 500));
  CHECK(wait_until([&] { return !e.device_open(); }, 500));
  CHECK_EQ(dev.closes, 1);
  const auto t = std::chrono::steady_clock::now();
  CHECK(e.begin(16000));  // a known rate: no wait for the device
  CHECK(cz_test::ms_since(t) < 5);
  e.write(pcm.data(), pcm.size());
  e.end();
  CHECK(wait_until([&] { return !e.busy(); }, 500));
  CHECK_EQ(dev.opens, 2);
  CHECK_EQ(dev.all.size(), size_t{4000});
}

TEST("engine: a device failing mid-stream ends the stream; begin() asks the device again") {
  FakeDevice dev;
  cz_test::LogSink logs;
  PlaybackEngine e(std::make_unique<FakeSink>(dev), config(), logs.fn());
  CHECK(e.begin(16000));
  dev.with([&] { return dev.fail_write = true; });
  const auto pcm = ramp(2000);
  e.write(pcm.data(), pcm.size());
  CHECK(wait_until([&] { return !e.busy(); }, 500));
  CHECK(e.last_error().find("failed") != std::string::npos);
  CHECK(!e.device_open());
  CHECK(logs.contains("device failed"));
  dev.with([&] {
    dev.fail_write = false;
    dev.refuse = {16000};
    return 0;
  });
  CHECK(!e.begin(16000));  // the rate is no longer trusted: the device is asked, and refuses
  dev.with([&] {
    dev.refuse.clear();
    return 0;
  });
  CHECK(e.begin(16000));
  e.write(pcm.data(), pcm.size());
  e.end();
  CHECK(wait_until([&] { return !e.busy(); }, 500));
  CHECK_EQ(e.stats().device_errors, uint32_t{1});
}

TEST("engine: a pending count that never moves counts as played out after its own length") {
  // PipeWire's pulse server keeps reporting its sink latency once a stream has ended.
  FakeDevice dev;
  dev.auto_play = false;
  PlaybackEngine e(std::make_unique<FakeSink>(dev), config(), {});
  CHECK(e.begin(16000));
  const auto pcm = ramp(2000);  // 125 ms
  e.write(pcm.data(), pcm.size());
  const auto t = std::chrono::steady_clock::now();
  e.end();
  CHECK(wait_until([&] { return !e.busy(); }, 3000));
  const double took = cz_test::ms_since(t);
  CHECK(took > 300 && took < 900);
  CHECK_EQ(dev.drops, 1);  // whatever a stuck device holds is cleared
  CHECK(dev.aborted == std::vector<bool>{false});
}

TEST("engine: a drain stuck with seconds of audio pending is dropped after 2 s") {
  FakeDevice dev;
  dev.auto_play = false;
  PlaybackEngine e(std::make_unique<FakeSink>(dev), config(), {});
  CHECK(e.begin(16000));
  const auto pcm = ramp(48000);  // 3 s, all of it in the device
  write_chunks(e, pcm, 4000);
  CHECK(wait_until([&] { return dev.with([&] { return dev.all.size(); }) == pcm.size(); }, 1000));
  const auto t = std::chrono::steady_clock::now();
  e.end();
  CHECK(wait_until([&] { return !e.busy(); }, 4000));
  const double took = cz_test::ms_since(t);
  CHECK(took > 1900 && took < 2600);
  CHECK_EQ(dev.drops, 1);
  CHECK(dev.aborted == std::vector<bool>{true});
}

// --------------------------------------------------------------------------
// Capture

namespace {

struct FakeMic {
  std::mutex m;
  bool open = false, fail_open = false;
  uint32_t rate = 0;
  unsigned channels = 0;
  size_t period = 0, pos = 0;
  int opens = 0, closes = 0;
  std::vector<int16_t> data;  // interleaved
};

class FakeSource final : public CaptureSource {
 public:
  explicit FakeSource(FakeMic& d) : d_(d) {}
  bool open(uint32_t rate, unsigned channels, size_t period, std::string& error) override {
    std::lock_guard<std::mutex> lk(d_.m);
    if (d_.fail_open) {
      error = "fake mic missing";
      return false;
    }
    d_.open = true;
    d_.rate = rate;
    d_.channels = channels;
    d_.period = period;
    d_.pos = 0;
    ++d_.opens;
    return true;
  }
  void close() override {
    std::lock_guard<std::mutex> lk(d_.m);
    d_.open = false;
    ++d_.closes;
  }
  // Odd-sized reads, so the engine has to assemble its blocks.
  long read(int16_t* out, size_t frames, int) override {
    std::this_thread::sleep_for(std::chrono::microseconds(200));
    std::lock_guard<std::mutex> lk(d_.m);
    if (!d_.open) return -1;
    const size_t n = std::min<size_t>(frames, 77);
    for (size_t i = 0; i < n * d_.channels; ++i) out[i] = d_.pos < d_.data.size() ? d_.data[d_.pos++] : 0;
    return static_cast<long>(n);
  }
  void wake() override {}

 private:
  FakeMic& d_;
};

CaptureConfig mic_config(unsigned channels, int channel, float gain) {
  CaptureConfig c;
  c.channels = channels;
  c.channel = channel;
  c.gain = gain;
  return c;
}

}  // namespace

TEST("capture: 20 ms blocks, channels averaged, stop() ends the thread and closes the device") {
  FakeMic mic;
  const auto left = ramp(4000);
  for (size_t i = 0; i < left.size(); ++i) {
    mic.data.push_back(left[i]);
    mic.data.push_back(static_cast<int16_t>(left[i] + 2));
  }
  for (auto& v : mic.data) v = static_cast<int16_t>(v / 4 * 2);  // even samples: the mean is exact
  cz_test::BlockSink blocks;
  CaptureEngine e(std::make_unique<FakeSource>(mic), mic_config(2, -1, 1.0f), blocks.fn(), {});
  CHECK(e.start(16000));
  CHECK(mic.open);
  CHECK(wait_until([&] { return blocks.count() >= 10; }, 2000));
  e.stop();
  CHECK(!mic.open);
  const size_t after_stop = blocks.count();
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  CHECK_EQ(blocks.count(), after_stop);
  bool sizes = true;
  for (auto& b : blocks.blocks) sizes = sizes && b.size() == 320;
  CHECK(sizes);
  const auto got = blocks.joined();
  bool same = true;
  for (size_t i = 0; i < 3200; ++i)
    same = same && got[i] == static_cast<int16_t>((mic.data[2 * i] + mic.data[2 * i + 1]) / 2);
  CHECK(same);
}

TEST("capture: picks one channel and applies the gain") {
  FakeMic mic;
  for (int i = 0; i < 2000; ++i) {
    mic.data.push_back(static_cast<int16_t>(i));
    mic.data.push_back(static_cast<int16_t>(-2 * i));
  }
  cz_test::BlockSink blocks;
  CaptureEngine e(std::make_unique<FakeSource>(mic), mic_config(2, 1, 0.5f), blocks.fn(), {});
  CHECK(e.start(24000));
  CHECK(wait_until([&] { return blocks.count() >= 2; }, 2000));
  e.stop();
  CHECK_EQ(blocks.blocks[0].size(), size_t{480});  // 20 ms at 24 kHz
  const auto got = blocks.joined();
  CHECK(got[0] == 0 && got[1] == -1 && got[100] == -100 && got[959] == -959);
}

TEST("capture: start() fails cleanly and says why") {
  FakeMic mic;
  mic.fail_open = true;
  cz_test::BlockSink blocks;
  CaptureEngine e(std::make_unique<FakeSource>(mic), mic_config(1, -1, 1.0f), blocks.fn(), {});
  CHECK(!e.start(16000));
  CHECK(e.last_error().find("missing") != std::string::npos);
  CHECK(!e.running());
  CaptureEngine bad(std::make_unique<FakeSource>(mic), mic_config(2, 2, 1.0f), blocks.fn(), {});
  mic.fail_open = false;
  CHECK(!bad.start(16000));
  CHECK(bad.last_error().find("channel 2") != std::string::npos);
  CHECK_EQ(mic.opens, 0);
}

TEST("capture: start() at another rate reopens the device") {
  FakeMic mic;
  cz_test::BlockSink blocks;
  CaptureEngine e(std::make_unique<FakeSource>(mic), mic_config(1, -1, 1.0f), blocks.fn(), {});
  CHECK(e.start(16000));
  CHECK(e.start(16000));  // already running at that rate
  CHECK_EQ(mic.opens, 1);
  CHECK(e.start(24000));
  CHECK_EQ(mic.opens, 2);
  CHECK_EQ(mic.closes, 1);
  CHECK_EQ(mic.rate, uint32_t{24000});
  e.stop();
  CHECK_EQ(mic.closes, 2);
}
