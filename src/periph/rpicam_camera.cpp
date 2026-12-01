#include "periph/rpicam_camera.hpp"

#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <sstream>

#include "hg/crypto.hpp"

namespace cz::periph {

namespace {

constexpr int kMaxCaptureW = 640, kMaxCaptureH = 480;

void replace_all(std::string& s, const std::string& from, const std::string& to) {
  for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) s.replace(at, from.size(), to);
}

std::string fps_text(double fps) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%g", fps);
  return buf;
}

// A line of `--list-cameras` output naming a camera: "0 : imx219 [3280x2464 10-bit RGGB] (...)".
bool lists_camera(const std::string& text) {
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    std::string_view v = trim(line);
    size_t i = 0;
    while (i < v.size() && v[i] >= '0' && v[i] <= '9') ++i;
    if (i == 0) continue;
    std::string_view rest = trim(v.substr(i));
    if (rest.size() > 1 && rest[0] == ':') return true;
  }
  return false;
}

// Reads from a non-blocking fd into buf[filled, cap). Returns bytes read, 0 at
// EOF, -1 when nothing is there now (EAGAIN), -2 on an error.
ssize_t read_some(int fd, uint8_t* buf, size_t cap) {
  while (true) {
    const ssize_t n = ::read(fd, buf, cap);
    if (n >= 0) return n;
    if (errno == EINTR) continue;
    if (errno == EAGAIN || errno == EWOULDBLOCK) return -1;
    return -2;
  }
}

}  // namespace

RpicamCamera::RpicamCamera(hg::Display& display, RpicamConfig cfg) : display_(display), cfg_(std::move(cfg)) {
  if (cfg_.rotation != 0 && cfg_.rotation != 180) {
    log(hg::LogLevel::Warn, "rotation " + std::to_string(cfg_.rotation) + " unsupported by rpicam; using 0");
    cfg_.rotation = 0;
  }
  cfg_.capture_width = std::clamp(cfg_.capture_width, 2, kMaxCaptureW) & ~1;
  cfg_.capture_height = std::clamp(cfg_.capture_height, 2, kMaxCaptureH) & ~1;
  cfg_.preview_width = std::clamp(cfg_.preview_width, 2, 1920) & ~1;
  cfg_.preview_height = std::clamp(cfg_.preview_height, 2, 1080) & ~1;
  if (!(cfg_.preview_fps > 0)) cfg_.preview_fps = 10;
  cfg_.capture_frames = std::clamp(cfg_.capture_frames, 1, 60);
  executable_ = is_executable(cfg_.program);
  if (!executable_) {
    log(hg::LogLevel::Warn, cfg_.program + " is missing or not executable: no camera");
    probe_state_ = 0;
    return;
  }
  if (cfg_.probe && !cfg_.probe_argv.empty()) {
    const auto argv = expand(cfg_.probe_argv, cfg_.program, 0, 0, 0, 0, 0);
    probe_thread_ = std::thread([this, argv] {
      Subprocess p;
      std::string error;
      if (!p.start(argv, Subprocess::kPipeStdout | Subprocess::kPipeStderr, error, cfg_.env)) {
        log(hg::LogLevel::Warn, "camera probe: " + error);
        probe_state_ = 0;
        return;
      }
      std::string out;
      const uint64_t deadline = mono_ms() + cfg_.probe_timeout_ms;
      bool eof = false;
      while (!eof && !probe_quit_ && mono_ms() < deadline) {
        pollfd fds[2] = {{p.stdout_fd(), POLLIN, 0}, {p.stderr_fd(), POLLIN, 0}};
        ::poll(fds, 2, 100);
        p.drain_stderr();
        uint8_t buf[1024];
        while (true) {
          const ssize_t n = read_some(p.stdout_fd(), buf, sizeof(buf));
          if (n > 0) {
            if (out.size() < 64 * 1024) out.append(reinterpret_cast<char*>(buf), static_cast<size_t>(n));
            continue;
          }
          if (n == 0 || n == -2) eof = true;
          break;
        }
      }
      if (!eof) {
        p.terminate(SIGTERM, 500);
        if (!probe_quit_) log(hg::LogLevel::Warn, "camera probe timed out; assuming a camera");
        probe_state_ = 1;  // unknown: do not hide a camera that may be there
        return;
      }
      if (!p.wait_exit(2000)) p.terminate(SIGTERM, 500);
      const bool present = lists_camera(out);
      probe_state_ = present ? 1 : 0;
      if (present) log(hg::LogLevel::Info, "camera found");
      else log(hg::LogLevel::Warn, "no camera listed by " + cfg_.program + " (" + p.stderr_last_line() + ")");
    });
  }
}

RpicamCamera::~RpicamCamera() {
  probe_quit_ = true;
  if (probe_thread_.joinable()) probe_thread_.join();
  stop();
}

void RpicamCamera::log(hg::LogLevel level, const std::string& msg) const {
  if (cfg_.log) cfg_.log(level, "camera: " + msg);
}

std::vector<std::string> RpicamCamera::expand(const std::vector<std::string>& tmpl, const std::string& prog, int w,
                                              int h, double fps, int rot, int frames) {
  std::vector<std::string> out;
  out.reserve(tmpl.size());
  for (std::string s : tmpl) {
    replace_all(s, "{prog}", prog);
    replace_all(s, "{w}", std::to_string(w));
    replace_all(s, "{h}", std::to_string(h));
    replace_all(s, "{fps}", fps_text(fps));
    replace_all(s, "{rot}", std::to_string(rot));
    replace_all(s, "{frames}", std::to_string(frames));
    out.push_back(std::move(s));
  }
  return out;
}

bool RpicamCamera::available() const { return executable_ && probe_state_.load() != 0; }

void RpicamCamera::wait_probe() {
  if (probe_thread_.joinable()) probe_thread_.join();
}

bool RpicamCamera::start_preview_locked() {
  const auto argv = expand(cfg_.preview_argv, cfg_.program, cfg_.preview_width, cfg_.preview_height,
                           cfg_.preview_fps, cfg_.rotation, 0);
  Subprocess proc;
  std::string error;
  if (!proc.start(argv, Subprocess::kPipeStdout | Subprocess::kPipeStderr, error, cfg_.env)) {
    log(hg::LogLevel::Warn, "live view: " + error);
    backoff_until_ms_ = mono_ms() + cfg_.restart_backoff_ms;
    return false;
  }
  frame_w_ = cfg_.preview_width;
  frame_h_ = cfg_.preview_height;
  frame_stride_ = aligned_stride(frame_w_, cfg_.stride_align);
  const size_t frame_bytes = i420_frame_bytes(frame_w_, frame_h_, frame_stride_);
  preview_pid_ = proc.pid();
  worker_quit_ = false;
  worker_failed_ = false;
  worker_done_ = false;
  last_draw_ms_ = mono_ms();
  worker_ = std::thread([this, p = std::move(proc), frame_bytes]() mutable { preview_loop(std::move(p), frame_bytes); });
  log(hg::LogLevel::Info, "live view started (pid " + std::to_string(preview_pid_.load()) + ")");
  return true;
}

void RpicamCamera::preview_loop(Subprocess proc, size_t frame_bytes) {
  std::vector<uint8_t> back(frame_bytes);
  size_t filled = 0;
  bool got_frame = false, idle = false;
  while (!worker_quit_) {
    pollfd fds[2] = {{proc.stdout_fd(), POLLIN, 0}, {proc.stderr_fd(), POLLIN, 0}};
    ::poll(fds, 2, 100);
    proc.drain_stderr();
    bool eof = false;
    while (true) {
      const ssize_t n = read_some(proc.stdout_fd(), back.data() + filled, frame_bytes - filled);
      if (n > 0) {
        filled += static_cast<size_t>(n);
        if (filled == frame_bytes) {
          {
            std::lock_guard<std::mutex> lock(frame_mu_);
            ready_.swap(back);
            ++ready_seq_;
          }
          if (back.size() != frame_bytes) back.assign(frame_bytes, 0);
          filled = 0;
          got_frame = true;
        }
        continue;
      }
      if (n == 0 || n == -2) eof = true;
      break;
    }
    if (eof) break;
    if (mono_ms() - last_draw_ms_.load() > cfg_.idle_stop_ms) {
      idle = true;
      break;
    }
  }
  const bool asked = worker_quit_.load();
  proc.terminate(cfg_.stop_signal, static_cast<int>(cfg_.stop_grace_ms));
  if (!asked && !idle) {
    log(got_frame ? hg::LogLevel::Info : hg::LogLevel::Warn,
        "live view process ended (" + proc.describe_exit() + ")" +
            (proc.stderr_last_line().empty() ? std::string() : ": " + proc.stderr_last_line()));
    if (!got_frame) worker_failed_ = true;
  } else if (idle) {
    log(hg::LogLevel::Info, "live view stopped: no longer drawn");
  }
  {
    std::lock_guard<std::mutex> lock(frame_mu_);
    std::vector<uint8_t>().swap(ready_);  // give the memory back
  }
  std::vector<uint8_t>().swap(back);
  preview_pid_ = -1;
  worker_done_ = true;
}

void RpicamCamera::stop_preview_locked() {
  worker_quit_ = true;
  if (worker_.joinable()) worker_.join();
  worker_quit_ = false;
  worker_done_ = true;
}

void RpicamCamera::stop() {
  std::lock_guard<std::mutex> lock(op_mu_);
  stop_preview_locked();
}

bool RpicamCamera::draw_preview(uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
  std::lock_guard<std::mutex> lock(op_mu_);
  const uint64_t now = mono_ms();
  last_draw_ms_ = now;
  discard_shot();  // the live view is back: the photo left the screen
  if (!executable_ || probe_state_.load() == 0) return false;
  if (probe_state_.load() < 0 && probe_thread_.joinable()) return false;  // the probe holds the camera briefly
  if (worker_done_.load()) {
    if (worker_.joinable()) worker_.join();
    if (worker_failed_.exchange(false)) backoff_until_ms_ = now + cfg_.restart_backoff_ms;
    if (now < backoff_until_ms_) return false;
    start_preview_locked();
    return false;
  }
  const hg::DisplayInfo info = display_.info();
  BlitTarget target{display_.framebuffer(), info.width, info.height, info.swap_bytes};
  {
    std::lock_guard<std::mutex> flock(frame_mu_);
    if (ready_.empty() || ready_seq_ == drawn_seq_) return false;
    const I420View view{ready_.data(), frame_w_, frame_h_, frame_stride_};
    if (!i420_blit(view, cfg_.range, cfg_.fit, cfg_.mirror, target, x, y, w, h, cfg_.background)) return false;
    drawn_seq_ = ready_seq_;
  }
  display_.flush(y, static_cast<uint16_t>(y + h));
  return true;
}

bool RpicamCamera::capture(Still& out, std::string& error) {
  if (!capture_fresh(out, error)) return false;
  std::lock_guard<std::mutex> lock(shot_mu_);
  shot_ = out;
  shot_on_screen_ = true;
  send_until_ms_ = 0;
  return true;
}

bool RpicamCamera::shot_on_screen() const {
  std::lock_guard<std::mutex> lock(shot_mu_);
  return shot_on_screen_ && !shot_.pixels.empty();
}

bool RpicamCamera::send_shot(uint32_t ttl_ms) {
  std::lock_guard<std::mutex> lock(shot_mu_);
  if (shot_.pixels.empty()) return false;
  send_until_ms_ = mono_ms() + ttl_ms;
  shot_on_screen_ = false;
  return true;
}

bool RpicamCamera::send_pending() const {
  std::lock_guard<std::mutex> lock(shot_mu_);
  return send_until_ms_ != 0 && mono_ms() < send_until_ms_ && !shot_.pixels.empty();
}

void RpicamCamera::discard_shot() {
  std::lock_guard<std::mutex> lock(shot_mu_);
  shot_on_screen_ = false;
  if (send_until_ms_ != 0 && mono_ms() < send_until_ms_) return;  // Hermes may still fetch it
  send_until_ms_ = 0;
  shot_ = {};
}

void RpicamCamera::cancel_send() {
  std::lock_guard<std::mutex> lock(shot_mu_);
  send_until_ms_ = 0;
  shot_on_screen_ = false;
  shot_ = {};
}

bool RpicamCamera::capture_fresh(Still& out, std::string& error) {
  std::lock_guard<std::mutex> lock(op_mu_);
  if (!executable_) {
    error = cfg_.program + " is not available";
    return false;
  }
  wait_probe();
  if (probe_state_.load() == 0) {
    error = "no camera found";
    return false;
  }
  stop_preview_locked();

  const int w = cfg_.capture_width, h = cfg_.capture_height;
  const int stride = cfg_.capture_packed ? w : aligned_stride(w, cfg_.stride_align);
  const size_t frame_bytes = i420_frame_bytes(w, h, stride);
  const auto argv = expand(cfg_.capture_argv, cfg_.program, w, h, 0, cfg_.rotation, cfg_.capture_frames);
  Subprocess proc;
  if (!proc.start(argv, Subprocess::kPipeStdout | Subprocess::kPipeStderr, error, cfg_.env)) return false;

  std::vector<uint8_t> cur(frame_bytes), last;
  size_t filled = 0;
  bool eof = false;
  const uint64_t deadline = mono_ms() + cfg_.capture_timeout_ms;
  while (!eof && mono_ms() < deadline) {
    pollfd fds[2] = {{proc.stdout_fd(), POLLIN, 0}, {proc.stderr_fd(), POLLIN, 0}};
    const uint64_t left = deadline - std::min(deadline, mono_ms());
    ::poll(fds, 2, static_cast<int>(std::min<uint64_t>(left, 100)));
    proc.drain_stderr();
    while (true) {
      const ssize_t n = read_some(proc.stdout_fd(), cur.data() + filled, frame_bytes - filled);
      if (n > 0) {
        filled += static_cast<size_t>(n);
        if (filled == frame_bytes) {
          cur.swap(last);  // `last` holds the newest complete frame
          if (cur.size() != frame_bytes) cur.assign(frame_bytes, 0);
          filled = 0;
        }
        continue;
      }
      if (n == 0 || n == -2) eof = true;
      break;
    }
  }
  if (!eof) {
    proc.terminate(cfg_.stop_signal, static_cast<int>(cfg_.stop_grace_ms));
    if (last.empty()) {
      error = "the camera gave no picture within " + std::to_string(cfg_.capture_timeout_ms / 1000) + " s";
      return false;
    }
  } else if (!proc.wait_exit(2000)) {
    proc.terminate(cfg_.stop_signal, static_cast<int>(cfg_.stop_grace_ms));
  }
  proc.drain_stderr();
  if (last.empty()) {
    error = "the camera gave no picture (" + proc.describe_exit() + ")";
    const std::string why = proc.stderr_last_line();
    if (!why.empty()) error += ": " + why;
    return false;
  }
  std::vector<uint8_t>().swap(cur);
  out.width = static_cast<uint16_t>(w);
  out.height = static_cast<uint16_t>(h);
  out.pixels.assign(static_cast<size_t>(w) * h * 2, 0);
  i420_to_rgb565le(I420View{last.data(), w, h, stride}, cfg_.range, out.pixels.data());
  return true;
}

hg::Action RpicamCamera::make_capture_action() {
  hg::Action a;
  a.name = "camera.capture";
  a.description =
      "Take a still photo (640x480) with the device's camera. The gateway saves it as a PNG and returns its path.";
  a.params.set("type", "object").set("properties", hg::json::Value::object());
  a.handler = [this](const hg::json::Value&, hg::json::Value& result, std::string& error) {
    Still still;
    bool promised = false;
    {
      // The photo the user sent from the camera screen, once (see send_shot()).
      std::lock_guard<std::mutex> lock(shot_mu_);
      if (send_until_ms_ != 0 && mono_ms() < send_until_ms_ && !shot_.pixels.empty()) {
        still = std::move(shot_);
        shot_ = {};
        promised = true;
      }
      if (send_until_ms_ != 0) send_until_ms_ = 0;
    }
    if (!promised && !capture_fresh(still, error)) return false;
    if (still.pixels.size() > static_cast<size_t>(kMaxCaptureW) * kMaxCaptureH * 2u ||
        still.pixels.size() != static_cast<size_t>(still.width) * still.height * 2u) {
      error = "captured image exceeds the action-result limit";
      return false;
    }
    result.set("format", "rgb565le")
        .set("width", static_cast<unsigned>(still.width))
        .set("height", static_cast<unsigned>(still.height))
        .set("image_b64", hg::crypto::base64_encode(still.pixels.data(), still.pixels.size()));
    return true;
  };
  return a;
}

}  // namespace cz::periph
