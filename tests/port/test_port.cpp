// Port-layer tests: storage, PNG, the panel copy, the key router and the
// composer against the real hg::App, the control socket, the network watch.
#include <linux/input-event-codes.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <fstream>
#include <thread>

#include "check.hpp"
#include "control.hpp"
#include "file_storage.hpp"
#include "harness.hpp"
#include "main_loop.hpp"
#include "network.hpp"
#include "png.hpp"

#ifndef CZ_TEST_DIR
#error CZ_TEST_DIR must name a scratch directory
#endif

namespace czt {
void Rig::type(const std::string& s) {
  for (char ch : s) {
    for (uint16_t code = 1; code < 256; ++code) {
      if (cz::key_char(code, false) == ch) {
        tap(code);
        break;
      }
      if (cz::key_char(code, true) == ch && cz::key_char(code, false) != ch) {
        key(KEY_LEFTSHIFT, 1);
        tap(code);
        key(KEY_LEFTSHIFT, 0);
        break;
      }
    }
  }
}
}  // namespace czt

namespace {

std::string scratch(const std::string& name) {
  const std::string d = std::string(CZ_TEST_DIR) + "/" + name;
  std::string cmd = "rm -rf '" + d + "'";
  (void)!std::system(cmd.c_str());
  cz::make_private_dir(d);
  return d;
}

void write_file(const std::string& p, const std::string& text) {
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  f << text;
}

}  // namespace

// --- storage ------------------------------------------------------------------

TEST("storage: a fresh directory loads empty and keeps what is set, 0600 in a 0700 dir") {
  const std::string d = scratch("storage1") + "/state";
  cz::FileStorage s(d);
  CHECK(s.load());
  CHECK(!s.get("device_key"));
  CHECK(s.set("device_key", "abc"));
  CHECK(s.set("volume", "70"));
  s.erase("volume");
  cz::FileStorage again(d);
  CHECK(again.load());
  CHECK_EQ(again.get("device_key").value_or(""), std::string("abc"));
  CHECK(!again.get("volume"));
  struct stat st{};
  CHECK(stat(s.path().c_str(), &st) == 0);
  CHECK_EQ(st.st_mode & 0777, 0600u);
  CHECK(stat(d.c_str(), &st) == 0);
  CHECK_EQ(st.st_mode & 0777, 0700u);
}

TEST("storage: a damaged file stops start-up instead of minting a new identity") {
  const std::string d = scratch("storage2");
  write_file(d + "/device.json", "{\"device_key\": \"abc\"");
  cz::FileStorage s(d);
  std::string err;
  CHECK(!s.load(&err));
  CHECK(err.find("damaged") != std::string::npos);
}

// --- png ----------------------------------------------------------------------

TEST("png: an RGB565 picture survives encode and decode") {
  std::vector<uint16_t> px(40 * 30);
  for (size_t i = 0; i < px.size(); ++i) px[i] = static_cast<uint16_t>(i * 2654435761u >> 16);
  const std::string p = scratch("png") + "/a.png";
  CHECK(cz::write_png_rgb565(p, px.data(), 40, 30, false));
  std::vector<uint8_t> rgb;
  int w = 0, h = 0;
  CHECK(cz::read_png_rgb(p, rgb, w, h));
  CHECK_EQ(w, 40);
  CHECK_EQ(h, 30);
  bool same = true;
  for (size_t i = 0; i < px.size(); ++i) {
    const uint16_t c = static_cast<uint16_t>(((rgb[i * 3] >> 3) << 11) | ((rgb[i * 3 + 1] >> 2) << 5) | (rgb[i * 3 + 2] >> 3));
    same = same && c == px[i];
  }
  CHECK(same);
}

// --- panel copy ----------------------------------------------------------------

TEST("display: rows reach a 16 bpp panel unchanged and read back the same") {
  cz::PanelDisplay d(cz::DisplayConfig{320, 170, "", 0, 1, 0});
  std::vector<uint8_t> mem(640 * 170, 0);
  d.attach_memory(mem.data(), 320, 170, 16, 640);
  for (int i = 0; i < 320 * 170; ++i) d.framebuffer()[i] = static_cast<uint16_t>(i);
  d.flush(0, 170);
  std::vector<uint16_t> back;
  CHECK(d.read_panel(back));
  CHECK(back == d.snapshot());
}

TEST("display: a 180-degree panel and a 32 bpp panel get the same picture") {
  for (int rot : {180, 90}) {
    cz::PanelDisplay d(cz::DisplayConfig{320, 170, "", rot, 1, 0});
    const int w = rot == 90 ? 170 : 320, h = rot == 90 ? 320 : 170;
    std::vector<uint8_t> mem(static_cast<size_t>(w) * h * 4, 0);
    d.attach_memory(mem.data(), w, h, 32, w * 4);
    for (int i = 0; i < 320 * 170; ++i) d.framebuffer()[i] = static_cast<uint16_t>((i * 31) & 0xffff);
    d.flush(0, 170);
    std::vector<uint16_t> back;
    CHECK(d.read_panel(back));
    CHECK(back == d.snapshot());
  }
}

TEST("display: the launcher's framebuffer search prefers its variable, then fb_lcd") {
  const std::string root = scratch("fbroot");
  mkdir((root + "/dev").c_str(), 0700);
  mkdir((root + "/proc").c_str(), 0700);
  write_file(root + "/dev/fb0", "");
  write_file(root + "/dev/fb1", "");
  write_file(root + "/proc/fb", "0 vc4drmfb\n1 panel-mipi-dbid\n");
  CHECK_EQ(cz::find_framebuffer(root), root + "/dev/fb1");
  write_file(root + "/dev/fb_lcd", "");
  CHECK_EQ(cz::find_framebuffer(root), root + "/dev/fb_lcd");
}

// --- keys -----------------------------------------------------------------------

TEST("keys: the base and Sym layers type what the keys show") {
  CHECK_EQ(cz::key_char(KEY_A, false), 'a');
  CHECK_EQ(cz::key_char(KEY_A, true), 'A');
  CHECK_EQ(cz::key_char(KEY_1, false), '1');
  CHECK_EQ(cz::key_char(KEY_SPACE, false), ' ');
  CHECK_EQ(cz::key_char(KEY_LEFTBRACE, false), '!');  // Sym+1
  CHECK_EQ(cz::key_char(KEY_KATAKANAHIRAGANA, false), '?');  // Sym+M
  CHECK_EQ(cz::key_char(KEY_KP0, false), '"');
  CHECK_EQ(cz::key_char(KEY_TAB, false), 0);
}

TEST("keys: typing on Ready opens the composer and Enter sends the text") {
  czt::Rig r;
  r.online();
  CHECK(r.app->paired());
  CHECK(r.keys->can_type());
  r.type("Hi there?");
  CHECK(r.overlay.composing());
  CHECK_EQ(r.overlay.draft(), std::string("Hi there?"));
  r.tap(KEY_ENTER);
  CHECK(!r.overlay.composing());
  const auto* text = r.sys.last("text");
  CHECK(text != nullptr);
  if (text) CHECK_EQ((*text)["text"].as_string(), std::string("Hi there?"));
}

TEST("keys: the composer edits: cursor, backspace with repeat, delete, history") {
  czt::Rig r;
  r.online();
  r.type("abc");
  r.tap(KEY_LEFT);
  r.tap(KEY_BACKSPACE);
  CHECK_EQ(r.overlay.draft(), std::string("ac"));
  r.tap(KEY_DELETE);
  CHECK_EQ(r.overlay.draft(), std::string("a"));
  r.type("xyzxyz");
  r.key(KEY_BACKSPACE, 1);
  r.advance(cz::KeyRouter::kRepeatDelayMs + 2 * cz::KeyRouter::kRepeatEveryMs + 35);
  r.key(KEY_BACKSPACE, 0);
  CHECK_EQ(r.overlay.draft().size(), 3u);  // the press and three repeats
  r.tap(KEY_ENTER);
  r.server(R"({"type":"turn.end","turn":"","outcome":"cancelled"})");  // the host gives up the turn
  r.advance(50);
  r.type("second");
  r.tap(KEY_UP);
  CHECK_EQ(r.overlay.draft(), std::string("axy"));
  r.tap(KEY_DOWN);
  CHECK_EQ(r.overlay.draft(), std::string("second"));
  r.tap(KEY_ESC);
  CHECK(!r.overlay.composing());
  CHECK_EQ(r.sys.count("text"), 1u);
}

TEST("keys: a short ESC is CANCEL, a long one is left to the launcher") {
  czt::Rig r;
  r.online();
  r.server(R"({"type":"display","title":"Card","body":"Hello","ttl_s":0})");
  r.advance(50);
  CHECK(r.app->screen() == hg::Screen::Card);
  r.tap(KEY_ESC, 1200);  // held past the launcher's hint: not ours
  CHECK(r.app->screen() == hg::Screen::Card);
  r.tap(KEY_ESC, 80);
  CHECK(r.app->screen() != hg::Screen::Card);
}

TEST("keys: holding TAB records, releasing sends; Space does the same with no draft") {
  for (uint16_t talk : {uint16_t(KEY_TAB), uint16_t(KEY_SPACE)}) {
    czt::Rig r;
    r.online();
    r.key(talk, 1);
    r.advance(600);
    CHECK(r.app->screen() == hg::Screen::Listening);
    r.key(talk, 0);
    r.advance(50);
    CHECK(r.app->screen() != hg::Screen::Listening);
  }
}

TEST("keys: y and n answer a question, digits pick a choice") {
  czt::Rig r;
  r.online();
  r.server(R"({"type":"prompt","id":"q1","title":"Allow?","text":"rm -rf build"})");
  r.advance(700);  // presses in the first 0.6 s are ignored
  CHECK(r.app->screen() == hg::Screen::Prompt);
  r.tap(KEY_N);
  const auto* reply = r.sys.last("prompt.reply");
  CHECK(reply != nullptr);
  if (reply) CHECK_EQ((*reply)["answer"].as_string(), std::string("no"));
  r.server(R"({"type":"choice","id":"c1","title":"Which?","options":["A","B","C"]})");
  r.advance(700);
  CHECK(r.app->screen() == hg::Screen::Choice);
  r.tap(KEY_3);
  const auto* pick = r.sys.last("choice.reply");
  CHECK(pick != nullptr);
  if (pick) CHECK_EQ((*pick)["index"].as_int(-1), 2);
}

TEST("keys: Ctrl+N starts a new session, F2 opens settings where F/X move and Enter selects") {
  czt::Rig r;
  r.online();
  r.key(KEY_LEFTCTRL, 1);
  r.tap(KEY_N);
  r.key(KEY_LEFTCTRL, 0);
  CHECK_EQ(r.sys.count("session.new"), 1u);
  r.tap(KEY_F2);
  CHECK(r.app->settings_open());
  CHECK(!r.keys->can_type());
  const std::string before = r.app->model().detail;
  r.tap(KEY_X);  // down, not a letter: nothing can be typed in the menu
  CHECK(!r.overlay.composing());
  CHECK(r.app->model().detail != before);
  r.tap(KEY_F2);
  CHECK(!r.app->settings_open());
}

TEST("keys: volume and brightness keys change the settings and say so") {
  czt::Rig r;
  r.online();
  r.app->console("set volume 50");
  r.tap(KEY_VOLUMEUP);
  CHECK(r.app->console("get volume").find("\"value\":\"60\"") != std::string::npos);
  r.tap(KEY_MUTE);
  CHECK(r.app->console("get volume").find("\"value\":\"0\"") != std::string::npos);
  r.tap(KEY_MUTE);
  CHECK(r.app->console("get volume").find("\"value\":\"60\"") != std::string::npos);
  r.tap(KEY_BRIGHTNESSDOWN);
  CHECK(!r.toasts.empty());
  r.tap(KEY_SYSRQ);
  CHECK_EQ(r.screenshots, 1);
}

TEST("keys: Fn+H shows the key page over the screen and any key closes it") {
  czt::Rig r;
  r.online();
  r.tap(KEY_HELP);
  CHECK(r.overlay.help_open());
  r.tap(KEY_DOWN);
  CHECK(r.overlay.help_open());
  r.tap(KEY_ESC);
  CHECK(!r.overlay.help_open());
}

// --- main loop and control socket --------------------------------------------

TEST("control: a command runs on the app thread and its reply comes back") {
  cz::MainLoop loop;
  const std::string sock = scratch("ctl") + "/control.sock";
  const auto app_thread = std::this_thread::get_id();
  bool on_app_thread = false;
  cz::ControlSocket ctl(loop, [&](const std::string& line) {
    on_app_thread = std::this_thread::get_id() == app_thread;
    return "@echo " + line;
  });
  CHECK(ctl.start(sock));
  std::string reply;
  std::thread client([&] { reply = cz::control_request(sock, "status now"); });
  for (int i = 0; i < 200 && reply.empty(); ++i) loop.run_once(10);
  client.join();
  CHECK_EQ(reply, std::string("@echo status now"));
  CHECK(on_app_thread);
  struct stat st{};
  CHECK(stat(sock.c_str(), &st) == 0);
  CHECK_EQ(st.st_mode & 0777, 0600u);
}

// --- network --------------------------------------------------------------------

TEST("network: a default route over wlan0 is up, loopback alone is not") {
  const std::string root = scratch("net");
  mkdir((root + "/proc").c_str(), 0700);
  mkdir((root + "/proc/net").c_str(), 0700);
  const std::string head = "Iface\tDestination\tGateway\tFlags\tRefCnt\tUse\tMetric\tMask\tMTU\tWindow\tIRTT\n";
  write_file(root + "/proc/net/route", head + "wlan0\t0024A8C0\t00000000\t0001\t0\t0\t600\t00FCFFFF\t0\t0\t0\n");
  write_file(root + "/proc/net/ipv6_route", "");
  CHECK(!cz::read_net_state(root).up);
  write_file(root + "/proc/net/route", head + "wlan0\t00000000\t0024A8C0\t0003\t0\t0\t600\t00000000\t0\t0\t0\n");
  const auto st = cz::read_net_state(root);
  CHECK(st.up);
  CHECK_EQ(st.detail, std::string("wlan0"));
}
