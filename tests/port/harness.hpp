// A fake HAL around the real port pieces: the app's System, Transport and
// Storage are scripted here, the Display is the port's own PanelDisplay
// (memory only) under its Overlay, so key routing, the composer and the
// screens are the production code.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "display.hpp"
#include "hg/app.hpp"
#include "hg/json.hpp"
#include "keys.hpp"
#include "overlay.hpp"
#include "profile.hpp"

namespace czt {

struct FakeMic : hg::AudioIn {
  bool on = false;
  bool start(uint32_t) override { return on = true; }
  void stop() override { on = false; }
};

struct FakeSys : hg::System, hg::Transport, hg::Storage {
  uint32_t clock = 1000;
  uint32_t now_ms() override { return clock; }
  void random_bytes(uint8_t* out, size_t len) override {
    for (size_t i = 0; i < len; ++i) out[i] = static_cast<uint8_t>(i * 7 + 3);
  }
  std::vector<std::string> logs;
  void log(hg::LogLevel, std::string_view m) override { logs.emplace_back(m); }
  // transport
  int connects = 0;
  std::vector<hg::json::Value> sent;
  void connect(const std::string&, const std::string&) override { ++connects; }
  bool send_text(std::string_view text) override {
    hg::json::Value v;
    if (hg::json::parse(text, v)) sent.push_back(v);
    return true;
  }
  bool send_binary(const uint8_t*, size_t) override { return true; }
  void close() override {}
  // storage
  std::map<std::string, std::string> kv;
  std::optional<std::string> get(std::string_view k) override {
    auto it = kv.find(std::string(k));
    if (it == kv.end()) return std::nullopt;
    return it->second;
  }
  bool set(std::string_view k, std::string_view v) override {
    kv[std::string(k)] = std::string(v);
    return true;
  }
  void erase(std::string_view k) override { kv.erase(std::string(k)); }

  // The last sent message of `type`, or null.
  const hg::json::Value* last(const std::string& type) const {
    for (auto it = sent.rbegin(); it != sent.rend(); ++it)
      if ((*it)["type"].as_string() == type) return &*it;
    return nullptr;
  }
  size_t count(const std::string& type) const {
    size_t n = 0;
    for (const auto& m : sent) n += m["type"].as_string() == type;
    return n;
  }
};

// The app on the CardputerZero's own profile (src/port/profile.hpp), online and paired.
struct Rig {
  FakeSys sys;
  FakeMic mic;
  cz::PanelDisplay panel{cz::DisplayConfig{320, 170, "", 0, 1, 0}};
  cz::Overlay overlay{panel};
  hg::Hal hal;
  std::unique_ptr<hg::App> app;
  std::unique_ptr<cz::KeyRouter> keys;
  std::vector<std::string> toasts;
  int screenshots = 0;
  bool mic_present = true;  // KeyHooks::has_mic
  int menu_backs = 0;       // KeyHooks::menu_back: ESC went back to the app menu

  uint8_t backlight = 100;
  // speaker: the core's AudioOut (none by default); volume: KeyHooks::volume (the system volume).
  explicit Rig(hg::AudioOut* speaker = nullptr, std::function<std::string(int)> volume = {}) {
    panel.open();
    panel.set_backlight_hook([this](uint8_t p) { backlight = p; });  // a dimmable panel, as on the device
    hal.system = &sys;
    hal.transport = &sys;
    hal.storage = &sys;
    hal.display = &overlay;
    hal.mic = &mic;
    hal.speaker = speaker;
    hg::DeviceProfile p = cz::device_profile();
    p.board = "cardputer-zero";
    p.firmware = "0.1.0-test";
    p.default_server_url = "ws://127.0.0.1:1/gadget";
    app = std::make_unique<hg::App>(hal, p);
    cz::KeyHooks hooks;
    hooks.now = [this] { return sys.clock; };
    hooks.toast = [this](const std::string& t) { toasts.push_back(t); };
    hooks.screenshot = [this] { ++screenshots; };
    hooks.help_text = [] { return std::string("Keys\nTAB\ttalk"); };
    hooks.has_mic = [this] { return mic_present; };
    hooks.menu_back = [this] { ++menu_backs; };
    hooks.volume = std::move(volume);
    keys = std::make_unique<cz::KeyRouter>(*app, overlay, hooks);
    app->begin();
  }

  void advance(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 10) {
      sys.clock += 10;
      keys->tick();
      overlay.tick(sys.clock);
      app->tick();
    }
  }

  void server(const std::string& json) { app->on_transport_text(json); }

  // `welcome_extra`: more fields of the welcome, such as the profiles Hermes offers.
  void online(const std::string& welcome_extra = "") {
    app->on_network(true, "test");
    advance(3000);
    app->on_transport_open();
    server(R"({"type":"challenge","nonce":"AAAAAAAAAAAAAAAAAAAAAA==","enrolled":false})");
    server(R"({"type":"welcome","session":"s1","paired":true,"heartbeat_s":20,"proto":1)" + welcome_extra + "}");
    advance(100);
  }

  void key(uint16_t code, int value) { keys->on_event(cz::InputEvent{0x01, code, value}); }
  void tap(uint16_t code, uint32_t hold_ms = 30) {
    key(code, 1);
    advance(hold_ms);
    key(code, 0);
    advance(20);
  }
  void type(const std::string& s);
};

}  // namespace czt
