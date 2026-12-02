#include "font_choice.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <cstdio>

namespace cz {
namespace {

std::string shown_path(const std::string& state_dir) { return state_dir + "/shown-language"; }

}  // namespace

bool language_needs_wide(std::string_view code) { return code == "zh" || code == "ja"; }

std::string read_shown_language(const std::string& state_dir) {
  std::string out;
  if (std::FILE* f = std::fopen(shown_path(state_dir).c_str(), "re")) {
    char buf[16];
    const size_t n = std::fread(buf, 1, sizeof(buf), f);
    std::fclose(f);
    out.assign(buf, n);
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
  }
  // A code is two or three lower-case letters; anything else is not ours.
  if (out.size() < 2 || out.size() > 3) return {};
  for (char c : out)
    if (c < 'a' || c > 'z') return {};
  return out;
}

void write_shown_language(const std::string& state_dir, std::string_view code) {
  if (read_shown_language(state_dir) == code) return;
  const std::string path = shown_path(state_dir), tmp = path + ".tmp";
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) return;
  const std::string line = std::string(code) + "\n";
  const bool ok = ::write(fd, line.data(), line.size()) == static_cast<ssize_t>(line.size());
  ::close(fd);
  if (ok) ::rename(tmp.c_str(), path.c_str());
  else ::unlink(tmp.c_str());
}

bool wide_font_wanted(const std::string& font, const std::string& language, const std::string& state_dir) {
  if (font == "wide") return true;
  return language_needs_wide(language == "auto" ? read_shown_language(state_dir) : language);
}

}  // namespace cz
