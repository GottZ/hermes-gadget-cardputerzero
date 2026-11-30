// SPDX-License-Identifier: MIT
// Helpers shared by the audio tests.
#pragma once

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "audio/audio_common.hpp"

namespace cz_test {

inline std::string data_path(const std::string& name) { return std::string(CZ_AUDIO_TEST_DIR) + "/" + name; }

// Polls pred every millisecond until it holds or timeout_ms pass.
inline bool wait_until(const std::function<bool()>& pred, int timeout_ms) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (!pred()) {
    if (std::chrono::steady_clock::now() > end) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return true;
}

inline double ms_since(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

// A ramp that never repeats within 65536 samples: any lost, doubled or shifted sample shows.
inline std::vector<int16_t> ramp(size_t n, int start = 0) {
  std::vector<int16_t> v(n);
  for (size_t i = 0; i < n; ++i) v[i] = static_cast<int16_t>(static_cast<uint16_t>(start + static_cast<int>(i) * 7));
  return v;
}

inline std::vector<int16_t> sine(size_t n, double hz, uint32_t rate, double amp) {
  std::vector<int16_t> v(n);
  constexpr double kTwoPi = 6.283185307179586;
  for (size_t i = 0; i < n; ++i) v[i] = static_cast<int16_t>(std::lround(amp * std::sin(kTwoPi * hz * i / rate)));
  return v;
}

inline bool write_file(const std::string& path, const void* data, size_t bytes) {
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  const bool ok = std::fwrite(data, 1, bytes, f) == bytes;
  std::fclose(f);
  return ok;
}

inline std::vector<int16_t> read_raw(const std::string& path) {
  std::vector<int16_t> v;
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return v;
  int16_t buf[4096];
  size_t n;
  while ((n = std::fread(buf, 2, 4096, f)) > 0) v.insert(v.end(), buf, buf + n);
  std::fclose(f);
  return v;
}

// Collects microphone blocks from the capture thread.
struct BlockSink {
  std::mutex m;
  std::vector<std::vector<int16_t>> blocks;
  size_t keep = 1000;   // blocks beyond this are only counted
  size_t total = 0;
  cz::audio::SamplesFn fn() {
    return [this](std::vector<int16_t> b) {
      std::lock_guard<std::mutex> lk(m);
      ++total;
      if (blocks.size() < keep) blocks.push_back(std::move(b));
    };
  }
  size_t count() {
    std::lock_guard<std::mutex> lk(m);
    return total;
  }
  std::vector<int16_t> joined() {
    std::lock_guard<std::mutex> lk(m);
    std::vector<int16_t> v;
    for (auto& b : blocks) v.insert(v.end(), b.begin(), b.end());
    return v;
  }
};

// Collects log lines (the tests check that no audio content is logged by size only).
struct LogSink {
  std::mutex m;
  std::vector<std::string> lines;
  cz::audio::LogFn fn() {
    return [this](hg::LogLevel, std::string s) {
      std::lock_guard<std::mutex> lk(m);
      lines.push_back(std::move(s));
    };
  }
  bool contains(const std::string& part) {
    std::lock_guard<std::mutex> lk(m);
    for (auto& l : lines)
      if (l.find(part) != std::string::npos) return true;
    return false;
  }
};

}  // namespace cz_test
