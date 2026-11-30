// Fake sysfs/devfs trees for the peripheral tests, made at test time under the
// build directory (CZ_PERIPH_SCRATCH), one fresh directory per test.
#pragma once

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>

namespace fakefs {

inline std::string fresh_root(const std::string& name) {
  const std::string dir = std::string(CZ_PERIPH_SCRATCH) + "/" + name;
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir, ec);
  return dir;
}

inline void put(const std::string& root, const std::string& rel, const std::string& content) {
  const std::filesystem::path p = std::filesystem::path(root) / rel;
  std::filesystem::create_directories(p.parent_path());
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  f << content;
}

inline std::string get(const std::string& root, const std::string& rel) {
  std::ifstream f(std::filesystem::path(root) / rel, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

inline void remove(const std::string& root, const std::string& rel) {
  std::error_code ec;
  std::filesystem::remove(std::filesystem::path(root) / rel, ec);
}

// Polls `cond` until it holds or timeout_ms passes.
inline bool wait_for(const std::function<bool()>& cond, int timeout_ms) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < end) {
    if (cond()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return cond();
}

}  // namespace fakefs
