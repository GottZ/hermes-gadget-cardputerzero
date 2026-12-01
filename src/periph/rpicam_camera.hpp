// hg::Camera on the CardputerZero's IMX219 through rpicam-apps (Debian package
// rpicam-apps-lite 1.15), without linking libcamera: the camera programs run as
// child processes (no shell) and their raw YUV420 output is read from a pipe.
//
// Live view: `rpicam-vid -n --codec yuv420 --width W --height H --framerate F
// -t 0 --rotation 180 --flush -o -` writes I420 frames back to back. A reader
// thread keeps only the newest complete frame; draw_preview() (app thread)
// scales it into the panel window in the panel's byte order and flushes those
// rows. The process starts on the first draw_preview() and stops when
// draw_preview() has not been called for idle_stop_ms (the core has no "camera
// closed" call; while the camera screen is up it calls at least every 100 ms),
// on capture(), on stop() and in the destructor. Nothing large is held while
// the camera is not in use.
//
// Still: capture() stops the live view, runs `rpicam-vid ... --width 640
// --height 480 --frames N -t 0 -o -` and keeps the last of the N frames (the
// first ones may still carry the start-up exposure), and converts it to tightly
// packed little-endian RGB565. It does not restart the live view: the next
// draw_preview() does.
//
// Option names were checked against the rpicam-apps v1.15.0 source
// (core/options.cpp, core/video_options.hpp); the argv templates stay
// configurable. Tokens: {prog} {w} {h} {fps} {rot} {frames}.
#pragma once

#include <sys/types.h>

#include <atomic>
#include <csignal>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "hg/app.hpp"
#include "hg/camera.hpp"
#include "hg/hal.hpp"
#include "periph/common.hpp"
#include "periph/subprocess.hpp"
#include "periph/yuv.hpp"

namespace cz::periph {

struct RpicamConfig {
  std::string program = "/usr/bin/rpicam-vid";
  std::vector<std::string> preview_argv = {"{prog}", "-n", "--codec", "yuv420", "--width", "{w}", "--height", "{h}",
                                           "--framerate", "{fps}", "-t", "0", "--rotation", "{rot}", "--flush",
                                           "-o", "-"};
  std::vector<std::string> capture_argv = {"{prog}", "-n", "--codec", "yuv420", "--width", "{w}", "--height", "{h}",
                                           "--frames", "{frames}", "-t", "0", "--rotation", "{rot}", "-o", "-"};
  std::vector<std::string> probe_argv = {"{prog}", "--list-cameras"};
  // Laid over the inherited environment of every camera process.
  std::vector<std::string> env = {"LIBCAMERA_LOG_LEVELS=*:WARN"};
  int rotation = 180;  // 0 or 180 (rpicam: "Request an image rotation, 0 or 180")
  int preview_width = 320, preview_height = 240;
  double preview_fps = 10;  // the core draws the live view at most every 100 ms
  int capture_width = 640, capture_height = 480;  // at most 640x480 (action-result size)
  int capture_frames = 6;
  // rpicam-vid's raw frames keep the ISP's row stride (rpicam-apps NullEncoder
  // writes the whole buffer). Rows are taken as aligned to this many bytes; the
  // default sizes are multiples of 64, where it changes nothing. 0: packed.
  int stride_align = 64;
  // The capture command writes packed rows (rpicam-still --encoding yuv420 does).
  bool capture_packed = false;
  YuvRange range = YuvRange::Full;  // rpicam configures sYCC (full-range BT.601)
  FitMode fit = FitMode::Fit;
  bool mirror = false;
  uint16_t background = 0x0000;
  uint32_t idle_stop_ms = 1500;
  uint32_t capture_timeout_ms = 10000;  // the server gives an action about 18 s
  int stop_signal = SIGTERM;
  uint32_t stop_grace_ms = 1000;
  // After a live-view process ended without a frame, wait this long before the next try.
  uint32_t restart_backoff_ms = 3000;
  // Run probe_argv once in the background and report the camera unavailable
  // when it lists none (a missing ribbon cable otherwise shows an empty view).
  bool probe = true;
  uint32_t probe_timeout_ms = 10000;
  LogFn log;
};

class RpicamCamera final : public hg::Camera {
 public:
  RpicamCamera(hg::Display& display, RpicamConfig cfg = {});
  ~RpicamCamera() override;
  RpicamCamera(const RpicamCamera&) = delete;
  RpicamCamera& operator=(const RpicamCamera&) = delete;

  // The program is there and executable, and the probe (once it has finished)
  // listed a camera.
  bool available() const override;
  bool draw_preview(uint16_t x, uint16_t y, uint16_t w, uint16_t h) override;
  bool capture(Still& out, std::string& error) override;  // the camera screen's photo; kept, see send_shot()

  // Ends the live view (and waits for its process to be reaped).
  void stop();
  bool preview_running() const { return !worker_done_.load(); }
  // The live-view process, or -1 (diagnostics and tests).
  pid_t preview_pid() const { return preview_pid_.load(); }
  // -1: probe still running or not run; 0: no camera listed; 1: camera listed.
  int probe_result() const { return probe_state_.load(); }
  // Waits for the probe to finish (at most probe_timeout_ms).
  void wait_probe();

  // The action of docs/protocol.md "Optional camera.capture action".
  hg::Action make_capture_action();

  // Sending the photo of the camera screen. The core's camera screen only shows its photo;
  // the protocol gives a device no message to send one, only the camera.capture action Hermes
  // calls. So the photo capture() took for the screen is kept until the live view returns, and
  // send_shot() promises it to the next camera.capture within ttl_ms: the port then asks Hermes
  // in a message to fetch the photo, and the action answers with this one instead of a new one.
  bool shot_on_screen() const;         // a photo of capture() is held and no live view came since
  bool send_shot(uint32_t ttl_ms);     // false: no photo held
  bool send_pending() const;           // promised and not yet fetched or expired
  void discard_shot();                 // the camera screen closed: drop a photo nothing waits for
  void cancel_send();                  // the user dropped the photo they were about to send

  // Template expansion (exposed for tests).
  static std::vector<std::string> expand(const std::vector<std::string>& tmpl, const std::string& prog, int w, int h,
                                         double fps, int rot, int frames);
  static int aligned_stride(int width, int align) { return align > 0 ? (width + align - 1) / align * align : width; }

 private:
  void log(hg::LogLevel level, const std::string& msg) const;
  bool capture_fresh(Still& out, std::string& error);
  bool start_preview_locked();
  void stop_preview_locked();
  void preview_loop(Subprocess proc, size_t frame_bytes);

  hg::Display& display_;
  RpicamConfig cfg_;
  bool executable_ = false;

  std::mutex op_mu_;  // the public operations
  std::thread worker_;
  std::atomic<bool> worker_quit_{false};
  std::atomic<bool> worker_done_{true};
  std::atomic<bool> worker_failed_{false};
  std::atomic<uint64_t> last_draw_ms_{0};
  std::atomic<pid_t> preview_pid_{-1};
  uint64_t backoff_until_ms_ = 0;

  mutable std::mutex shot_mu_;
  Still shot_;                   // the camera screen's photo; empty while there is none
  bool shot_on_screen_ = false;
  uint64_t send_until_ms_ = 0;   // 0: not promised

  std::mutex frame_mu_;
  std::vector<uint8_t> ready_;  // the newest complete frame
  uint64_t ready_seq_ = 0;
  uint64_t drawn_seq_ = 0;
  int frame_w_ = 0, frame_h_ = 0, frame_stride_ = 0;

  std::thread probe_thread_;
  std::atomic<int> probe_state_{-1};
  std::atomic<bool> probe_quit_{false};
};

}  // namespace cz::periph
