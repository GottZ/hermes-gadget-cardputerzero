// The start hint: "Fn+H for hotkeys" at the right end of the hint bar for a moment
// (Overlay::corner_hint), and the German text of the port's own screens.
#include <linux/input-event-codes.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "check.hpp"
#include "harness.hpp"
#include "hg/canvas.hpp"
#include "hg/i18n.hpp"
#include "png.hpp"
#include "setup.hpp"
#include "text/strings.hpp"

using cz::Str;
using hg::i18n::Lang;

namespace {

constexpr uint16_t kAccent = hg::rgb565(242, 179, 61);

// Accent-coloured pixels in the hint bar's rows, from column `x0` on.
int accent_in_bar(czt::Rig& r, int x0 = 0) {
  const auto px = r.panel.snapshot();
  int n = 0;
  for (int y = 170 - 11; y < 170; ++y)
    for (int x = x0; x < 320; ++x) n += px[static_cast<size_t>(y * 320 + x)] == kAccent;
  return n;
}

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

}  // namespace

TEST("start hint: at the right end of the hint bar for its time, then the core's bar again") {
  czt::Rig r;
  r.online();
  r.advance(500);
  CHECK_EQ(accent_in_bar(r), 0);
  r.overlay.set_bar_text([&r] { return r.app->model().hint; });
  r.overlay.corner_hint(cz::tr(Str::StartHint), r.sys.clock, 6000);
  CHECK(r.overlay.corner_hint_showing());
  CHECK(accent_in_bar(r, 200) > 40);      // the words, in the right third
  CHECK_EQ(accent_in_bar(r) - accent_in_bar(r, 200), 0);  // and only there
  CHECK(golden(r, "start-hint"));
  r.advance(5500);
  CHECK(r.overlay.corner_hint_showing());
  CHECK(accent_in_bar(r, 200) > 40);  // the core's own redraws in between leave it up
  r.advance(600);
  CHECK(!r.overlay.corner_hint_showing());
  r.advance(100);
  CHECK_EQ(accent_in_bar(r), 0);  // the core has its bar back
}

TEST("start hint: a notice or a screen of the overlay covers it, and it is back while its time runs") {
  czt::Rig r;
  r.online();
  r.advance(500);
  r.overlay.corner_hint("Fn+H for hotkeys", r.sys.clock, 6000);
  r.overlay.toast("Volume 60%", r.sys.clock, 1000);
  CHECK_EQ(accent_in_bar(r, 200), 0);  // the toast's own accent line is above the bar's rows
  r.advance(1200);
  CHECK(accent_in_bar(r, 200) > 40);
  r.overlay.open_help("Keys\nTAB\ttalk");
  CHECK_EQ(accent_in_bar(r, 200), 0);
  r.overlay.close();
  r.advance(100);
  CHECK(accent_in_bar(r, 200) > 40);
  r.advance(6000);
  CHECK(!r.overlay.corner_hint_showing());
}

TEST("start hint: a long hint of the core's is shortened, not drawn under it") {
  czt::Rig r;
  r.online();
  r.advance(500);
  r.overlay.set_bar_text([] { return std::string("a hint of the core's that is as long as the whole bar is"); });
  r.overlay.corner_hint("Fn+H for hotkeys", r.sys.clock, 6000);
  // Nothing but the bar's colour in the divider's column and the padding left of the words.
  const auto px = r.panel.snapshot();
  const int words = hg::Canvas::text_width("Fn+H for hotkeys", 1), x_words = 320 - 6 - words;
  const uint16_t bar = px[static_cast<size_t>(169 * 320 + x_words - 3)];
  for (int y = 170 - 11; y < 170; ++y)
    for (int x = x_words - 5; x < x_words; ++x)
      if (x != x_words - 6) CHECK_EQ(px[static_cast<size_t>(y * 320 + x)], bar);
}

TEST("german: the port's own screens speak the core's language") {
  czt::Rig r;
  r.online();
  r.app->console("set language de");
  cz::set_language(r.app->language());
  r.advance(200);
  CHECK(r.app->language() == Lang::De);
  r.tap(KEY_VOLUMEUP);
  CHECK(!r.toasts.empty() && r.toasts.back().rfind("Lautst", 0) == 0);
  r.overlay.open_composer(cz::tr(Str::ComposeTitle));
  CHECK(golden(r, "composer-empty-de"));
  r.overlay.close();
  r.advance(100);
  r.overlay.open_help(cz::tr(Str::KeysPage));
  CHECK(golden(r, "key-page-de"));
  r.overlay.close();
  r.advance(100);
  CHECK(r.app->open_settings());
  r.advance(600);
  CHECK(golden(r, "settings-de"));
  cz::set_language(Lang::En);
}
