#include "linux_system.hpp"

#include <sys/random.h>
#include <time.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace cz {
namespace {

uint64_t mono_us() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000000ull + static_cast<uint64_t>(ts.tv_nsec) / 1000ull;
}

char level_char(hg::LogLevel level) {
  switch (level) {
    case hg::LogLevel::Debug: return 'D';
    case hg::LogLevel::Info: return 'I';
    case hg::LogLevel::Warn: return 'W';
    case hg::LogLevel::Error: return 'E';
  }
  return '?';
}

}  // namespace

LinuxSystem::LinuxSystem() : start_us_(mono_us()) {}

uint32_t LinuxSystem::now_ms() { return static_cast<uint32_t>((mono_us() - start_us_) / 1000ull); }

uint64_t LinuxSystem::now_us() { return mono_us() - start_us_; }

void LinuxSystem::random_bytes(uint8_t* out, size_t len) {
  size_t got = 0;
  while (got < len) {
    ssize_t n = getrandom(out + got, len - got, 0);
    if (n < 0) {
      if (errno == EINTR) continue;
      // getrandom cannot fail on a supported kernel once the pool is ready;
      // never hand out predictable bytes for a device key.
      std::fprintf(stderr, "fatal: getrandom failed: %s\n", std::strerror(errno));
      std::abort();
    }
    got += static_cast<size_t>(n);
  }
}

void LinuxSystem::log(hg::LogLevel level, std::string_view message) { log_from(level, "hg", message); }

void LinuxSystem::log_from(hg::LogLevel level, std::string_view tag, std::string_view message) {
  if (static_cast<int>(level) < static_cast<int>(min_level_)) return;
  char head[48];
  std::snprintf(head, sizeof(head), "%c (%u) ", level_char(level), now_ms());
  std::string line(head);
  line.append(tag).append(": ").append(message);
  std::fprintf(stderr, "%s\n", line.c_str());
  std::lock_guard<std::mutex> lock(mu_);
  if (mirror_) {
    std::fprintf(mirror_, "%s\n", line.c_str());
    std::fflush(mirror_);
  }
  ring_bytes_ += line.size() + 1;
  ring_.push_back(std::move(line));
  while (ring_bytes_ > kRingBytes && !ring_.empty()) {
    ring_bytes_ -= ring_.front().size() + 1;
    ring_.pop_front();
  }
}

std::string LinuxSystem::recent_log(size_t max_bytes) const {
  std::lock_guard<std::mutex> lock(mu_);
  size_t take = 0, bytes = 0;
  for (auto it = ring_.rbegin(); it != ring_.rend(); ++it) {
    if (bytes + it->size() + 1 > max_bytes) break;
    bytes += it->size() + 1;
    ++take;
  }
  std::string out;
  out.reserve(bytes);
  for (size_t i = ring_.size() - take; i < ring_.size(); ++i) out.append(ring_[i]).push_back('\n');
  return out;
}

bool LinuxSystem::wall_time(hg::WallTime& out) {
  time_t now = pinned_epoch_ ? static_cast<time_t>(pinned_epoch_) : time(nullptr);
  tm local{};
  if (!localtime_r(&now, &local)) return false;
  if (local.tm_year + 1900 < kFirstValidYear) return false;
  out.year = static_cast<uint16_t>(local.tm_year + 1900);
  out.month = static_cast<uint8_t>(local.tm_mon + 1);
  out.day = static_cast<uint8_t>(local.tm_mday);
  out.weekday = static_cast<uint8_t>(local.tm_wday);
  out.hour = static_cast<uint8_t>(local.tm_hour);
  out.minute = static_cast<uint8_t>(local.tm_min);
  out.second = static_cast<uint8_t>(local.tm_sec > 59 ? 59 : local.tm_sec);
  return true;
}

}  // namespace cz
