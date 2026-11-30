// hg::Storage on a file: the settings and the device identity (the 32-byte
// device key) as one JSON object in <state dir>/device.json. The directory is
// created 0700 and the file 0600; every change is written to a temporary file,
// fsync'd and renamed over the old one, so a power cut leaves either the old
// or the new contents, never a torn file. A file that exists but does not
// parse stops start-up (load() returns false) rather than silently minting a
// new device identity.
#pragma once

#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "hg/hal.hpp"

namespace cz {

class FileStorage final : public hg::Storage {
 public:
  explicit FileStorage(std::string dir);
  // Reads the file; true when it is absent (fresh device) or valid.
  bool load(std::string* error = nullptr);
  std::optional<std::string> get(std::string_view key) override;
  bool set(std::string_view key, std::string_view value) override;
  void erase(std::string_view key) override;
  const std::string& path() const { return path_; }

 private:
  bool save_locked();
  std::string dir_, path_;
  std::mutex mu_;
  std::map<std::string, std::string, std::less<>> values_;
};

// Creates `dir` (and parents) with mode 0700 when missing; false on failure.
bool make_private_dir(const std::string& dir);

}  // namespace cz
