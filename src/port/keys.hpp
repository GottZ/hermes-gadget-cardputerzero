// The CardputerZero keyboard → the Hermes Gadget core.
//
// The TCA8418 driver applies the Fn and Sym layers itself and reports
// ordinary Linux key codes (m5stack-linux-dtoverlays, cardputerzero-v5
// overlay: Fn+F/Z/X/C = arrows, Fn+1..0 = F1..F10, Fn+U/I brightness,
// Fn+A/S/D mute/volume, Fn+H help, Fn+J SysRq; Sym+key = substitute codes the
// user-space keymap turns into symbols). This router owns what each key means
// for the app (DESIGN.md, "Keys"):
//
//   TAB (held)        TALK: hold to talk, release to send (M5Stack reserves a long
//                     TAB press for voice input); also Space when no message is open. Where
//                     TALK selects (settings, profile grid, a question, the camera) it selects
//   letters, digits   open the composer and type; Enter sends, Esc closes
//   ESC (short)       back: closes what is open, leaves the settings (ends a check running
//                     in them first: the core's back key there, DeviceProfile::cancel_back),
//                     discards a recording, stops a turn, answers no; on the home screen the
//                     sessions, as its hint says. A long ESC belongs to the launcher (it ends
//                     the app), so ESC never reaches the core as a hold, and the core has no
//                     CANCEL hold on this board (DeviceProfile::cancel_hold)
//   Backspace         erases in a text; on the core's screens and the key page ESC
//   arrows, F/Z/X/C   UP / DOWN (F/Z/X/C only where nothing can be typed); on the profile grid
//                     each moves the highlight one cell
//   y / n, 1..6       answer a question / pick a choice
//   Ctrl+N            new session;  Fn+H (F1) key help;  F2 settings;  F3 sessions;
//   F4 widgets;  F5 camera (TAB takes a photo; Enter on the photo asks for a question about
//   it, typed and sent with Enter or spoken while TAB is held, and sends both to Hermes);
//   F10 screen off/on;  F12 the Hermes profiles (the core's grid: Enter or TAB picks, ESC closes);
//   Fn+U/I brightness;  Fn+A/S/D mute and volume;  Fn+Q stops playback;  Fn+J screenshot
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "evdev.hpp"
#include "hg/app.hpp"
#include "overlay.hpp"
#include "setup.hpp"

namespace cz {

// The character a key types, or 0. `shift` gives capitals. Sym-layer codes map
// to the symbols printed on the keys (tca8418_keypad_m5stack_keymap.map).
char key_char(uint16_t code, bool shift);

struct KeyHooks {
  std::function<uint32_t()> now;                     // monotonic ms
  std::function<void()> screenshot;                  // SysRq / Print
  std::function<std::string()> help_text;            // the key page
  std::function<void(const std::string&)> toast;     // a short notice line
  std::function<std::string(std::string_view)> console;  // App::console (tests may wrap it)
  // A screen that takes every key while it is up (the setup, the app menu): true when used.
  std::function<bool(const Key&)> modal;
  std::function<void()> app_menu;  // F2; without it F2 opens the core's settings
  // ESC on a screen the app menu opened (KeyRouter::opened_from_menu): the menu again, at its row.
  std::function<void()> menu_back;
  std::function<bool()> has_mic;   // false: TAB explains instead of doing nothing
  // Fn+D (+1), Fn+S (-1), Fn+A (0, mute): the system volume; returns the notice to show.
  // Without it (no sound server: ALSA, files) the keys step the core's own volume.
  std::function<std::string(int)> volume;
  // The camera screen shows a photo it took (camera_shot); Enter then asks for a question
  // about it, typed or spoken, and sends both: camera_send promises the photo to Hermes' next
  // camera.capture for that long (false: nothing to send), camera_cancel takes the promise
  // back. The message is camera_prefix (it makes Hermes fetch the photo), a space and the
  // question; camera_prompt is the question when the user gave none.
  std::function<bool()> camera_shot;
  std::function<bool(uint32_t ttl_ms)> camera_send;
  std::function<void()> camera_cancel;
  std::string camera_prefix, camera_prompt;
  // Sets the line the core shows as "what the user said" while Hermes works.
  std::function<void(const std::string&)> echo;
};

class KeyRouter {
 public:
  KeyRouter(hg::App& app, Overlay& overlay, KeyHooks hooks);
  void on_event(const InputEvent& ev);
  void tick();  // autorepeat

  // A spoken question about a photo is on its way: the transcript Hermes sends back is wanted.
  bool awaiting_transcript() const { return photo_voice_; }
  // What speech-to-text heard of that question. The protocol cannot send words along with a
  // recording, so the turn the recording began is stopped and the question goes out again as
  // text, behind the words that make Hermes fetch the photo.
  void on_transcript(const std::string& text);

  static constexpr uint32_t kEscTapMs = 500;      // the launcher shows its exit hint from here on
  static constexpr uint32_t kRepeatDelayMs = 450;
  static constexpr uint32_t kRepeatEveryMs = 70;
  static constexpr uint32_t kShotHintMs = 61000;  // past the core's 60 s on an untouched camera screen
  static constexpr uint32_t kPhotoAskMs = 600000;  // the photo waits this long for its question
  static constexpr uint32_t kPhotoFetchMs = 120000;  // and this long for Hermes to fetch it
  static constexpr uint32_t kPhotoResendMs = 1500;  // from stopping the spoken turn to sending the question as text
  static constexpr uint32_t kPhotoVoiceIdleMs = 2500;  // no recording under way and no transcript: given up

  // Whether typing a character opens the composer now.
  bool can_type() const;

  // The app menu has just opened the core's settings or the key page: ESC there goes back to
  // the menu (KeyHooks::menu_back) instead of home. Closed any other way, the link is forgotten.
  void opened_from_menu();

 private:
  enum class MenuChild : uint8_t { None, Settings, Help };
  void press(uint16_t code, bool repeat);
  void release(uint16_t code);
  void back();  // ESC short, Backspace outside a text, Ctrl+C
  bool cancel_goes_back() const;
  bool talk_selects() const;
  void menu_return(MenuChild child);
  void pulse(hg::Button b);
  void scroll(int dir, int times = 1);
  void step_volume(int delta);
  void step_brightness(int delta);
  bool modifier(uint16_t code, bool down);
  std::string setting(const char* key);

  hg::App& app_;
  Overlay& ov_;
  KeyHooks hooks_;
  bool shift_ = false, ctrl_ = false, alt_ = false;
  // TALK held through TAB or Space: the key that started it releases it.
  uint16_t talk_key_ = 0;
  uint32_t esc_down_at_ = 0;
  bool esc_down_ = false;
  bool shot_hinted_ = false;  // the "Enter sends" notice was shown for the photo on screen
  bool photo_ask_ = false;    // the composer is open for a question about the photo
  bool photo_voice_ = false;  // that question was spoken: its transcript is awaited
  uint32_t photo_voice_idle_at_ = 0;  // since when nothing of that recording is under way; 0: it is
  std::string photo_resend_;  // the transcript of that question, waiting to go out with the photo
  uint32_t photo_resend_at_ = 0;
  void send_photo(const std::string& question);
  void drop_photo(const char* notice);
  MenuChild menu_child_ = MenuChild::None;
  // Autorepeat of the last repeatable key.
  uint16_t repeat_code_ = 0;
  uint32_t repeat_next_ = 0;
  uint8_t volume_before_mute_ = 0;
};

}  // namespace cz
