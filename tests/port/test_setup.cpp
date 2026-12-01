// The setup at the device: address completion, the form driven through the real
// key router (with the CardputerZero's Sym codes for . : /), the connection
// test's outcomes, saving, and the app menu's confirmation.
#include <linux/input-event-codes.h>

#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>

#include <fstream>
#include <sstream>
#include <utility>

#include "check.hpp"
#include "config.hpp"
#include "file_storage.hpp"
#include "harness.hpp"
#include "setup.hpp"

namespace {

struct FakeProbe : cz::ConnectionProbe {
  std::string url, token;
  Done done;
  int starts = 0, cancels = 0;
  void start(const std::string& u, const std::string& t, Done d) override {
    url = u, token = t, done = std::move(d);
    ++starts;
  }
  void cancel() override { ++cancels; }
};

// The rig plus a setup screen wired to the router the way main.cpp wires it.
struct SetupRig {
  czt::Rig r;
  FakeProbe probe;
  std::vector<cz::SetupScreen::Values> saved;
  bool closed = false;
  cz::SetupScreen setup{probe, {[this](const cz::SetupScreen::Values& v) { saved.push_back(v); },
                                [this] { closed = true; }, [] {}}};
  std::unique_ptr<cz::KeyRouter> keys;
  SetupRig() {
    cz::KeyHooks h;
    h.now = [this] { return r.sys.clock; };
    h.modal = [this](const cz::Key& k) { return setup.is_open() && setup.key(k); };
    keys = std::make_unique<cz::KeyRouter>(*r.app, r.overlay, h);
    r.keys.swap(keys);  // Rig::tap and Rig::type now go through this router
  }
};

// The rig plus the app menu (F2) and the setup it opens, wired the way main.cpp wires them:
// ESC on a screen the menu opened goes back to the menu, at the row it was left on.
struct MenuRig {
  czt::Rig r;
  FakeProbe probe;
  std::vector<cz::SetupScreen::Values> saved;
  bool setup_from_menu = false;
  cz::SetupScreen setup{probe,
                        {[this](const cz::SetupScreen::Values& v) {
                           setup_from_menu = false;
                           saved.push_back(v);
                         },
                         [this] {
                           r.overlay.close();
                           if (std::exchange(setup_from_menu, false)) back_to_menu();
                         },
                         [this] { r.overlay.page_changed(); }}};
  cz::AppMenu menu{{[this] { r.overlay.close(); }, [this] { r.overlay.page_changed(); }}};
  std::unique_ptr<cz::KeyRouter> keys;
  MenuRig() {
    cz::KeyHooks h;
    h.now = [this] { return r.sys.clock; };
    h.modal = [this](const cz::Key& k) {
      if (setup.is_open()) return setup.key(k);
      if (menu.is_open()) return menu.key(k);
      return false;
    };
    h.app_menu = [this] { open_menu(); };
    h.menu_back = [this] { back_to_menu(); };
    keys = std::make_unique<cz::KeyRouter>(*r.app, r.overlay, h);
    r.keys.swap(keys);
  }
  void open_menu() {
    std::vector<cz::AppMenu::Entry> e;
    e.push_back({"Hermes connection", "", [this] {
                   setup_from_menu = true;
                   setup.open({"ws://hermes:8765/gadget", "Desk", ""}, false);
                   r.overlay.open_page([this](hg::Canvas& c) { setup.paint(c); });
                 },
                 ""});
    e.push_back({"Gadget settings", "", [this] {
                   if (r.app->open_settings()) r.keys->opened_from_menu();
                 },
                 ""});
    e.push_back({"Forget pairing", "", [] {}, "Forget?"});
    e.push_back({"Keys", "", [this] {
                   r.overlay.open_help("Keys\nTAB\ttalk");
                   r.keys->opened_from_menu();
                 },
                 ""});
    e.push_back({"Close", "", nullptr, ""});
    menu.open(std::move(e), "Hermes Gadget");
    r.overlay.open_page([this](hg::Canvas& c) { menu.paint(c); });
  }
  void back_to_menu() {
    menu.reopen();
    r.overlay.open_page([this](hg::Canvas& c) { menu.paint(c); });
  }
};

}  // namespace

TEST("setup: an address becomes a gadget URL with the plugin's defaults") {
  struct Case { const char* in; const char* url; };
  const Case ok[] = {
      {"hermes.local", "ws://hermes.local:8765/gadget"},
      {" 10.0.0.5:9000 ", "ws://10.0.0.5:9000/gadget"},
      {"wss://hermes.example.org", "wss://hermes.example.org:443/gadget"},
      {"https://h:8443/x", "wss://h:8443/x"},
      {"http://h", "ws://h:8765/gadget"},
      {"[fd00::1]", "ws://[fd00::1]:8765/gadget"},
      {"[fd00::1]:9", "ws://[fd00::1]:9/gadget"},
      {"ws://h:1/", "ws://h:1/gadget"},
      {"WS://Host_1:80/g/w?x=1", "ws://Host_1:80/g/w?x=1"},
  };
  for (const auto& c : ok) {
    const auto a = cz::normalize_server(c.in);
    CHECK(a.ok);
    CHECK_EQ(a.url, std::string(c.url));
  }
  for (const char* bad : {"", "  ", "a b", "h:99999", "h:port", "ftp://h", "[::1", "user@h", "ws://:80"}) {
    const auto a = cz::normalize_server(bad);
    CHECK(!a.ok);
    CHECK(!a.error.empty());
  }
}

TEST("setup: WebSocket failures read as words") {
  CHECK(cz::describe_connect_failure("connect failed: 10.0.0.5:8765: Connection refused").find("Nothing answers") == 0);
  CHECK(cz::describe_connect_failure("DNS lookup of x.invalid failed: Name or service not known").find("does not resolve") != std::string::npos);
  CHECK(cz::describe_connect_failure("timeout after 8000 ms connecting to 10.0.0.9:8765").find("No answer") == 0);
  CHECK(cz::describe_connect_failure("TLS handshake with h:443 failed: certificate verify failed").find("TLS") == 0);
  CHECK(cz::describe_connect_failure("handshake failed: HTTP 404").find("not the gadget plugin") != std::string::npos);
}

TEST("setup: typed with the device's keys, tested, saved") {
  SetupRig s;
  s.setup.open({"", "CardputerZero", ""}, true);
  CHECK_EQ(s.setup.focus(), static_cast<int>(cz::SetupScreen::Address));
  s.r.type("192.168.1.20:8765");  // . is Sym+B, : is Sym+S: the Sym-layer codes
  CHECK_EQ(s.setup.field(cz::SetupScreen::Address).text, std::string("192.168.1.20:8765"));
  s.r.tap(KEY_ENTER);  // to the name
  CHECK_EQ(s.setup.focus(), static_cast<int>(cz::SetupScreen::Name));
  s.r.tap(KEY_BACKSPACE);
  s.r.type("0");  // "CardputerZero" -> "CardputerZer0"
  s.r.tap(KEY_DOWN);  // to the token
  s.r.type("s3cret");
  CHECK(!s.setup.token_shown());
  s.r.key(KEY_LEFTCTRL, 1);
  s.r.tap(KEY_T);
  s.r.key(KEY_LEFTCTRL, 0);
  CHECK(s.setup.token_shown());
  s.r.tap(KEY_ENTER);  // to Test
  CHECK_EQ(s.setup.focus(), static_cast<int>(cz::SetupScreen::Test));
  s.r.tap(KEY_ENTER);
  CHECK(s.setup.testing());
  CHECK_EQ(s.probe.url, std::string("ws://192.168.1.20:8765/gadget"));
  CHECK_EQ(s.probe.token, std::string("s3cret"));
  s.probe.done(true, "OK: a Hermes gadget hub answered");
  CHECK(!s.setup.testing());
  CHECK_EQ(s.setup.focus(), static_cast<int>(cz::SetupScreen::Save));  // straight on to Save
  s.r.tap(KEY_ENTER);
  CHECK(!s.setup.is_open());
  CHECK(s.closed);
  CHECK_EQ(s.saved.size(), 1u);
  if (!s.saved.empty()) {
    CHECK_EQ(s.saved[0].server, std::string("ws://192.168.1.20:8765/gadget"));
    CHECK_EQ(s.saved[0].name, std::string("CardputerZer0"));
    CHECK_EQ(s.saved[0].token, std::string("s3cret"));
  }
}

TEST("setup: a failed test says why and still lets you save; ESC leaves only a later setup") {
  SetupRig s;
  s.setup.open({"", "CardputerZero", ""}, true);
  s.r.type("hermes/x");  // / is Sym+N
  s.r.tap(KEY_UP);       // Up from the address wraps to the last button
  s.r.tap(KEY_UP);       // Test
  CHECK_EQ(s.setup.focus(), static_cast<int>(cz::SetupScreen::Test));
  s.r.tap(KEY_ENTER);
  s.probe.done(false, cz::describe_connect_failure("connect failed: hermes:8765: Connection refused"));
  CHECK(s.setup.status().find("Nothing answers") == 0);
  s.r.tap(KEY_ESC);  // the first setup has no way back
  CHECK(s.setup.is_open());
  s.r.tap(KEY_DOWN);  // Save, on purpose despite the failed test
  s.r.tap(KEY_ENTER);
  CHECK_EQ(s.saved.size(), 1u);
  if (!s.saved.empty()) CHECK_EQ(s.saved[0].server, std::string("ws://hermes:8765/x"));
  // Opened later from the menu, ESC cancels without saving.
  s.setup.open({"ws://hermes:8765/x", "CardputerZero", ""}, false);
  s.r.tap(KEY_ESC);
  CHECK(!s.setup.is_open());
  CHECK_EQ(s.saved.size(), 1u);
}

TEST("setup: ESC with unsaved changes asks once on the screen, then discards; Enter there saves") {
  SetupRig s;
  s.setup.open({"ws://hermes:8765/gadget", "Desk", ""}, false);
  s.r.tap(KEY_UP);  // from Test to the token
  s.r.tap(KEY_UP);  // the name
  CHECK_EQ(s.setup.focus(), static_cast<int>(cz::SetupScreen::Name));
  s.r.type("2");
  s.r.tap(KEY_ESC);  // not silently lost: the screen says so and offers Save
  CHECK(s.setup.is_open());
  CHECK_EQ(s.setup.focus(), static_cast<int>(cz::SetupScreen::Save));
  CHECK(s.setup.status().find("Not saved") == 0);
  CHECK_EQ(s.setup.field(cz::SetupScreen::Name).text, std::string("Desk2"));
  s.r.tap(KEY_ESC);  // the second ESC discards
  CHECK(!s.setup.is_open());
  CHECK(s.saved.empty());
  // Asked, Enter saves what was typed.
  s.setup.open({"ws://hermes:8765/gadget", "Desk", ""}, false);
  s.r.tap(KEY_UP);
  s.r.tap(KEY_UP);
  s.r.type("3");
  s.r.tap(KEY_ESC);
  s.r.tap(KEY_ENTER);
  CHECK(!s.setup.is_open());
  CHECK_EQ(s.saved.size(), 1u);
  if (!s.saved.empty()) CHECK_EQ(s.saved[0].name, std::string("Desk3"));
  // A change typed back to what it was is no change: ESC leaves at once.
  s.setup.open({"ws://hermes:8765/gadget", "Desk", ""}, false);
  s.r.tap(KEY_UP);
  s.r.tap(KEY_UP);
  s.r.type("4");
  s.r.tap(KEY_BACKSPACE);
  s.r.tap(KEY_ESC);
  CHECK(!s.setup.is_open());
  CHECK_EQ(s.saved.size(), 1u);
}

TEST("setup: an invalid address is refused at Test and Save, and focus goes back to it") {
  SetupRig s;
  s.setup.open({"", "CardputerZero", ""}, true);
  s.r.type("my hermes");
  s.r.tap(KEY_UP);
  s.r.tap(KEY_ENTER);  // Save
  CHECK(s.saved.empty());
  CHECK_EQ(s.setup.focus(), static_cast<int>(cz::SetupScreen::Address));
  CHECK(!s.setup.status().empty());
  CHECK_EQ(s.probe.starts, 0);
}

TEST("setup: the connection is saved to the configuration file, other keys kept, 0600") {
  const std::string dir = std::string(CZ_TEST_DIR) + "/cfgsave";
  (void)!std::system(("rm -rf '" + dir + "'").c_str());
  const std::string path = dir + "/hermes-gadget/config.json";
  cz::make_private_dir(dir + "/hermes-gadget");
  { std::ofstream f(path); f << R"({"camera": {"enabled": false}, "token": "old"})"; }
  CHECK(cz::save_connection(path, "ws://h:8765/gadget", "Desk", "", nullptr));
  cz::Config cfg;
  CHECK(cz::load_config(path, cfg, nullptr));
  CHECK_EQ(cfg.server, std::string("ws://h:8765/gadget"));
  CHECK_EQ(cfg.name, std::string("Desk"));
  CHECK(cfg.token.empty());  // an empty token removes the old one
  CHECK(!cfg.camera);        // other settings stay
  struct stat st{};
  CHECK(stat(path.c_str(), &st) == 0);
  CHECK_EQ(st.st_mode & 0777, 0600u);
}

TEST("menu: ESC on the settings, the key page or the setup it opened comes back to it, same row") {
  MenuRig m;
  m.r.online();
  m.r.tap(KEY_F2);
  CHECK(m.menu.is_open());
  m.r.tap(KEY_DOWN);  // Gadget settings
  m.r.tap(KEY_ENTER);
  CHECK(!m.menu.is_open());
  CHECK(m.r.app->settings_open());
  m.r.tap(KEY_DOWN);
  m.r.tap(KEY_ESC);
  CHECK(!m.r.app->settings_open());
  CHECK(m.menu.is_open());
  CHECK(m.r.overlay.page_open());
  CHECK_EQ(m.menu.selected(), 1);
  // The key page, left with ESC and with Backspace.
  for (uint16_t back : {uint16_t(KEY_ESC), uint16_t(KEY_BACKSPACE)}) {
    m.r.tap(KEY_4);  // Keys
    CHECK(m.r.overlay.help_open());
    m.r.tap(back);
    CHECK(m.menu.is_open());
    CHECK_EQ(m.menu.selected(), 3);
  }
  // The connection setup, untouched: ESC goes straight back.
  m.r.tap(KEY_1);
  CHECK(m.setup.is_open());
  m.r.tap(KEY_ESC);
  CHECK(!m.setup.is_open());
  CHECK(m.menu.is_open());
  CHECK_EQ(m.menu.selected(), 0);
  // ESC on the menu itself goes home.
  m.r.tap(KEY_ESC);
  CHECK(!m.menu.is_open());
  CHECK(!m.r.overlay.active());
  CHECK(m.r.app->screen() == hg::Screen::Ready);
}

TEST("menu: a setup it opened goes back to it unsaved and home saved; edits are asked about first") {
  MenuRig m;
  m.r.online();
  m.r.tap(KEY_F2);
  m.r.tap(KEY_ENTER);  // Hermes connection
  CHECK(m.setup.is_open());
  m.r.tap(KEY_UP);
  m.r.tap(KEY_UP);  // the name
  m.r.type("2");
  m.r.tap(KEY_ESC);
  CHECK(m.setup.is_open());  // says that the change is not saved
  m.r.tap(KEY_ESC);
  CHECK(!m.setup.is_open());
  CHECK(m.saved.empty());
  CHECK(m.menu.is_open());
  m.r.tap(KEY_ENTER);  // again, and saved this time
  m.r.tap(KEY_DOWN);   // from Test to Save
  m.r.tap(KEY_ENTER);
  CHECK_EQ(m.saved.size(), 1u);
  CHECK(!m.setup.is_open());
  CHECK(!m.menu.is_open());
  CHECK(!m.r.overlay.active());
}

TEST("menu: settings it opened but closed another way do not lead back to it later") {
  MenuRig m;
  m.r.online();
  m.r.tap(KEY_F2);
  m.r.tap(KEY_2);  // Gadget settings
  CHECK(m.r.app->settings_open());
  m.r.tap(KEY_F2);  // F2 closes them: home
  CHECK(!m.r.app->settings_open());
  CHECK(!m.menu.is_open());
  m.r.app->open_settings();  // opened another way (the core's chord, the console)
  m.r.tap(KEY_ESC);
  CHECK(!m.r.app->settings_open());
  CHECK(!m.menu.is_open());
  CHECK(!m.r.overlay.active());
}

TEST("menu: forgetting the pairing asks first; ESC keeps it") {
  int forgot = 0;
  bool closed = false;
  cz::AppMenu m({[&] { closed = true; }, [] {}});
  m.open({{"Hermes connection", "", [] {}, ""}, {"Forget pairing", "", [&] { ++forgot; }, "Forget?"}}, "Menu");
  m.key(cz::Key{KEY_DOWN});
  m.key(cz::Key{KEY_ENTER});
  CHECK(m.confirming());
  m.key(cz::Key{KEY_ESC});
  CHECK(!m.confirming());
  CHECK_EQ(forgot, 0);
  m.key(cz::Key{KEY_ENTER});
  m.key(cz::Key{KEY_ENTER});
  CHECK_EQ(forgot, 1);
  CHECK(closed);
}
