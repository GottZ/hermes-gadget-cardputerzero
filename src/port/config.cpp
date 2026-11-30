#include "config.hpp"

#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <sstream>

#include "hg/json.hpp"

namespace cz {

std::string home_dir() {
  if (const char* h = std::getenv("HOME"); h && *h) return h;
  if (const passwd* pw = getpwuid(getuid())) return pw->pw_dir;
  return "/tmp";
}

std::string default_config_path() {
  if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x) return std::string(x) + "/hermes-gadget-cz/config.json";
  return home_dir() + "/.config/hermes-gadget-cz/config.json";
}

std::string default_state_dir() {
  if (const char* x = std::getenv("XDG_STATE_HOME"); x && *x) return std::string(x) + "/hermes-gadget-cz";
  return home_dir() + "/.local/state/hermes-gadget-cz";
}

bool load_config(const std::string& path, Config& cfg, std::string* error) {
  cfg.config_path = path;
  struct stat st{};
  if (stat(path.c_str(), &st) != 0) return true;  // no file: defaults
  std::ifstream f(path);
  std::stringstream ss;
  ss << f.rdbuf();
  hg::json::Value v;
  std::string err;
  if (!hg::json::parse(ss.str(), v, &err) || !v.is_object()) {
    if (error) *error = path + ": " + (err.empty() ? "not a JSON object" : err);
    return false;
  }
  auto str = [](const hg::json::Value& o, const char* k, std::string& out) {
    if (o[k].is_string()) out = o[k].as_string();
  };
  auto num = [](const hg::json::Value& o, const char* k, int& out) {
    if (o[k].is_number()) out = static_cast<int>(o[k].as_int());
  };
  auto flag = [](const hg::json::Value& o, const char* k, bool& out) {
    if (o[k].is_bool()) out = o[k].as_bool();
  };
  str(v, "server", cfg.server);
  str(v, "token", cfg.token);
  str(v, "name", cfg.name);
  str(v, "state_dir", cfg.state_dir);
  str(v, "network", cfg.network);
  str(v, "log_level", cfg.log_level);
  str(v, "log_file", cfg.log_file);
  str(v, "keyboard", cfg.keyboard);
  str(v, "screenshot_dir", cfg.screenshot_dir);
  str(v, "updates", cfg.updates);
  str(v, "update_dir", cfg.update_dir);
  str(v, "power_off_cmd", cfg.power_off_cmd);
  const auto& d = v["display"];
  str(d, "device", cfg.display_device);
  num(d, "rotation", cfg.rotation);
  num(d, "font_scale", cfg.font_scale);
  str(d, "backlight", cfg.backlight);
  const auto& a = v["audio"];
  str(a, "backend", cfg.audio_backend);
  str(a, "input", cfg.audio_input);
  str(a, "output", cfg.audio_output);
  num(a, "mic_rate", cfg.mic_rate);
  num(a, "speaker_rate", cfg.speaker_rate);
  num(a, "mic_channels", cfg.mic_channels);
  num(a, "mic_channel", cfg.mic_channel);
  str(a, "mic_file", cfg.mic_file);
  str(a, "speaker_file", cfg.speaker_file);
  flag(a, "opus", cfg.opus);
  if (a["mic_gain"].is_number()) cfg.mic_gain = a["mic_gain"].as_number();
  const auto& c = v["camera"];
  flag(c, "enabled", cfg.camera);
  num(c, "rotation", cfg.camera_rotation);
  str(c, "vid", cfg.camera_vid);
  str(c, "mode", cfg.camera_mode);
  str(c, "still", cfg.camera_still);
  flag(v, "power", cfg.power);
  flag(v, "headphones", cfg.headphones);
  flag(v, "ir", cfg.ir);
  if (v["imu"].is_bool()) cfg.imu = v["imu"].as_bool();
  if (v["imu"]["axes"].is_array()) {
    cfg.imu_axes.clear();
    for (const auto& e : v["imu"]["axes"].elements()) cfg.imu_axes.push_back(static_cast<int>(e.as_int()));
  }
  return true;
}

}  // namespace cz
