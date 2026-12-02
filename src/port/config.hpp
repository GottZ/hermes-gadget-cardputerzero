// The app's configuration: ~/.config/hermes-gadget/config.json (the place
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
  std::string state_dir;         // default $XDG_STATE_HOME/hermes-gadget
  std::string network = "auto";  // auto: watch the default route; always: assume up (tests)
  std::string log_level = "info";
  std::string log_file;          // the `sd_log` setting mirrors the log here (default <state>/hermes-gadget.log)

  // display
  std::string display_device = "auto";  // "" = headless
  int rotation = 0;
  int font_scale = 1;
  std::string font = "auto";  // auto: 13 px lines and the 12x12 font only for Chinese and Japanese; wide: always (font_choice.hpp)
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
  // Sending the camera screen's photo. The message to Hermes is camera_send_prefix, a space
  // and the user's question (typed or spoken); camera_send_prompt is the question when none
  // was given. The prefix has to make Hermes call camera.capture: the photo goes out as the
  // answer to that call.
  std::string camera_send_prefix =
      "[The user just took a photo with this gadget's camera. Before you answer, fetch it with the "
      "gadget's camera.capture action and look at it. Answer in the language of the user's words that follow.]";
  std::string camera_send_prompt = "What do you see in this photo?";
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
std::string config_base();  // $XDG_CONFIG_HOME, else ~/.config
std::string state_base();   // $XDG_STATE_HOME, else ~/.local/state

// The app's directory under both bases. Up to 0.1.0 the package, and with it
// these directories, was called hermes-gadget-cz.
inline constexpr const char* kAppDirName = "hermes-gadget";
inline constexpr const char* kLegacyAppDirName = "hermes-gadget-cz";

// The configuration file: `given` (--config) when set; otherwise the default,
// and on the first start of 0.1.1 the directory 0.1.0 used is taken over: when
// <config base>/hermes-gadget is missing and <config base>/hermes-gadget-cz
// exists, the old one is renamed (contents and modes stay). When both exist
// the new one wins and the old one stays. A given path never touches the
// default directories. Each move, or a failed one (the app then goes on with
// the new, empty directory), adds one line for the log to `notes`.
// The old directory is used in place instead, without moving it, while an app
// still holds the lock in 0.1.0's default state directory (0.1.0 still runs:
// the state lock then refuses this start), and when `move` is false: in an
// update slot, which a 0.1.0 package may have started and which then shares
// the directories with it. Nothing is created here.
std::string resolve_config_path(const std::string& given, bool move, std::vector<std::string>& notes);
// The same for the state directory (`given`: --state-dir, else the
// configuration's state_dir).
std::string resolve_state_dir(const std::string& given, bool move, std::vector<std::string>& notes);

}  // namespace cz
