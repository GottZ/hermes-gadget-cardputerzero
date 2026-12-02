// Which of the program's two builds draws the screen (src/port/font_choice.hpp).
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <fstream>
#include <string>

#include "check.hpp"
#include "font_choice.hpp"

namespace {

std::string fresh_dir(const char* name) {
  const std::string dir = std::string(CZ_TEST_DIR) + "/" + name;
  ::unlink((dir + "/shown-language").c_str());
  ::mkdir(dir.c_str(), 0700);
  return dir;
}

}  // namespace

TEST("font: Chinese and Japanese need the wide build, the other languages do not") {
  CHECK(cz::language_needs_wide("zh"));
  CHECK(cz::language_needs_wide("ja"));
  for (const char* code : {"en", "es", "de", "auto", "", "zh-hant"}) CHECK(!cz::language_needs_wide(code));
}

TEST("font: the language setting decides, and display.font wide overrides it") {
  const std::string dir = fresh_dir("font-setting");
  CHECK(!cz::wide_font_wanted("auto", "en", dir));
  CHECK(!cz::wide_font_wanted("auto", "de", dir));
  CHECK(cz::wide_font_wanted("auto", "zh", dir));
  CHECK(cz::wide_font_wanted("auto", "ja", dir));
  CHECK(cz::wide_font_wanted("wide", "en", dir));
  CHECK(!cz::wide_font_wanted("something else", "de", dir));  // an unknown value is "auto"
}

TEST("font: with the language on auto, the one last shown decides until Hermes says its own") {
  const std::string dir = fresh_dir("font-auto");
  CHECK(!cz::wide_font_wanted("auto", "auto", dir));  // nothing shown yet: English
  CHECK_EQ(cz::read_shown_language(dir), std::string());
  cz::write_shown_language(dir, "ja");
  CHECK_EQ(cz::read_shown_language(dir), std::string("ja"));
  CHECK(cz::wide_font_wanted("auto", "auto", dir));
  CHECK(!cz::wide_font_wanted("auto", "de", dir));  // a fixed language does not look at the file
  cz::write_shown_language(dir, "de");
  CHECK(!cz::wide_font_wanted("auto", "auto", dir));
  struct stat st {};
  CHECK(::stat((dir + "/shown-language").c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
}

TEST("font: a shown-language file that is not a language code is ignored") {
  const std::string dir = fresh_dir("font-junk");
  for (const char* junk : {"", "j", "japanese", "JA", "z h", "../x"}) {
    std::ofstream(dir + "/shown-language") << junk;
    CHECK_EQ(cz::read_shown_language(dir), std::string());
    CHECK(!cz::wide_font_wanted("auto", "auto", dir));
  }
  std::ofstream(dir + "/shown-language") << "zh\n";
  CHECK_EQ(cz::read_shown_language(dir), std::string("zh"));
}
