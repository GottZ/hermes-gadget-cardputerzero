// SPDX-License-Identifier: MIT
#include "capture_engine.hpp"

#include <algorithm>
#include <vector>

namespace cz::audio {

namespace {
constexpr int kReadWaitMs = 100;  // longest wait for input before re-checking stop
}

CaptureEngine::CaptureEngine(std::unique_ptr<CaptureSource> source, CaptureConfig cfg, SamplesFn on_samples, LogFn log)
    : source_(std::move(source)), cfg_(std::move(cfg)), on_samples_(std::move(on_samples)), log_(std::move(log)) {}

CaptureEngine::~CaptureEngine() { stop(); }

void CaptureEngine::log(hg::LogLevel level, const std::string& msg) const {
  if (log_) log_(level, cfg_.name + ": " + msg);
}

bool CaptureEngine::start(uint32_t rate) {
  if (running_) {
    if (rate == this->rate()) return true;
    stop();
  }
  std::string err;
  if (rate == 0) err = "unsupported rate 0 Hz";
  else if (cfg_.channels == 0) err = "no channels configured";
  else if (cfg_.channel >= static_cast<int>(cfg_.channels))
    err = "channel " + std::to_string(cfg_.channel) + " of " + std::to_string(cfg_.channels) + " does not exist";
  const size_t period = std::max<size_t>(1, static_cast<size_t>(rate) * cfg_.period_ms / 1000);
  if (err.empty() && !source_->open(rate, cfg_.channels, period, err) && err.empty()) err = "device unavailable";
  if (!err.empty()) {
    {
      std::lock_guard<std::mutex> lk(mu_);
      last_error_ = err;
    }
    log(hg::LogLevel::Error, err);
    return false;
  }
  {
    std::lock_guard<std::mutex> lk(mu_);
    rate_ = rate;
    ++stats_.opens;
  }
  stop_ = false;
  running_ = true;
  thread_ = std::thread([this, rate, period] { run(rate, period); });
  return true;
}

void CaptureEngine::stop() {
  if (!running_) return;
  stop_ = true;
  source_->wake();
  if (thread_.joinable()) thread_.join();
  source_->close();
  running_ = false;
}

bool CaptureEngine::running() const { return running_; }

uint32_t CaptureEngine::rate() const {
  std::lock_guard<std::mutex> lk(mu_);
  return rate_;
}

std::string CaptureEngine::last_error() const {
  std::lock_guard<std::mutex> lk(mu_);
  return last_error_;
}

CaptureStats CaptureEngine::stats() const {
  std::lock_guard<std::mutex> lk(mu_);
  CaptureStats s = stats_;
  s.overruns = source_->overruns();
  return s;
}

void CaptureEngine::run(uint32_t rate, size_t period) {
  (void)rate;
  const unsigned ch = cfg_.channels;
  std::vector<int16_t> raw(period * ch);
  size_t filled = 0;
  while (!stop_) {
    const long n = source_->read(raw.data() + filled * ch, period - filled, kReadWaitMs);
    if (stop_) break;
    if (n < 0) {
      {
        std::lock_guard<std::mutex> lk(mu_);
        last_error_ = "device failed while recording";
      }
      log(hg::LogLevel::Error, "device failed while recording");
      break;  // the device stays open until stop()
    }
    filled += static_cast<size_t>(n);
    if (filled < period) continue;
    filled = 0;
    std::vector<int16_t> block(period);
    downmix(raw.data(), period, ch, cfg_.channel, cfg_.gain, block.data());
    {
      std::lock_guard<std::mutex> lk(mu_);
      ++stats_.blocks;
      stats_.frames += period;
    }
    if (on_samples_) on_samples_(std::move(block));
  }
}

}  // namespace cz::audio
