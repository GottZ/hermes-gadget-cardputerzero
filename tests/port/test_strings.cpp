// The port's own text (src/text/strings.hpp): every translation is complete, keeps the
// placeholders, is written in characters the build's font has, and fits where it is drawn on
// the 320x170 screen. Built twice: against the narrow build (English, German) and against the
// wide one (Chinese and Japanese too, a character of the 12x12 font being two columns).
#include <set>
#include <string>
#include <vector>

#include "check.hpp"
#include "hg/canvas.hpp"
#include "hg/font.hpp"
#include "hg/i18n.hpp"
#include "text/strings.hpp"

using cz::Str;
using hg::i18n::Lang;

namespace {

std::vector<Lang> translations() {
  std::vector<Lang> out = {Lang::De};
#if HG_CJK_FONT
  out.push_back(Lang::Zh);
  out.push_back(Lang::Ja);
#endif
  return out;
}

std::vector<Lang> languages() {
  std::vector<Lang> out = translations();
  out.insert(out.begin(), Lang::En);
  return out;
}

std::vector<Str> all_strings() {
  std::vector<Str> out;
  for (size_t i = 0; i < cz::kStrCount; ++i) out.push_back(static_cast<Str>(i));
  return out;
}

std::string placeholders(std::string_view s) {
  std::set<char> found;
  for (size_t i = 0; i + 2 < s.size(); ++i)
    if (s[i] == '{' && s[i + 1] >= '0' && s[i + 1] <= '9' && s[i + 2] == '}') found.insert(s[i + 1]);
  return std::string(found.begin(), found.end());
}

int cols(std::string_view s) { return static_cast<int>(hg::font::length(s)); }

// The text with its placeholder filled the longest way it is filled.
std::string filled(Lang lang, Str id) {
  std::string_view arg;
  switch (id) {
    case Str::Volume:
    case Str::Brightness: arg = "100"; break;
    case Str::AddrBadChar: arg = "!"; break;
    case Str::SetupTesting: arg = "ws://192.168.178.123:8765/gadget"; break;  // an address at home
    default: break;
  }
  return hg::i18n::format(cz::tr_in(lang, id), {arg});
}

std::string code(Lang lang) { return hg::i18n::info(lang).code; }

// A translation must fit `limit` columns where the English does.
void check_fits(Lang lang, Str id, int limit, const char* where) {
  const std::string en = filled(Lang::En, id), t = filled(lang, id);
  if (cols(en) <= limit && cols(t) > limit)
    check::fail(__FILE__, __LINE__, code(lang) + " \"" + t + "\" (" + std::to_string(cols(t)) + ") does not fit the " +
                                        std::to_string(limit) + " columns of " + where);
}

constexpr int kW = 320;

}  // namespace

TEST("strings: English is the catalogue's own text, and a language without a table falls back to it") {
  CHECK_EQ(std::string(cz::tr_in(Lang::En, Str::KeysTitle)), std::string("Keys"));
  CHECK_EQ(std::string(cz::tr_in(Lang::De, Str::KeysTitle)), std::string("Tasten"));
  CHECK_EQ(std::string(cz::tr_in(Lang::Es, Str::KeysTitle)), std::string("Keys"));  // no Spanish table yet
  for (Str id : all_strings()) {
    CHECK(*cz::english(id));
    for (size_t l = 0; l < hg::i18n::kLangCount; ++l) CHECK(*cz::tr_in(static_cast<Lang>(l), id));
  }
  // The language the screens are in follows what the app sets.
  cz::set_language(Lang::De);
  CHECK_EQ(std::string(cz::tr(Str::Muted)), std::string("Stumm"));
  CHECK_EQ(cz::tr(Str::Volume, {"60"}), std::string("Lautstärke 60%"));
  cz::set_language(Lang::En);
  CHECK_EQ(cz::tr(Str::Volume, {"60"}), std::string("Volume 60%"));
}

TEST("strings: each translation is complete and keeps the English placeholders") {
  for (Lang lang : translations()) {
    for (Str id : all_strings()) {
      const char* t = cz::translation(lang, id);
      if (!t) {
        check::fail(__FILE__, __LINE__, code(lang) + " has no text for \"" + cz::english(id) + "\"");
        continue;
      }
      if (placeholders(t) != placeholders(cz::english(id)))
        check::fail(__FILE__, __LINE__, code(lang) + " \"" + t + "\" does not use the placeholders of \"" + cz::english(id) + "\"");
    }
  }
}

TEST("strings: a translation is written in characters the font has") {
  // As written, not as drawn: what the font lacks would be drawn as '?'.
  for (Lang lang : translations()) {
    for (Str id : all_strings()) {
      const char* written = cz::translation(lang, id);
      if (!written) continue;
      const std::string_view t = written;
      for (size_t i = 0; i < t.size();) {
        const size_t at = i;
        const char32_t cp = hg::font::next(t, i);
        if (cp == '\n' || cp == '\t' || hg::font::drawable(cp)) continue;
        check::fail(__FILE__, __LINE__, code(lang) + " \"" + std::string(t) + "\" has \"" + std::string(t.substr(at, i - at)) +
                                            "\", which the font does not draw");
      }
    }
  }
}

TEST("strings: one-line text fits its place on the 320x170 screen") {
  // A notice over the hint bar is centred on the whole width.
  const Str kNotices[] = {Str::PhotoKeys, Str::PhotoSent, Str::PhotoSendingQuestion, Str::PhotoDropped, Str::PhotoNotConnected,
                          Str::PhotoNothingHeard, Str::Volume, Str::Muted, Str::Brightness, Str::NoAudioDevice,
                          Str::NoMicrophone, Str::NewSession, Str::NotConnected, Str::ScreenshotSaved,
                          Str::ScreenshotFailed, Str::StuckHint, Str::NoNetwork};
  // Footers and the setup's status line start 6 px in.
  const Str kFooters[] = {Str::ComposeFooter, Str::PhotoAskFooterMic, Str::PhotoAskFooter, Str::MenuFooter,
                          Str::SetupKeysAddress, Str::SetupKeysField, Str::SetupKeysButtonsFirst, Str::SetupKeysButtons};
  const Str kStatus[] = {Str::SetupTesting, Str::SetupNotSaved, Str::AddrEmpty, Str::AddrSpaces, Str::AddrScheme,
                         Str::AddrV6Bracket, Str::AddrV6Port, Str::AddrV6Bad, Str::AddrBadChar, Str::AddrNoHost,
                         Str::AddrBadPort, Str::TestOk, Str::TestBadToken, Str::TestNoAnswer, Str::FailInvalid,
                         Str::FailDns, Str::FailRefused, Str::FailUnreachable, Str::FailTimeout, Str::FailNoTls,
                         Str::FailTls, Str::FailNotPlugin};
  // A header's title shares its line with what stands at the right end ("1000/1000", "Esc back").
  const Str kTitles[] = {Str::ComposeTitle, Str::PhotoAskTitle, Str::KeysTitle, Str::SetupTitleFirst, Str::SetupTitle};
  // Drawn at twice the size: the composer's and the address field's placeholder.
  const Str kDouble[] = {Str::ComposePlaceholder, Str::PhotoAskTypeOrSpeak, Str::PhotoAskType};
  const Str kMenuLabels[] = {Str::MenuConnection, Str::MenuSettings, Str::MenuForget, Str::MenuKeys, Str::MenuClose};
  const Str kMenuDetails[] = {Str::MenuNotSet, Str::MenuSettingsDetail, Str::MenuForgetDetail, Str::MenuKeysDetail,
                              Str::MenuCloseDetail};
  for (Lang lang : translations()) {
    for (Str id : kNotices) check_fits(lang, id, kW / 6, "a notice");
    for (Str id : kFooters) check_fits(lang, id, (kW - 6) / 6, "a footer");
    for (Str id : kStatus) check_fits(lang, id, 52, "the setup's status line");
    for (Str id : kTitles) check_fits(lang, id, 40, "a header");
    for (Str id : kDouble) check_fits(lang, id, 24, "a placeholder at twice the size");
    for (Str id : kMenuLabels) check_fits(lang, id, (kW - 8) / 6 - 2, "a menu entry");
    for (Str id : kMenuDetails) check_fits(lang, id, (kW - 20) / 6, "a menu entry's second line");
    check_fits(lang, Str::KeysBack, 12, "the key page's header");
    check_fits(lang, Str::MenuYesNo, (kW - 36) / 6, "the menu's question");
    check_fits(lang, Str::StartHint, 20, "the corner of the hint bar");
    // The address field's placeholder: twice the size in the narrow build, plain in the wide one.
    check_fits(lang, Str::SetupAddressHint, HG_CJK_FONT ? 50 : 24, "the address field");
  }
}

TEST("strings: the setup's token label and its three buttons fit one line each") {
  for (Lang lang : languages()) {
    for (Str shown : {Str::SetupTokenHide, Str::SetupTokenShow}) {
      const std::string label = std::string(cz::tr_in(lang, Str::SetupToken)) + "  " + cz::tr_in(lang, shown);
      if (cols(label) > (kW - 6) / 6) check::fail(__FILE__, __LINE__, code(lang) + " \"" + label + "\" is wider than the screen");
    }
    int x = 6;  // SetupScreen::paint: 8 px of padding each side of a button, 6 px between
    for (Str b : {Str::SetupTest, Str::SetupSave, Str::SetupCancel}) x += hg::Canvas::text_width(cz::tr_in(lang, b), 1) + 16 + 6;
    if (x - 6 > kW) check::fail(__FILE__, __LINE__, code(lang) + ": the setup's buttons are " + std::to_string(x - 6) + " px wide");
  }
}

TEST("strings: the question before forgetting the pairing fits its box") {
  for (Lang lang : languages()) {
    const auto lines = hg::wrap_text(cz::tr_in(lang, Str::MenuForgetConfirm), (kW - 36) / 6);
    if (lines.size() > 3)
      check::fail(__FILE__, __LINE__, code(lang) + ": the question takes " + std::to_string(lines.size()) + " lines, the box has 3");
  }
}

TEST("strings: the key page has its two columns in every language") {
  // Overlay::paint_help: keys at 6 px, what they do at 102 px (108 px in the wide build).
  const int second = HG_CJK_FONT ? 108 : 102;
  const int left_max = 15, right_max = (kW - second) / 6;
  for (Lang lang : languages()) {
    const std::string page = cz::tr_in(lang, Str::KeysPage);
    size_t start = 0;
    int line = 0;
    while (start <= page.size()) {
      size_t end = page.find('\n', start);
      if (end == std::string::npos) end = page.size();
      const std::string row = page.substr(start, end - start);
      const size_t tab = row.find('\t');
      if (line == 0) {
        CHECK(tab == std::string::npos);  // the heading
      } else if (tab == std::string::npos || row.find('\t', tab + 1) != std::string::npos) {
        check::fail(__FILE__, __LINE__, code(lang) + " key page: \"" + row + "\" is not key, tab, text");
      } else {
        if (cols(row.substr(0, tab)) > left_max)
          check::fail(__FILE__, __LINE__, code(lang) + " key page: \"" + row.substr(0, tab) + "\" runs into the second column");
        if (cols(row.substr(tab + 1)) > right_max)
          check::fail(__FILE__, __LINE__, code(lang) + " key page: \"" + row.substr(tab + 1) + "\" runs off the screen");
      }
      ++line;
      start = end + 1;
    }
    CHECK(line >= 20);  // every key of the English page has its line
  }
}
