// The one thread hg::App runs on. Every driver thread (WebSocket, audio,
// keyboard, sensors) hands its events to post(); run_once() executes them on
// the app thread, so the core never sees two threads (docs/architecture.md of
// the SDK, "Threading model").
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>

namespace cz {

class MainLoop {
 public:
  using Task = std::function<void()>;

  // Thread-safe. Returns false (and drops the task) when the queue holds
  // kMaxQueued tasks already: a stalled app thread must not grow memory
  // without bound on a 512 MB device.
  bool post(Task task) {
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (queue_.size() >= kMaxQueued) {
        ++dropped_;
        return false;
      }
      queue_.push_back(std::move(task));
    }
    cv_.notify_one();
    return true;
  }

  // Runs everything queued; waits up to timeout_ms when nothing is.
  // Returns the number of tasks run.
  size_t run_once(int timeout_ms) {
    std::deque<Task> batch;
    {
      std::unique_lock<std::mutex> lock(mu_);
      if (queue_.empty() && timeout_ms > 0 && !quit_)
        cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return !queue_.empty() || quit_; });
      batch.swap(queue_);
    }
    for (auto& t : batch) t();
    return batch.size();
  }

  void quit() {
    {
      std::lock_guard<std::mutex> lock(mu_);
      quit_ = true;
    }
    cv_.notify_all();
  }
  bool quitting() const {
    std::lock_guard<std::mutex> lock(mu_);
    return quit_;
  }
  size_t dropped() const {
    std::lock_guard<std::mutex> lock(mu_);
    return dropped_;
  }

  static constexpr size_t kMaxQueued = 4096;

 private:
  mutable std::mutex mu_;
  std::condition_variable cv_;
  std::deque<Task> queue_;
  bool quit_ = false;
  size_t dropped_ = 0;
};

}  // namespace cz
