// The app's configuration: ~/.config/hermes-gadget-cz/config.json (the place
// the CardputerZero developer guide names for app configuration), then the
// command line. Every field is optional. The Hermes address and token set here
// are only defaults: once set on the device (settings menu, console `set
// server`), the device's own value wins, as on every Hermes Gadget.
#pragma once

#include <string>
#include <vector>

namespace cz {

struct Config {
  std::string config_path;
  std::string server;            // ws://HOST:8765/gadget
  std::string token;
  std::string name = "CardputerZero";
  std::string state_dir;         // default $XDG_STATE_HOME/hermes-gadget-cz
  std::string network = "auto";  // auto: watch the default route; always: assume up (tests)
  std::string log_level = "info";
  std::string log_file;          // the `sd_log` setting mirrors the log here (default <state>/hermes-gadget.log)

  // display
  std::string display_device = "auto";  // "" = headless
  int rotation = 0;
  int font_scale = 1;
  std::string backlight = "auto";  // sysfs backlight directory, "" = none

  // input
  std::string keyboard = "auto";  // evdev node, "none"
  std::string screenshot_dir;     // default ~/Pictures/Screenshots

  // audio
  std::string audio_backend = "pulse";  // pulse | alsa | file | none
  std::string audio_input, audio_output;  // device / source / sink names ("" = default)
  int mic_rate = 16000, speaker_rate = 24000;
  int mic_channels = 1, mic_channel = -1;
  double mic_gain = 1.0;  // a fixed factor on the microphone before the automatic gain
  bool agc = true;        // automatic microphone gain (src/audio/agc.hpp); the system's capture level stays as it is
  std::string media_role;  // PulseAudio media.role of the app's streams (none by default)
  std::string mic_file, speaker_file;  // the file backend
  bool opus = true;

  // peripherals
  bool power = true, imu = true, headphones = true, ir = true;
  bool camera = true;
  int camera_rotation = 180;
  // The IMX219 sensor mode: the 2x2-binned full field (rpicam otherwise picks the
  // 640x480 mode, a 1280x960 crop of the centre, for 320x240 and 640x480 output).
  std::string camera_mode = "1640:1232:10:P";
  std::string camera_vid = "rpicam-vid", camera_still = "rpicam-still";
  std::vector<int> imu_axes;  // x_from, x_sign, y_from, y_sign, z_from, z_sign
  std::string power_off_cmd = "systemctl poweroff";

  // updates over the Hermes connection: "off" (the store updates the app) or "hermes"
  std::string updates = "off";
  std::string update_dir;
};

// Reads the JSON file into `cfg` (fields it names); false with `error` on a
// file that exists but is not a JSON object.
bool load_config(const std::string& path, Config& cfg, std::string* error);
std::string default_config_path();
// Writes server, name and token into the JSON file at `path` (other keys kept;
// an empty token is removed), 0600 in a 0700 directory, atomically.
bool save_connection(const std::string& path, const std::string& server, const std::string& name,
                     const std::string& token, std::string* error);
std::string default_state_dir();
std::string home_dir();

}  // namespace cz
