#include "periph/common.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <ctime>

namespace cz::periph {

std::string path_join(std::string_view root, std::string_view rel) {
  while (!rel.empty() && rel.front() == '/') rel.remove_prefix(1);
  std::string out(root);
  while (!out.empty() && out.back() == '/') out.pop_back();
  out += '/';
  out += rel;
  return out;
}

std::optional<std::string> read_text(const std::string& path, size_t max_bytes) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return std::nullopt;
  std::string out;
  char buf[4096];
  bool ok = true;
  while (out.size() < max_bytes) {
    const ssize_t n = ::read(fd, buf, std::min(sizeof(buf), max_bytes - out.size()));
    if (n < 0) {
      if (errno == EINTR) continue;
      ok = false;
      break;
    }
    if (n == 0) break;
    out.append(buf, static_cast<size_t>(n));
  }
  ::close(fd);
  if (!ok) return std::nullopt;
  return out;
}

std::string_view trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r'))
    s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r'))
    s.remove_suffix(1);
  return s;
}

std::optional<std::string> read_line(const std::string& path) {
  auto text = read_text(path, 4096);
  if (!text) return std::nullopt;
  std::string_view v(*text);
  const size_t nl = v.find('\n');
  if (nl != std::string_view::npos) v = v.substr(0, nl);
  return std::string(trim(v));
}

std::optional<int64_t> parse_int(std::string_view s) {
  s = trim(s);
  if (s.empty() || s.size() > 30) return std::nullopt;
  std::string tmp(s);
  char* end = nullptr;
  errno = 0;
  const long long v = std::strtoll(tmp.c_str(), &end, 10);
  if (errno != 0 || end == tmp.c_str() || *end != '\0') return std::nullopt;
  return static_cast<int64_t>(v);
}

std::optional<double> parse_double(std::string_view s) {
  s = trim(s);
  if (s.empty() || s.size() > 60) return std::nullopt;
  std::string tmp(s);
  char* end = nullptr;
  errno = 0;
  const double v = std::strtod(tmp.c_str(), &end);
  if (errno != 0 || end == tmp.c_str() || *end != '\0' || !std::isfinite(v)) return std::nullopt;
  return v;
}

std::optional<int64_t> read_int(const std::string& path) {
  auto line = read_line(path);
  if (!line) return std::nullopt;
  return parse_int(*line);
}

std::optional<double> read_double(const std::string& path) {
  auto line = read_line(path);
  if (!line) return std::nullopt;
  return parse_double(*line);
}

bool write_text(const std::string& path, std::string_view text) {
  // O_TRUNC as a shell redirection does: sysfs ignores it, a regular file (tests) needs it.
  const int fd = ::open(path.c_str(), O_WRONLY | O_TRUNC | O_CLOEXEC);
  if (fd < 0) return false;
  size_t done = 0;
  bool ok = true;
  while (done < text.size()) {
    const ssize_t n = ::write(fd, text.data() + done, text.size() - done);
    if (n < 0) {
      if (errno == EINTR) continue;
      ok = false;
      break;
    }
    done += static_cast<size_t>(n);
  }
  if (::close(fd) != 0) ok = false;
  return ok;
}

std::vector<std::string> list_dir(const std::string& path) {
  std::vector<std::string> out;
  DIR* d = ::opendir(path.c_str());
  if (!d) return out;
  while (const dirent* e = ::readdir(d)) {
    const std::string_view n(e->d_name);
    if (n == "." || n == "..") continue;
    out.emplace_back(n);
  }
  ::closedir(d);
  std::sort(out.begin(), out.end());
  return out;
}

bool is_executable(const std::string& path) {
  struct stat st {};
  if (::stat(path.c_str(), &st) != 0) return false;
  return S_ISREG(st.st_mode) && ::access(path.c_str(), X_OK) == 0;
}

std::string find_iio_device(std::string_view root, std::string_view name) {
  const std::string base = path_join(root, "sys/bus/iio/devices");
  for (const auto& entry : list_dir(base)) {
    if (entry.rfind("iio:device", 0) != 0) continue;
    const std::string dir = base + "/" + entry;
    auto n = read_line(dir + "/name");
    if (n && *n == name) return dir;
  }
  return {};
}

std::string find_input_device(std::string_view root, std::string_view name) {
  const std::string base = path_join(root, "sys/class/input");
  for (const auto& entry : list_dir(base)) {
    if (entry.rfind("event", 0) != 0) continue;
    auto n = read_line(base + "/" + entry + "/device/name");
    if (n && *n == name) return path_join(root, "dev/input/" + entry);
  }
  return {};
}

uint64_t mono_ms() {
  timespec ts{};
  ::clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000u + static_cast<uint64_t>(ts.tv_nsec) / 1000000u;
}

}  // namespace cz::periph
