// Which of the program's two builds draws the screen (src/launcher.cpp): the one with the
// core's 5x7 font on 9 px lines, or the one with its 12x12 font for Chinese and Japanese on
// 13 px lines. English, German, Spanish and every other language of the narrow font keep
// the denser screens; Chinese and Japanese get the wide build. `display.font: "wide"` in the
// configuration asks for the wide build in every language (replies in Chinese or Japanese are
// then readable under an English or German interface, at the price of fewer lines).
#pragma once

#include <string>
#include <string_view>

namespace cz {

// What the narrow build's entry returns instead of running: start the wide one. Not an exit status.
inline constexpr int kOtherFont = 0x7A01;

// A language the narrow font cannot write.
bool language_needs_wide(std::string_view code);

// The language the screen was last in, kept in <state dir>/shown-language: with the
// `language` setting on auto the screen follows Hermes, which says its language only once
// the connection is up, and the app should start in the right build before that.
std::string read_shown_language(const std::string& state_dir);
void write_shown_language(const std::string& state_dir, std::string_view code);

// Whether the wide build is the one to run: `font` is the configuration's display.font
// ("auto" or "wide"), `language` the core's `language` setting ("en", "de", ..., "auto").
bool wide_font_wanted(const std::string& font, const std::string& language, const std::string& state_dir);

}  // namespace cz
