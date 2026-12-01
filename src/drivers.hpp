// The CardputerZero drivers the app is wired to (audio, power, backlight,
// motion, headphone jack, camera, IR, system sensors), created from the
// configuration and torn down in one place. Each driver is optional: a part
// that is missing or refuses to start leaves its HAL slot empty and the core
// leaves the feature out of its hello, as the SDK's contract asks.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "hg/app.hpp"
#include "net/ws_transport.hpp"
#include "port/config.hpp"
#include "port/display.hpp"
#include "port/linux_system.hpp"
#include "port/main_loop.hpp"

namespace czd {

class Drivers {
 public:
  Drivers(const cz::Config& cfg, cz::MainLoop& loop, cz::LinuxSystem& sys, cz::PanelDisplay& panel,
          std::function<hg::App*()> app);
  ~Drivers();

  hg::AudioIn* mic();
  hg::AudioOut* speaker();
  hg::AudioDecoder* decoder();
  hg::Power* power();
  hg::Camera* camera();
  // The camera screen's photo: whether one is up, and promising it to the camera.capture Hermes
  // calls next (RpicamCamera::send_shot). Both false without a camera.
  bool camera_shot_on_screen() const;
  bool camera_send_shot(uint32_t ttl_ms);
  void camera_cancel_send();
  std::function<void(uint8_t)> backlight_hook();
  bool has_motion() const;
  // Device actions to register before App::begin (camera.capture, ir.send, ir.learn).
  std::vector<hg::Action> actions();

  void start(hg::App& app);         // threads that feed the app (motion, headphone jack)
  void tick(hg::App& app);          // camera life cycle, system volume changes
  // Fn+S/D/A on the system volume (+1, -1, 0): the notice to show. Empty without a sound server.
  std::function<std::string(int)> volume_key();
  void poll_sensors(hg::App& app);  // every 15 s: battery, temperatures, Wi-Fi
  void diag(hg::json::Value& port);
  void stop();

 private:
  struct Impl;
  std::unique_ptr<Impl> d_;
};

}  // namespace czd
