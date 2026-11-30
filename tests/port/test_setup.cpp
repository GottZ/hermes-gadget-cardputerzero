// The setup at the device: address completion, the form driven through the real
// key router (with the CardputerZero's Sym codes for . : /), the connection
// test's outcomes, saving, and the app menu's confirmation.
#include <linux/input-event-codes.h>

#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>

#include <fstream>
#include <sstream>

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
  const std::string path = dir + "/hermes-gadget-cz/config.json";
  cz::make_private_dir(dir + "/hermes-gadget-cz");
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
