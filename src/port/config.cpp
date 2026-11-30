#include "config.hpp"

#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <sstream>

#include "file_storage.hpp"
#include "hg/json.hpp"

#include <fcntl.h>
#include <cerrno>
#include <cstring>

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
  flag(a, "agc", cfg.agc);
  str(a, "media_role", cfg.media_role);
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

namespace cz {

bool save_connection(const std::string& path, const std::string& server, const std::string& name,
                     const std::string& token, std::string* error) {
  hg::json::Value doc = hg::json::Value::object();
  {
    std::ifstream f(path);
    if (f) {
      std::stringstream ss;
      ss << f.rdbuf();
      hg::json::Value old;
      if (hg::json::parse(ss.str(), old) && old.is_object())
        for (const auto& m : old.members())
          if (m.first != "server" && m.first != "name" && m.first != "token") doc.set(m.first, m.second);
    }
  }
  doc.set("server", server).set("name", name);
  if (!token.empty()) doc.set("token", token);
  const size_t slash = path.rfind('/');
  if (slash != std::string::npos && !make_private_dir(path.substr(0, slash))) {
    if (error) *error = "cannot create " + path.substr(0, slash);
    return false;
  }
  const std::string text = doc.dump() + "\n", tmp = path + ".tmp";
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) {
    if (error) *error = tmp + ": " + std::strerror(errno);
    return false;
  }
  bool ok = ::write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size());
  ok = ::fsync(fd) == 0 && ok;
  ok = ::close(fd) == 0 && ok;
  if (!ok || ::rename(tmp.c_str(), path.c_str()) != 0) {
    ::unlink(tmp.c_str());
    if (error) *error = "cannot write " + path;
    return false;
  }
  return true;
}

}  // namespace cz
