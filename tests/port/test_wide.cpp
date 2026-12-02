// The wide build: the core's 12x12 font for Chinese and Japanese on 13 px lines
// (src/launcher.cpp). The port's own screens have a second set of numbers there
// (src/port/metrics.hpp); these pictures hold them.
#include <linux/input-event-codes.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "check.hpp"
#include "font_choice.hpp"
#include "harness.hpp"
#include "hg/font.hpp"
#include "hg/i18n.hpp"
#include "png.hpp"
#include "setup.hpp"
#include "text/strings.hpp"

using cz::Str;
using hg::i18n::Lang;

namespace {

struct NoProbe : cz::ConnectionProbe {
  void start(const std::string&, const std::string&, Done) override {}
  void cancel() override {}
};

// Compares the panel's picture with tests/golden/<name>.png; CZ_UPDATE_GOLDEN=1 rewrites it.
bool golden(czt::Rig& r, const std::string& name) {
  const std::string path = std::string(CZ_GOLDEN_DIR) + "/" + name + ".png";
  const auto px = r.panel.snapshot();
  if (std::getenv("CZ_UPDATE_GOLDEN")) return cz::write_png_rgb565(path, px.data(), 320, 170, false);
  std::vector<uint8_t> rgb;
  int w = 0, h = 0;
  if (!cz::read_png_rgb(path, rgb, w, h) || w != 320 || h != 170) return false;
  const std::string actual = std::string(CZ_TEST_DIR) + "/" + name + ".actual.png";
  for (size_t i = 0; i < px.size(); ++i) {
    const uint16_t c = static_cast<uint16_t>(((rgb[i * 3] >> 3) << 11) | ((rgb[i * 3 + 1] >> 2) << 5) | (rgb[i * 3 + 2] >> 3));
    if (c != px[i]) {
      cz::write_png_rgb565(actual, px.data(), 320, 170, false);
      std::printf("  golden %s differs at pixel %zu; actual in %s\n", name.c_str(), i, actual.c_str());
      return false;
    }
  }
  return true;
}

// The rig in `lang`, as the app keeps the port's language beside the core's.
void speak(czt::Rig& r, Lang lang) {
  r.app->console(std::string("set language ") + hg::i18n::info(lang).code);
  cz::set_language(r.app->language());
  r.advance(100);
}

}  // namespace

TEST("wide: this build has the 12x12 font and offers Chinese and Japanese") {
  CHECK_EQ(hg::font::kCellHeight, 13);
  CHECK(hg::i18n::parse("zh") == Lang::Zh);
  CHECK(hg::i18n::parse("ja") == Lang::Ja);
  CHECK(hg::font::drawable(U'设') && hg::font::drawable(U'読') && hg::font::drawable(U'ー'));
  czt::Rig r;
  r.online();
  speak(r, Lang::Ja);
  CHECK(r.app->language() == Lang::Ja);
  CHECK_EQ(std::string(cz::tr(Str::KeysTitle)), std::string(cz::translation(Lang::Ja, Str::KeysTitle)));
  cz::set_language(Lang::En);
}

TEST("wide golden: the home screen and the settings in Chinese") {
  czt::Rig r;
  r.online();
  speak(r, Lang::Zh);
  r.advance(500);
  CHECK(golden(r, "wide-ready-zh"));
  CHECK(r.app->open_settings());
  r.advance(600);
  CHECK(golden(r, "wide-settings-zh"));
  cz::set_language(Lang::En);
}

TEST("wide golden: the composer and the key page in Japanese") {
  czt::Rig r;
  r.online();
  speak(r, Lang::Ja);
  r.overlay.open_composer(cz::tr(Str::ComposeTitle));
  CHECK(golden(r, "wide-composer-empty-ja"));
  for (char ch : std::string("Hello gadget")) r.overlay.insert(ch);
  CHECK(golden(r, "wide-composer-ja"));
  r.overlay.close();
  r.advance(100);
  r.overlay.open_help(cz::tr(Str::KeysPage));
  CHECK(golden(r, "wide-key-page-ja"));
  r.overlay.close();
  cz::set_language(Lang::En);
}

TEST("wide golden: the app menu, its question and the connection setup in Chinese") {
  czt::Rig r;
  r.online();
  speak(r, Lang::Zh);
  cz::AppMenu menu({});
  std::vector<cz::AppMenu::Entry> e;
  e.push_back({cz::tr(Str::MenuConnection), "ws://192.168.178.20:8765/gadget", nullptr, ""});
  e.push_back({cz::tr(Str::MenuSettings), cz::tr(Str::MenuSettingsDetail), nullptr, ""});
  e.push_back({cz::tr(Str::MenuForget), cz::tr(Str::MenuForgetDetail), nullptr, cz::tr(Str::MenuForgetConfirm)});
  e.push_back({cz::tr(Str::MenuKeys), cz::tr(Str::MenuKeysDetail), nullptr, ""});
  e.push_back({cz::tr(Str::MenuClose), cz::tr(Str::MenuCloseDetail), nullptr, ""});
  menu.open(std::move(e), "Hermes Gadget");
  r.overlay.open_page([&menu](hg::Canvas& c) { menu.paint(c); });
  CHECK(golden(r, "wide-menu-zh"));
  menu.key(cz::Key{KEY_3});
  r.overlay.page_changed();
  CHECK(menu.confirming());
  CHECK(golden(r, "wide-menu-question-zh"));

  NoProbe probe;
  cz::SetupScreen setup(probe, {});
  setup.open({"", "CardputerZero", ""}, true);
  r.overlay.open_page([&setup](hg::Canvas& c) { setup.paint(c); });
  CHECK(golden(r, "wide-setup-first-zh"));
  setup.key(cz::Key{KEY_DOWN});  // away from the address: its placeholder shows
  setup.key(cz::Key{KEY_DOWN});
  setup.key(cz::Key{KEY_DOWN});
  setup.key(cz::Key{KEY_ENTER});  // Test, with no address: says so
  r.overlay.page_changed();
  CHECK(golden(r, "wide-setup-error-zh"));
  r.overlay.close();
  cz::set_language(Lang::En);
}

TEST("wide golden: the start hint beside the core's hint in Japanese") {
  czt::Rig r;
  r.online();
  speak(r, Lang::Ja);
  r.advance(500);
  r.overlay.set_bar_text([&r] { return r.app->model().hint; });
  r.overlay.corner_hint(cz::tr(Str::StartHint), r.sys.clock, 6000);
  CHECK(golden(r, "wide-start-hint-ja"));
  cz::set_language(Lang::En);
}

TEST("wide golden: the profile grid on the keys in Japanese") {
  czt::Rig r;
  r.online(R"(,"profile":"default","profiles":[{"id":"default","name":"Hermes"},{"id":"ops","name":"Ops"},)"
           R"({"id":"home","name":"Home"}])");
  speak(r, Lang::Ja);
  r.tap(KEY_F12);
  CHECK(r.app->profile_picker_open());
  r.tap(KEY_DOWN);
  r.advance(100);
  CHECK(golden(r, "wide-profile-grid-ja"));
  r.tap(KEY_ESC);
  CHECK(!r.app->profile_picker_open());
  cz::set_language(Lang::En);
}
