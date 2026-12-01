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
//                     TAB press for voice input); also Space when no message is open
//   letters, digits   open the composer and type; Enter sends, Esc closes
//   ESC (short)       back: closes what is open, leaves the settings (ends a check running
//                     in them first), discards a recording, stops a turn, answers no; on the
//                     home screen nothing. A long ESC belongs to the launcher (it ends the app),
//                     so ESC never reaches the core as a hold
//   Backspace         erases in a text; on the core's screens and the key page ESC
//   arrows, F/Z/X/C   UP / DOWN (F/Z/X/C only where nothing can be typed)
//   y / n, 1..6       answer a question / pick a choice
//   Ctrl+N            new session;  Fn+H (F1) key help;  F2 settings;  F3 sessions;
//   F4 widgets;  F5 camera (TAB takes a photo, Enter sends the photo to Hermes);  F10 screen off/on;  F12 next Hermes profile;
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
  // The camera screen shows a photo it took (camera_shot); Enter then sends it: camera_send
  // promises the photo to Hermes' next camera.capture (false: nothing to send) and
  // camera_prompt is the message that asks Hermes to fetch it.
  std::function<bool()> camera_shot;
  std::function<bool()> camera_send;
  std::string camera_prompt;
};

class KeyRouter {
 public:
  KeyRouter(hg::App& app, Overlay& overlay, KeyHooks hooks);
  void on_event(const InputEvent& ev);
  void tick();  // autorepeat

  static constexpr uint32_t kEscTapMs = 500;      // the launcher shows its exit hint from here on
  static constexpr uint32_t kRepeatDelayMs = 450;
  static constexpr uint32_t kRepeatEveryMs = 70;
  static constexpr uint32_t kShotHintMs = 61000;  // past the core's 60 s on an untouched camera screen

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
  MenuChild menu_child_ = MenuChild::None;
  // Autorepeat of the last repeatable key.
  uint16_t repeat_code_ = 0;
  uint32_t repeat_next_ = 0;
  uint8_t volume_before_mute_ = 0;
};

}  // namespace cz
