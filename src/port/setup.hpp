// Setting the gadget up at the device, with its keyboard: the Hermes address,
// the gadget's name and an optional access token, a connection test, and the
// app's own menu (F2) that leads there, to the core's settings and to
// forgetting the pairing. Everything here runs on the app thread; drawing goes
// through the Overlay's page.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "hg/canvas.hpp"

namespace cz {

// What the user typed, made into a gadget URL. "hermes.local", "10.0.0.5:9000",
// "[fd00::1]", "ws://h:1/x", "https://h" (as wss://h:443/gadget) all work; a
// missing port is the plugin's 8765 for ws:// and 443 for wss://, a missing path /gadget.
struct ServerAddress {
  bool ok = false;
  std::string url;    // ws[s]://host:port/path
  std::string error;  // why not, for the screen
};
ServerAddress normalize_server(std::string_view input);

// A WebSocket failure reason (src/net) in words for a 320x170 screen.
std::string describe_connect_failure(std::string_view reason);

struct TextField {
  std::string text;
  size_t cursor = 0;
  size_t max = 200;
  void set(std::string s) {
    text = std::move(s);
    if (text.size() > max) text.resize(max);
    cursor = text.size();
  }
  void insert(char c) {
    if (text.size() >= max) return;
    text.insert(text.begin() + static_cast<std::ptrdiff_t>(cursor), c);
    ++cursor;
  }
  void backspace() {
    if (cursor) text.erase(--cursor, 1);
  }
  void erase_forward() {
    if (cursor < text.size()) text.erase(cursor, 1);
  }
  void left() { if (cursor) --cursor; }
  void right() { if (cursor < text.size()) ++cursor; }
  void home() { cursor = 0; }
  void end() { cursor = text.size(); }
};

// Tests a gadget URL: connects, says hello, and reports what came back.
class ConnectionProbe {
 public:
  using Done = std::function<void(bool ok, std::string message)>;
  virtual ~ConnectionProbe() = default;
  virtual void start(const std::string& url, const std::string& token, Done done) = 0;
  virtual void cancel() = 0;
};

// A key as the setup and menu screens see it.
struct Key {
  uint16_t code = 0;  // Linux key code
  char ch = 0;        // the character it types, or 0
  bool ctrl = false, shift = false;
};

class SetupScreen {
 public:
  struct Values {
    std::string server, name, token;
  };
  struct Hooks {
    std::function<void(const Values&)> save;  // writes the configuration and applies it
    std::function<void()> closed;
    std::function<void()> changed;  // repaint
  };
  enum Item : int { Address = 0, Name, Token, Test, Save, Cancel };

  SetupScreen(ConnectionProbe& probe, Hooks hooks) : probe_(probe), hooks_(std::move(hooks)) {}
  void open(const Values& current, bool first_run);
  void close();
  bool is_open() const { return open_; }
  bool first_run() const { return first_run_; }
  bool key(const Key& k);  // true when used (always, while open)
  void paint(hg::Canvas& c) const;

  int focus() const { return focus_; }
  const TextField& field(int item) const { return fields_[item]; }
  const std::string& status() const { return status_; }
  bool testing() const { return testing_; }
  bool token_shown() const { return show_token_; }

  // A field differs from what the screen opened with.
  bool edited() const;

 private:
  int items() const { return first_run_ ? Save + 1 : Cancel + 1; }
  void move(int delta);
  void activate();
  void run_test();
  void do_save();
  void changed() {
    if (hooks_.changed) hooks_.changed();
  }
  ConnectionProbe& probe_;
  Hooks hooks_;
  bool open_ = false, first_run_ = false, testing_ = false, show_token_ = false;
  bool discard_asked_ = false;  // ESC over edits has said so once; the next ESC discards them
  int focus_ = Address;
  TextField fields_[3];
  std::string opened_[3];
  std::string status_;
  enum class Tone : uint8_t { Plain, Good, Bad } tone_ = Tone::Plain;
  uint32_t test_id_ = 0;
};

// The app's own menu (F2): the connection setup, the core's settings,
// forgetting the pairing (asks first), the key page.
class AppMenu {
 public:
  struct Entry {
    std::string label, detail;
    std::function<void()> run;
    std::string confirm;  // non-empty: ask this first (Enter yes, ESC no)
  };
  struct Hooks {
    std::function<void()> closed;
    std::function<void()> changed;
  };
  explicit AppMenu(Hooks hooks) : hooks_(std::move(hooks)) {}
  void open(std::vector<Entry> entries, std::string title);
  // Back as it was left, on the same row: ESC on a screen one of its entries opened.
  void reopen();
  void close();
  bool is_open() const { return open_; }
  bool key(const Key& k);
  void paint(hg::Canvas& c) const;
  int selected() const { return sel_; }
  bool confirming() const { return confirming_; }

 private:
  Hooks hooks_;
  bool open_ = false, confirming_ = false;
  std::vector<Entry> entries_;
  std::string title_;
  int sel_ = 0;
};

}  // namespace cz
