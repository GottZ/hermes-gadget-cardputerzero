#include "setup.hpp"

#include <linux/input-event-codes.h>

#include <algorithm>
#include <cctype>
#include <utility>

namespace cz {
namespace {

constexpr uint16_t kBg = hg::rgb565(10, 14, 20);
constexpr uint16_t kBar = hg::rgb565(24, 31, 42);
constexpr uint16_t kText = hg::rgb565(232, 238, 242);
constexpr uint16_t kDim = hg::rgb565(132, 146, 160);
constexpr uint16_t kFaint = hg::rgb565(52, 62, 76);
constexpr uint16_t kAccent = hg::rgb565(242, 179, 61);
constexpr uint16_t kGreen = hg::rgb565(61, 214, 140);
constexpr uint16_t kRed = hg::rgb565(242, 95, 92);
constexpr uint16_t kField = hg::rgb565(18, 24, 33);

std::string trim(std::string_view s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return std::string(s.substr(a, b - a));
}

bool starts_with_ci(const std::string& s, std::string_view p) {
  if (s.size() < p.size()) return false;
  for (size_t i = 0; i < p.size(); ++i)
    if (std::tolower(static_cast<unsigned char>(s[i])) != p[i]) return false;
  return true;
}

bool contains(std::string_view s, std::string_view part) { return s.find(part) != std::string_view::npos; }

// One line of text, cut to fit `width` pixels at `scale`, keeping `keep` (a byte
// offset, e.g. the cursor) in view. Returns the first byte shown.
size_t visible_from(const std::string& s, size_t keep, int width, int scale) {
  const size_t cols = static_cast<size_t>(std::max(1, width / (6 * scale)));
  if (s.size() < cols) return 0;
  if (keep < cols) return 0;
  return keep - cols + 1;
}

}  // namespace

ServerAddress normalize_server(std::string_view input) {
  ServerAddress r;
  std::string s = trim(input);
  if (s.empty()) {
    r.error = "Type the address of your Hermes";
    return r;
  }
  if (s.find_first_of(" \t@") != std::string::npos) {
    r.error = "No spaces or @ in the address";
    return r;
  }
  bool tls = false;
  if (starts_with_ci(s, "wss://")) tls = true, s = s.substr(6);
  else if (starts_with_ci(s, "ws://")) s = s.substr(5);
  else if (starts_with_ci(s, "https://")) tls = true, s = s.substr(8);
  else if (starts_with_ci(s, "http://")) s = s.substr(7);
  else if (s.find("://") != std::string::npos) {
    r.error = "Use ws:// or wss://";
    return r;
  }
  const size_t slash = s.find('/');
  std::string authority = s.substr(0, slash), path = slash == std::string::npos ? std::string() : s.substr(slash);
  std::string host, port;
  if (!authority.empty() && authority[0] == '[') {
    const size_t close = authority.find(']');
    if (close == std::string::npos) {
      r.error = "An IPv6 address needs its closing ]";
      return r;
    }
    host = authority.substr(0, close + 1);
    const std::string rest = authority.substr(close + 1);
    if (!rest.empty()) {
      if (rest[0] != ':') {
        r.error = "Write the port as [address]:port";
        return r;
      }
      port = rest.substr(1);
    }
    for (char c : host.substr(1, host.size() - 2))
      if (!std::isxdigit(static_cast<unsigned char>(c)) && c != ':' && c != '.') {
        r.error = "Not an IPv6 address";
        return r;
      }
  } else {
    const size_t colon = authority.rfind(':');
    host = authority.substr(0, colon);
    if (colon != std::string::npos) port = authority.substr(colon + 1);
    for (char c : host)
      if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-' && c != '_') {
        r.error = std::string("The name can't contain '") + c + "'";
        return r;
      }
  }
  if (host.empty() || host == "[]") {
    r.error = "The address has no host name";
    return r;
  }
  if (!port.empty()) {
    if (port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos || std::stoi(port) < 1 ||
        std::stoi(port) > 65535) {
      r.error = "The port must be a number up to 65535";
      return r;
    }
  } else {
    port = tls ? "443" : "8765";  // the gadget plugin's default port for ws://
  }
  if (path.empty() || path == "/") path = "/gadget";
  r.ok = true;
  r.url = std::string(tls ? "wss://" : "ws://") + host + ":" + port + path;
  return r;
}

std::string describe_connect_failure(std::string_view why) {
  if (contains(why, "invalid URL") || contains(why, "invalid address")) return "That address is not valid";
  if (contains(why, "DNS lookup")) return "The name does not resolve; check it or use the IP address";
  if (contains(why, "refused")) return "Nothing answers on that port; is Hermes running?";
  if (contains(why, "unreachable") || contains(why, "No route")) return "Host unreachable from this network";
  if (contains(why, "timeout") || contains(why, "timed out")) return "No answer; the host may be off or blocked";
  if (contains(why, "wss:// is not available")) return "This build has no TLS for wss://";
  if (contains(why, "TLS") || contains(why, "certificate")) return "TLS failed: certificate not trusted, or not wss://";
  if (contains(why, "handshake failed") || contains(why, "HTTP"))
    return "Something answers, but not the gadget plugin (port or path?)";
  if (contains(why, "Network is unreachable") || contains(why, "no network")) return "No network: connect Wi-Fi in Settings";
  return std::string(why);
}

// --- setup -----------------------------------------------------------------------

void SetupScreen::open(const Values& current, bool first_run) {
  open_ = true;
  first_run_ = first_run;
  testing_ = false;
  show_token_ = false;
  fields_[Address].set(current.server);
  fields_[Name].set(current.name);
  fields_[Name].max = 32;
  fields_[Token].set(current.token);
  fields_[Token].max = 256;
  for (int i = Address; i <= Token; ++i) opened_[i] = fields_[i].text;
  discard_asked_ = false;
  focus_ = current.server.empty() ? Address : Test;
  status_.clear();
  tone_ = Tone::Plain;
  ++test_id_;
  changed();
}

void SetupScreen::close() {
  if (!open_) return;
  open_ = false;
  if (testing_) probe_.cancel();
  testing_ = false;
  ++test_id_;
  if (hooks_.closed) hooks_.closed();
}

void SetupScreen::move(int delta) {
  focus_ = (focus_ + delta + items()) % items();
  changed();
}

bool SetupScreen::edited() const {
  for (int i = Address; i <= Token; ++i)
    if (fields_[i].text != opened_[i]) return true;
  return false;
}

bool SetupScreen::key(const Key& k) {
  if (!open_) return false;
  const bool text = focus_ <= Token;
  const bool asked = std::exchange(discard_asked_, false);
  switch (k.code) {
    case KEY_UP: move(-1); return true;
    case KEY_DOWN:
    case KEY_TAB: move(k.shift ? -1 : 1); return true;
    case KEY_ENTER: activate(); return true;
    case KEY_ESC:
      if (first_run_) return true;  // the first setup has no way back: hold ESC leaves the app
      if (edited() && !asked) {
        // Back, but typed changes are not lost without a word: the screen says so, Enter saves.
        discard_asked_ = true;
        focus_ = Save;
        status_ = "Not saved: Enter saves, Esc discards";
        tone_ = Tone::Bad;
        changed();
        return true;
      }
      close();
      return true;
    default: break;
  }
  if (!text) {
    if (k.code == KEY_LEFT) move(-1);
    if (k.code == KEY_RIGHT) move(1);
    return true;
  }
  TextField& f = fields_[focus_];
  if (k.ctrl && k.code == KEY_U) f.set("");
  else if (k.ctrl && k.code == KEY_T) show_token_ = !show_token_;
  else if (k.code == KEY_BACKSPACE) f.backspace();
  else if (k.code == KEY_DELETE) f.erase_forward();
  else if (k.code == KEY_LEFT) f.left();
  else if (k.code == KEY_RIGHT) f.right();
  else if (k.code == KEY_HOME) f.home();
  else if (k.code == KEY_END) f.end();
  else if (k.ch && !k.ctrl) f.insert(k.ch);
  else return true;
  if (!testing_) {
    status_.clear();
    tone_ = Tone::Plain;
  }
  changed();
  return true;
}

void SetupScreen::activate() {
  switch (focus_) {
    case Address:
    case Name:
    case Token: move(1); return;
    case Test: run_test(); return;
    case Save: do_save(); return;
    case Cancel: close(); return;
    default: return;
  }
}

void SetupScreen::run_test() {
  const ServerAddress a = normalize_server(fields_[Address].text);
  if (!a.ok) {
    status_ = a.error;
    tone_ = Tone::Bad;
    focus_ = Address;
    changed();
    return;
  }
  testing_ = true;
  status_ = "Testing " + a.url + " ...";
  tone_ = Tone::Plain;
  changed();
  const uint32_t id = ++test_id_;
  probe_.start(a.url, fields_[Token].text, [this, id](bool ok, std::string message) {
    if (id != test_id_ || !open_) return;  // a newer test, or the screen closed
    testing_ = false;
    status_ = std::move(message);
    tone_ = ok ? Tone::Good : Tone::Bad;
    if (ok) focus_ = Save;
    changed();
  });
}

void SetupScreen::do_save() {
  const ServerAddress a = normalize_server(fields_[Address].text);
  if (!a.ok) {
    status_ = a.error;
    tone_ = Tone::Bad;
    focus_ = Address;
    changed();
    return;
  }
  Values v;
  v.server = a.url;
  v.name = trim(fields_[Name].text);
  if (v.name.empty()) v.name = "CardputerZero";
  v.token = trim(fields_[Token].text);
  if (testing_) probe_.cancel();
  testing_ = false;
  open_ = false;
  ++test_id_;
  if (hooks_.save) hooks_.save(v);
  if (hooks_.closed) hooks_.closed();
}

void SetupScreen::paint(hg::Canvas& c) const {
  const int W = c.width(), H = c.height();
  c.fill_rect(0, 0, W, H, kBg);
  c.fill_rect(0, 0, W, 16, kBar);
  c.text(6, 3, first_run_ ? "Set up: connect to your Hermes" : "Hermes connection", 1, kText);
  static const char* const kLabels[] = {"Hermes address", "Gadget name", "Access token (optional)"};
  int y = 19;
  for (int i = Address; i <= Token; ++i) {
    const bool on = focus_ == i;
    std::string label = kLabels[i];
    if (i == Token) label += show_token_ ? "  Ctrl+T hide" : "  Ctrl+T show";
    c.text(6, y, label, 1, on ? kAccent : kDim);
    y += 10;
    c.fill_rect(4, y, W - 8, 20, kField);
    if (on) c.rect(4, y, W - 8, 20, kAccent);
    const TextField& f = fields_[i];
    std::string shown = f.text;
    if (i == Token && !show_token_) shown.assign(f.text.size(), '*');
    const size_t from = visible_from(shown, on ? f.cursor : 0, W - 16, 2);
    const std::string part = shown.substr(from, static_cast<size_t>((W - 16) / 12));
    if (shown.empty() && i == Address && !on)
      c.text(8, y + 2, "host or host:port", 2, kFaint);
    else
      c.text(8, y + 2, part, 2, kText);
    if (on) c.fill_rect(8 + static_cast<int>(f.cursor - from) * 12, y + 17, 10, 2, kAccent);
    y += 23;
  }
  // Buttons.
  static const char* const kButtons[] = {"Test", "Save", "Cancel"};
  int x = 6;
  for (int b = Test; b < items(); ++b) {
    const char* t = kButtons[b - Test];
    const int w = hg::Canvas::text_width(t, 1) + 16;
    const bool on = focus_ == b;
    c.fill_rect(x, y, w, 13, on ? kAccent : kBar);
    c.text(x + 8, y + 3, t, 1, on ? kBg : kText);
    x += w + 6;
  }
  y += 16;
  // Status, or what the address becomes.
  std::string line = status_;
  uint16_t colour = tone_ == Tone::Good ? kGreen : tone_ == Tone::Bad ? kRed : kDim;
  if (line.empty() && focus_ == Address && !fields_[Address].text.empty()) {
    const ServerAddress a = normalize_server(fields_[Address].text);
    line = a.ok ? "-> " + a.url : a.error;
    colour = a.ok ? kDim : kRed;
  }
  if (line.size() > 52) line = line.substr(0, 51) + ".";
  c.text(6, y, line, 1, colour);
  // Keys that help here.
  const char* hint = focus_ == Address ? "Sym+S :  Sym+N /  Sym+B .  Sym+R -  Fn+F/X move"
                     : focus_ <= Token  ? "Enter next  Fn+F/X move  Ctrl+U clear"
                                        : first_run_ ? "Enter select  Fn+Z/C move  hold Esc quit"
                                                     : "Enter select  Fn+Z/C move  Esc back";
  c.fill_rect(0, H - 12, W, 12, kBar);
  c.text(6, H - 10, hint, 1, kDim);
}

// --- app menu ----------------------------------------------------------------------

void AppMenu::open(std::vector<Entry> entries, std::string title) {
  entries_ = std::move(entries);
  title_ = std::move(title);
  sel_ = 0;
  confirming_ = false;
  open_ = true;
  if (hooks_.changed) hooks_.changed();
}

void AppMenu::reopen() {
  if (entries_.empty()) return;
  open_ = true;
  confirming_ = false;
  if (hooks_.changed) hooks_.changed();
}

void AppMenu::close() {
  if (!open_) return;
  open_ = false;
  confirming_ = false;
  if (hooks_.closed) hooks_.closed();
}

bool AppMenu::key(const Key& k) {
  if (!open_) return false;
  if (confirming_) {
    if (k.code == KEY_ENTER || k.code == KEY_Y) {
      confirming_ = false;
      auto run = entries_[static_cast<size_t>(sel_)].run;
      close();
      if (run) run();
    } else if (k.code == KEY_ESC || k.code == KEY_N) {
      confirming_ = false;
      if (hooks_.changed) hooks_.changed();
    }
    return true;
  }
  const int n = static_cast<int>(entries_.size());
  switch (k.code) {
    case KEY_UP:
    case KEY_F: sel_ = (sel_ + n - 1) % n; break;
    case KEY_DOWN:
    case KEY_X:
    case KEY_TAB: sel_ = (sel_ + 1) % n; break;
    case KEY_ESC:
    case KEY_F2: close(); return true;
    case KEY_ENTER: {
      const Entry& e = entries_[static_cast<size_t>(sel_)];
      if (!e.confirm.empty()) {
        confirming_ = true;
        break;
      }
      auto run = e.run;
      close();
      if (run) run();
      return true;
    }
    default:
      if (k.code >= KEY_1 && k.code <= KEY_9 && k.code - KEY_1 < n) {
        sel_ = k.code - KEY_1;
        return key(Key{KEY_ENTER});
      }
      return true;
  }
  if (hooks_.changed) hooks_.changed();
  return true;
}

void AppMenu::paint(hg::Canvas& c) const {
  const int W = c.width(), H = c.height();
  c.fill_rect(0, 0, W, H, kBg);
  c.fill_rect(0, 0, W, 16, kBar);
  c.text(6, 3, title_, 1, kText);
  int y = 20;
  for (size_t i = 0; i < entries_.size(); ++i) {
    const bool on = static_cast<int>(i) == sel_;
    if (on) c.fill_rect(2, y - 2, W - 4, 24, kBar);
    c.text(8, y, std::to_string(i + 1) + " " + entries_[i].label, 1, on ? kAccent : kText);
    c.text(20, y + 11, entries_[i].detail, 1, kDim);
    y += 25;
  }
  if (confirming_) {
    const std::string& q = entries_[static_cast<size_t>(sel_)].confirm;
    c.fill_rect(10, 52, W - 20, 62, kBar);
    c.rect(10, 52, W - 20, 62, kRed);
    auto lines = hg::wrap_text(q, (W - 36) / 6);
    int ly = 60;
    for (const auto& l : lines) {
      c.text(18, ly, l, 1, kText);
      ly += 10;
    }
    c.text(18, 100, "Enter: yes    Esc: no", 1, kAccent);
  }
  c.fill_rect(0, H - 12, W, 12, kBar);
  c.text(6, H - 10, "Fn+F/X move  Enter open  Esc back", 1, kDim);
}

}  // namespace cz
