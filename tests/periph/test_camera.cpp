#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <filesystem>
#include <mutex>
#include <vector>

#include "check.hpp"
#include "fake_fs.hpp"
#include "hg/crypto.hpp"
#include "periph/rpicam_camera.hpp"

using cz::periph::RpicamCamera;
using cz::periph::RpicamConfig;

namespace {

constexpr uint16_t kRed = 0xF800, kBlue = 0x001F, kGreen = 0x07E0, kSentinel = 0x1234;

// The panel: 320x170 RGB565 in memory, flushes recorded.
class FakeDisplay final : public hg::Display {
 public:
  explicit FakeDisplay(bool swap = false) : fb_(320 * 170, kSentinel), swap_(swap) {}
  hg::DisplayInfo info() const override {
    hg::DisplayInfo i;
    i.width = 320;
    i.height = 170;
    i.swap_bytes = swap_;
    return i;
  }
  uint16_t* framebuffer() override { return fb_.data(); }
  void flush(uint16_t y0, uint16_t y1) override {
    std::lock_guard<std::mutex> lock(mu_);
    flushes_.push_back({y0, y1});
  }
  uint16_t at(int x, int y) const { return fb_[static_cast<size_t>(y) * 320 + x]; }
  std::vector<std::pair<uint16_t, uint16_t>> flushes() {
    std::lock_guard<std::mutex> lock(mu_);
    return flushes_;
  }

 private:
  std::vector<uint16_t> fb_;
  bool swap_;
  std::mutex mu_;
  std::vector<std::pair<uint16_t, uint16_t>> flushes_;
};

std::string fake_program() {
  const std::string p = CZ_PERIPH_FAKE_RPICAM;
  std::error_code ec;
  std::filesystem::permissions(p,
                               std::filesystem::perms::owner_exec | std::filesystem::perms::owner_read |
                                   std::filesystem::perms::owner_write,
                               std::filesystem::perm_options::replace, ec);
  return p;
}

RpicamConfig fake_cfg(const std::string& dir, const std::string& mode) {
  RpicamConfig c;
  c.program = fake_program();
  c.env = {"FAKE_RPICAM_MODE=" + mode, "FAKE_RPICAM_ARGV_LOG=" + dir + "/argv.log"};
  c.preview_fps = 30;
  return c;
}

// Gone and reaped: no such process, or at least not our child any more.
bool reaped(pid_t pid) {
  if (pid <= 0) return false;
  int st = 0;
  const pid_t r = ::waitpid(pid, &st, WNOHANG);
  return r < 0 && errno == ECHILD;
}

bool draw_until_frame(RpicamCamera& cam, uint16_t x, uint16_t y, uint16_t w, uint16_t h, int timeout_ms) {
  return fakefs::wait_for([&] { return cam.draw_preview(x, y, w, h); }, timeout_ms);
}

}  // namespace

TEST("camera: argv templates expand to rpicam-vid's options") {
  RpicamConfig c;
  const auto v = RpicamCamera::expand(c.preview_argv, c.program, 320, 240, 10, 180, 0);
  const std::vector<std::string> want = {"/usr/bin/rpicam-vid", "-n", "--codec", "yuv420", "--width", "320",
                                         "--height", "240", "--framerate", "10", "-t", "0", "--rotation", "180",
                                         "--flush", "-o", "-"};
  CHECK(v == want);
  const auto s = RpicamCamera::expand(c.capture_argv, c.program, 640, 480, 0, 180, 6);
  const std::vector<std::string> want_s = {"/usr/bin/rpicam-vid", "-n", "--codec", "yuv420", "--width", "640",
                                           "--height", "480", "--frames", "6", "-t", "0", "--rotation", "180",
                                           "-o", "-"};
  CHECK(s == want_s);
  CHECK_EQ(RpicamCamera::expand({"--framerate={fps}"}, "x", 0, 0, 7.5, 0, 0)[0], std::string("--framerate=7.5"));
  CHECK_EQ(RpicamCamera::aligned_stride(320, 64), 320);
  CHECK_EQ(RpicamCamera::aligned_stride(200, 64), 256);
  CHECK_EQ(RpicamCamera::aligned_stride(200, 0), 200);
}

TEST("camera: unavailable without the program") {
  FakeDisplay d;
  RpicamConfig c;
  c.program = fakefs::fresh_root("cam_missing") + "/rpicam-vid";
  RpicamCamera cam(d, c);
  CHECK(!cam.available());
  CHECK(!cam.draw_preview(0, 20, 320, 130));
  hg::Camera::Still s;
  std::string e;
  CHECK(!cam.capture(s, e));
  CHECK(!e.empty());
}

TEST("camera: the --list-cameras probe decides availability") {
  const std::string dir = fakefs::fresh_root("cam_probe");
  FakeDisplay d;
  RpicamCamera yes(d, fake_cfg(dir, "normal"));
  yes.wait_probe();
  CHECK_EQ(yes.probe_result(), 1);
  CHECK(yes.available());
  RpicamCamera no(d, fake_cfg(dir, "nocamera"));
  no.wait_probe();
  CHECK_EQ(no.probe_result(), 0);
  CHECK(!no.available());
  CHECK(!no.draw_preview(0, 20, 320, 130));
  hg::Camera::Still s;
  std::string e;
  CHECK(!no.capture(s, e));
  CHECK(e.find("no camera") != std::string::npos);
}

TEST("camera: live view lands scaled in the panel window") {
  const std::string dir = fakefs::fresh_root("cam_preview");
  FakeDisplay d;
  RpicamCamera cam(d, fake_cfg(dir, "normal"));
  cam.wait_probe();
  CHECK(!cam.draw_preview(0, 20, 320, 130));  // starts the process; no frame yet
  CHECK(cam.preview_running());
  CHECK(draw_until_frame(cam, 0, 20, 320, 130, 5000));
  // 320x240 (4:3) fitted into 320x130: 173x130 centred at x = 73.
  CHECK_EQ(d.at(80, 80), kRed);
  CHECK_EQ(d.at(150, 21), kRed);
  CHECK_EQ(d.at(170, 80), kBlue);
  CHECK_EQ(d.at(240, 149), kBlue);
  CHECK_EQ(d.at(10, 80), static_cast<uint16_t>(0));   // left bar
  CHECK_EQ(d.at(300, 80), static_cast<uint16_t>(0));  // right bar
  CHECK_EQ(d.at(10, 19), kSentinel);                  // above the window: untouched
  CHECK_EQ(d.at(10, 150), kSentinel);                 // below
  const auto fl = d.flushes();
  CHECK(!fl.empty() && fl.back().first == 20 && fl.back().second == 150);
  const std::string argv = fakefs::get(dir, "argv.log");
  CHECK(argv.find("\"--codec\", \"yuv420\"") != std::string::npos);
  CHECK(argv.find("\"--rotation\", \"180\"") != std::string::npos);
  CHECK(argv.find("\"--flush\"") != std::string::npos);
  const pid_t pid = cam.preview_pid();
  cam.stop();
  CHECK(!cam.preview_running());
  CHECK(reaped(pid));
}

TEST("camera: live view on a byte-swapping panel with padded rows stops when no longer drawn") {
  const std::string dir = fakefs::fresh_root("cam_idle");
  FakeDisplay d(true);
  RpicamConfig c = fake_cfg(dir, "normal");
  c.preview_width = 200;  // rows padded to 256 bytes by the fake, as by the ISP
  c.preview_height = 150;
  c.fit = cz::periph::FitMode::Stretch;
  c.idle_stop_ms = 300;
  RpicamCamera cam(d, c);
  cam.wait_probe();
  CHECK(draw_until_frame(cam, 0, 20, 320, 130, 5000));
  CHECK_EQ(d.at(10, 30), static_cast<uint16_t>(0x00F8));  // red, byte-swapped
  CHECK_EQ(d.at(310, 140), static_cast<uint16_t>(0x1F00));
  const pid_t pid = cam.preview_pid();
  CHECK(pid > 0);
  CHECK(fakefs::wait_for([&] { return !cam.preview_running(); }, 3000));
  CHECK(reaped(pid));
  // Drawing again starts a new process.
  CHECK(!cam.draw_preview(0, 20, 320, 130));
  CHECK(cam.preview_running());
  CHECK(cam.preview_pid() != pid);
}

TEST("camera: capture stops the live view and returns 640x480 RGB565 LE of the last frame") {
  const std::string dir = fakefs::fresh_root("cam_capture");
  FakeDisplay d;
  RpicamCamera cam(d, fake_cfg(dir, "normal"));
  cam.wait_probe();
  CHECK(draw_until_frame(cam, 0, 20, 320, 130, 5000));
  const pid_t live = cam.preview_pid();
  hg::Camera::Still s;
  std::string e;
  CHECK(cam.capture(s, e));
  CHECK(e.empty());
  CHECK(!cam.preview_running());  // not restarted by itself
  CHECK(reaped(live));
  CHECK_EQ(s.width, static_cast<uint16_t>(640));
  CHECK_EQ(s.height, static_cast<uint16_t>(480));
  CHECK_EQ(s.pixels.size(), static_cast<size_t>(640 * 480 * 2));
  auto px = [&](int x, int y) {
    const size_t i = (static_cast<size_t>(y) * 640 + x) * 2;
    return static_cast<uint16_t>(s.pixels[i] | s.pixels[i + 1] << 8);
  };
  CHECK_EQ(px(0, 0), kGreen);  // the last of the frames, not the grey ones before it
  CHECK_EQ(px(639, 239), kGreen);
  CHECK_EQ(px(0, 240), kRed);
  CHECK_EQ(px(639, 479), kRed);
  const std::string argv = fakefs::get(dir, "argv.log");
  CHECK(argv.find("\"--frames\", \"6\"") != std::string::npos);
  CHECK(argv.find("\"--width\", \"640\"") != std::string::npos);
}

TEST("camera: the camera screen's photo is kept and answers the next camera.capture once it is sent") {
  const std::string dir = fakefs::fresh_root("cam_send");
  FakeDisplay d;
  RpicamCamera cam(d, fake_cfg(dir, "normal"));
  cam.wait_probe();
  CHECK(!cam.shot_on_screen());
  CHECK(!cam.send_shot(60000));  // nothing taken yet
  hg::Camera::Still s;
  std::string e;
  CHECK(cam.capture(s, e));
  CHECK(cam.shot_on_screen());
  CHECK(!cam.send_pending());
  // The live view coming back (a retake) drops the photo.
  cam.draw_preview(0, 20, 320, 130);
  CHECK(!cam.shot_on_screen());
  CHECK(!cam.send_shot(60000));
  cam.stop();

  CHECK(cam.capture(s, e));
  fakefs::put(dir, "argv.log", "");
  CHECK(cam.send_shot(60000));
  CHECK(cam.send_pending());
  CHECK(!cam.shot_on_screen());
  cam.discard_shot();  // the screen closing does not take a promised photo away
  CHECK(cam.send_pending());
  hg::Action a = cam.make_capture_action();
  hg::json::Value r1 = hg::json::Value::object(), r2 = hg::json::Value::object();
  CHECK(a.handler(hg::json::Value::object(), r1, e));
  CHECK_EQ(fakefs::get(dir, "argv.log"), std::string());  // the kept photo: the camera did not run
  CHECK_EQ(r1["width"].as_int(), static_cast<int64_t>(640));
  CHECK(!cam.send_pending());
  // Once only: the next call takes a new picture.
  CHECK(a.handler(hg::json::Value::object(), r2, e));
  CHECK(fakefs::get(dir, "argv.log").find("--frames") != std::string::npos);
  CHECK_EQ(r1["image_b64"].as_string(), r2["image_b64"].as_string());  // the fake camera shows the same scene

  // A promise that ran out is not kept.
  CHECK(cam.capture(s, e));
  CHECK(cam.send_shot(0));
  CHECK(!cam.send_pending());
  cam.discard_shot();
  CHECK(!cam.send_shot(60000));
}

TEST("camera: a failing capture reports the program's error") {
  const std::string dir = fakefs::fresh_root("cam_fail");
  FakeDisplay d;
  RpicamConfig c = fake_cfg(dir, "noframes");
  c.probe = false;
  RpicamCamera cam(d, c);
  hg::Camera::Still s;
  std::string e;
  CHECK(!cam.capture(s, e));
  CHECK(e.find("failed to acquire camera") != std::string::npos);
  CHECK(e.find("exit 255") != std::string::npos);
  CHECK(s.pixels.empty());
}

TEST("camera: a live view that fails is not restarted at once") {
  const std::string dir = fakefs::fresh_root("cam_backoff");
  FakeDisplay d;
  RpicamConfig c = fake_cfg(dir, "noframes");
  c.probe = false;
  c.restart_backoff_ms = 60000;
  RpicamCamera cam(d, c);
  CHECK(!cam.draw_preview(0, 20, 320, 130));
  CHECK(fakefs::wait_for([&] { return !cam.preview_running(); }, 3000));
  for (int i = 0; i < 20; ++i) {
    CHECK(!cam.draw_preview(0, 20, 320, 130));
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  const std::string log = fakefs::get(dir, "argv.log");
  CHECK_EQ(std::count(log.begin(), log.end(), '\n'), 1);
}

TEST("camera: stop escalates to SIGKILL and leaves no zombie") {
  const std::string dir = fakefs::fresh_root("cam_hang");
  FakeDisplay d;
  RpicamConfig c = fake_cfg(dir, "hang");
  c.probe = false;
  c.stop_grace_ms = 200;
  RpicamCamera cam(d, c);
  CHECK(!cam.draw_preview(0, 20, 320, 130));
  const pid_t pid = cam.preview_pid();
  CHECK(pid > 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(300));  // let it install its SIGTERM handler
  const auto t0 = std::chrono::steady_clock::now();
  cam.stop();
  const auto took = std::chrono::steady_clock::now() - t0;
  CHECK(took < std::chrono::milliseconds(1500));
  CHECK(reaped(pid));

  // The destructor cleans up as well.
  pid_t pid2 = -1;
  {
    RpicamCamera scoped(d, c);
    scoped.draw_preview(0, 20, 320, 130);
    pid2 = scoped.preview_pid();
  }
  CHECK(reaped(pid2));
}

TEST("camera: camera.capture answers per the protocol") {
  const std::string dir = fakefs::fresh_root("cam_action");
  FakeDisplay d;
  RpicamConfig c = fake_cfg(dir, "normal");
  c.probe = false;
  RpicamCamera cam(d, c);
  hg::Action a = cam.make_capture_action();
  CHECK_EQ(a.name, std::string("camera.capture"));
  CHECK(a.params["properties"].is_object());
  hg::json::Value result;
  std::string e;
  CHECK(a.handler(hg::json::Value::object(), result, e));
  CHECK_EQ(result["format"].as_string(), std::string("rgb565le"));
  CHECK_EQ(result["width"].as_int(), 640);
  CHECK_EQ(result["height"].as_int(), 480);
  const std::string& b64 = result["image_b64"].as_string();
  CHECK_EQ(b64.size(), static_cast<size_t>(819200));
  std::vector<uint8_t> raw;
  CHECK(hg::crypto::base64_decode(b64, raw));
  CHECK_EQ(raw.size(), static_cast<size_t>(614400));
  CHECK(result.dump().size() < 1024u * 1024u);

  RpicamConfig failing = fake_cfg(dir, "noframes");
  failing.probe = false;
  RpicamCamera bad(d, failing);
  hg::json::Value r2;
  std::string e2;
  CHECK(!bad.make_capture_action().handler(hg::json::Value::object(), r2, e2));
  CHECK(!e2.empty());
}
