#include "file_storage.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <fstream>
#include <sstream>

#include "hg/json.hpp"

namespace cz {

bool make_private_dir(const std::string& dir) {
  if (dir.empty()) return false;
  std::string partial;
  size_t pos = 0;
  while (pos != std::string::npos) {
    pos = dir.find('/', pos + 1);
    partial = dir.substr(0, pos);
    if (partial.empty()) continue;
    struct stat st{};
    if (stat(partial.c_str(), &st) == 0) {
      if (!S_ISDIR(st.st_mode)) return false;
      continue;
    }
    if (mkdir(partial.c_str(), 0700) != 0 && errno != EEXIST) return false;
  }
  return true;
}

FileStorage::FileStorage(std::string dir) : dir_(std::move(dir)), path_(dir_ + "/device.json") {}

bool FileStorage::load(std::string* error) {
  std::lock_guard<std::mutex> lock(mu_);
  values_.clear();
  struct stat st{};
  if (stat(path_.c_str(), &st) != 0) {
    if (errno == ENOENT) return true;
    if (error) *error = path_ + ": " + std::strerror(errno);
    return false;
  }
  std::ifstream in(path_, std::ios::binary);
  if (!in) {
    if (error) *error = path_ + ": cannot be read";
    return false;
  }
  std::stringstream ss;
  ss << in.rdbuf();
  hg::json::Value doc;
  std::string err;
  if (!hg::json::parse(ss.str(), doc, &err) || !doc.is_object()) {
    if (error) *error = path_ + " is damaged (" + (err.empty() ? "not an object" : err) + "); restore it from a backup or move it aside to enroll as a new device";
    return false;
  }
  for (const auto& m : doc.members())
    if (m.second.is_string()) values_[m.first] = m.second.as_string();
  return true;
}

std::optional<std::string> FileStorage::get(std::string_view key) {
  std::lock_guard<std::mutex> lock(mu_);
  auto it = values_.find(key);
  if (it == values_.end()) return std::nullopt;
  return it->second;
}

bool FileStorage::set(std::string_view key, std::string_view value) {
  std::lock_guard<std::mutex> lock(mu_);
  auto it = values_.find(key);
  std::optional<std::string> old;
  if (it != values_.end()) {
    if (it->second == value) return true;
    old = it->second;
    it->second = std::string(value);
  } else {
    values_.emplace(std::string(key), std::string(value));
  }
  if (save_locked()) return true;
  // The contract: a failed set leaves the key as it was.
  if (old) values_[std::string(key)] = *old;
  else values_.erase(values_.find(key));
  return false;
}

void FileStorage::erase(std::string_view key) {
  std::lock_guard<std::mutex> lock(mu_);
  auto it = values_.find(key);
  if (it == values_.end()) return;
  values_.erase(it);
  save_locked();
}

bool FileStorage::save_locked() {
  if (!make_private_dir(dir_)) return false;
  hg::json::Value doc = hg::json::Value::object();
  for (const auto& kv : values_) doc.set(kv.first, kv.second);
  const std::string text = doc.dump() + "\n";
  const std::string tmp = path_ + ".tmp";
  int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) return false;
  size_t off = 0;
  while (off < text.size()) {
    ssize_t n = ::write(fd, text.data() + off, text.size() - off);
    if (n < 0) {
      if (errno == EINTR) continue;
      ::close(fd);
      ::unlink(tmp.c_str());
      return false;
    }
    off += static_cast<size_t>(n);
  }
  bool ok = ::fsync(fd) == 0;
  ok = ::close(fd) == 0 && ok;
  if (!ok || ::rename(tmp.c_str(), path_.c_str()) != 0) {
    ::unlink(tmp.c_str());
    return false;
  }
  int dfd = ::open(dir_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (dfd >= 0) {
    ::fsync(dfd);
    ::close(dfd);
  }
  return true;
}

}  // namespace cz
