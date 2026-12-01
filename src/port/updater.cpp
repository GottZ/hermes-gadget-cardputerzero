#include "updater.hpp"

#include <elf.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <fstream>
#include <sstream>

#include "file_storage.hpp"
#include "hg/json.hpp"

namespace cz {
namespace {

constexpr uint8_t kImageMagic = 0xE9;          // esp_image_header_t.magic (what plugin/ota.py checks)
constexpr uint32_t kAppDescMagic = 0xABCD5432;  // esp_app_desc_t.magic_word at offset 32
constexpr size_t kDescOffset = 32;
constexpr size_t kHeaderBytes = kDescOffset + 256;
constexpr char kProject[] = "hermes_gadget";
constexpr char kBoardTag[] = "HGBOARD=";
constexpr char kPayloadTag[] = "CZPAYLOAD1";

void put_u32(std::vector<uint8_t>& v, size_t at, uint32_t x) {
  for (int i = 0; i < 4; ++i) v[at + i] = static_cast<uint8_t>(x >> (8 * i));
}
uint32_t get_u32(const std::vector<uint8_t>& v, size_t at) {
  uint32_t x = 0;
  for (int i = 0; i < 4; ++i) x |= uint32_t{v[at + i]} << (8 * i);
  return x;
}
std::string cstr(const std::vector<uint8_t>& v, size_t at, size_t max) {
  std::string s;
  for (size_t i = at; i < v.size() && i < at + max && v[i]; ++i) s.push_back(static_cast<char>(v[i]));
  return s;
}

bool write_file_atomic(const std::string& path, const uint8_t* data, size_t len, mode_t mode) {
  const std::string tmp = path + ".tmp";
  int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
  if (fd < 0) return false;
  size_t off = 0;
  while (off < len) {
    ssize_t n = ::write(fd, data + off, len - off);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) {
      ::close(fd);
      ::unlink(tmp.c_str());
      return false;
    }
    off += static_cast<size_t>(n);
  }
  const bool ok = ::fsync(fd) == 0 && ::fchmod(fd, mode) == 0;
  ::close(fd);
  if (!ok || ::rename(tmp.c_str(), path.c_str()) != 0) {
    ::unlink(tmp.c_str());
    return false;
  }
  return true;
}

void remove_tree(const std::string& path) {
  // Only ever called on <update dir>/slots/<version>: one file and its directory.
  // A slot 0.1.0 stored holds the binary under the package's old name.
  ::unlink((path + "/hermes-gadget").c_str());
  ::unlink((path + "/hermes-gadget-cz").c_str());
  ::rmdir(path.c_str());
}

}  // namespace

std::vector<uint8_t> make_envelope(const std::string& version, const std::string& board,
                                   const std::vector<uint8_t>& payload) {
  std::vector<uint8_t> v(kHeaderBytes, 0);
  v[0] = kImageMagic;
  put_u32(v, kDescOffset, kAppDescMagic);
  std::memcpy(&v[48], version.data(), std::min<size_t>(version.size(), 31));
  std::memcpy(&v[80], kProject, sizeof(kProject) - 1);
  const std::string tag = std::string(kBoardTag) + board;
  v.insert(v.end(), tag.begin(), tag.end());
  v.push_back(0);
  v.insert(v.end(), kPayloadTag, kPayloadTag + sizeof(kPayloadTag) - 1);
  v.push_back(0);
  const uint64_t n = payload.size();
  for (int i = 0; i < 8; ++i) v.push_back(static_cast<uint8_t>(n >> (8 * i)));
  v.insert(v.end(), payload.begin(), payload.end());
  return v;
}

bool parse_envelope(const std::vector<uint8_t>& image, Envelope& out, std::string& error) {
  if (image.size() < kHeaderBytes || image[0] != kImageMagic || get_u32(image, kDescOffset) != kAppDescMagic) {
    error = "not a Hermes Gadget update image";
    return false;
  }
  if (cstr(image, 80, 32) != kProject) {
    error = "the image is not Hermes Gadget firmware";
    return false;
  }
  out.version = cstr(image, 48, 32);
  size_t at = kHeaderBytes;
  if (image.size() < at + sizeof(kBoardTag) || std::memcmp(&image[at], kBoardTag, sizeof(kBoardTag) - 1) != 0) {
    error = "the image has no board tag";
    return false;
  }
  out.board = cstr(image, at + sizeof(kBoardTag) - 1, 64);
  at += sizeof(kBoardTag) - 1 + out.board.size() + 1;
  if (image.size() < at + sizeof(kPayloadTag) + 8 ||
      std::memcmp(&image[at], kPayloadTag, sizeof(kPayloadTag) - 1) != 0) {
    error = "the image carries no app for this port";
    return false;
  }
  at += sizeof(kPayloadTag);
  uint64_t n = 0;
  for (int i = 0; i < 8; ++i) n |= uint64_t{image[at + i]} << (8 * i);
  at += 8;
  if (n != image.size() - at) {
    error = "the payload length does not match the image";
    return false;
  }
  out.payload.assign(image.begin() + static_cast<std::ptrdiff_t>(at), image.end());
  return true;
}

bool elf_for_this_cpu(const std::vector<uint8_t>& elf, std::string& error) {
  if (elf.size() < sizeof(Elf64_Ehdr) || std::memcmp(elf.data(), ELFMAG, SELFMAG) != 0 ||
      elf[EI_CLASS] != ELFCLASS64) {
    error = "the payload is not a 64-bit executable";
    return false;
  }
  Elf64_Ehdr h;
  std::memcpy(&h, elf.data(), sizeof(h));
#if defined(__aarch64__)
  const uint16_t want = EM_AARCH64;
#elif defined(__x86_64__)
  const uint16_t want = EM_X86_64;
#else
  const uint16_t want = h.e_machine;
#endif
  if (h.e_machine != want || (h.e_type != ET_EXEC && h.e_type != ET_DYN)) {
    error = "the payload is built for another CPU";
    return false;
  }
  return true;
}

bool version_greater(const std::string& a, const std::string& b) {
  std::istringstream sa(a), sb(b);
  std::string pa, pb;
  for (;;) {
    const bool ha = static_cast<bool>(std::getline(sa, pa, '.')), hb = static_cast<bool>(std::getline(sb, pb, '.'));
    if (!ha && !hb) return false;
    const long na = ha ? std::strtol(pa.c_str(), nullptr, 10) : 0, nb = hb ? std::strtol(pb.c_str(), nullptr, 10) : 0;
    if (na != nb) return na > nb;
  }
}

std::string slot_binary(const std::string& dir, const std::string& version) {
  return dir + "/slots/" + version + "/hermes-gadget";
}

bool read_slot_state(const std::string& dir, SlotState& st) {
  std::ifstream f(dir + "/state.json");
  if (!f) return false;
  std::stringstream ss;
  ss << f.rdbuf();
  hg::json::Value v;
  if (!hg::json::parse(ss.str(), v) || !v.is_object()) return false;
  st.current = v["current"].as_string();
  st.pending = v["pending"].as_string();
  st.attempts = static_cast<int>(v["attempts"].as_int(0));
  return true;
}

bool write_slot_state(const std::string& dir, const SlotState& st) {
  hg::json::Value v = hg::json::Value::object();
  v.set("current", st.current).set("pending", st.pending).set("attempts", st.attempts);
  const std::string text = v.dump() + "\n";
  return make_private_dir(dir) &&
         write_file_atomic(dir + "/state.json", reinterpret_cast<const uint8_t*>(text.data()), text.size(), 0600);
}

BootChoice choose_boot(const std::string& dir, const std::string& packaged_version) {
  BootChoice c;
  SlotState st;
  if (!read_slot_state(dir, st)) return c;
  bool changed = false;
  if (!st.pending.empty()) {
    if (st.attempts >= 1) {  // the last start on probation never confirmed: drop it
      c.note = "update " + st.pending + " did not reach Hermes; back to the previous version";
      remove_tree(dir + "/slots/" + st.pending);
      st.pending.clear();
      st.attempts = 0;
      changed = true;
    } else if (::access(slot_binary(dir, st.pending).c_str(), X_OK) == 0) {
      st.attempts = 1;
      write_slot_state(dir, st);
      c.exec_path = slot_binary(dir, st.pending);
      c.pending = true;
      c.note = "starting update " + st.pending + " on probation";
      return c;
    } else {
      st.pending.clear();
      changed = true;
    }
  }
  if (!st.current.empty()) {
    if (version_greater(st.current, packaged_version) && ::access(slot_binary(dir, st.current).c_str(), X_OK) == 0) {
      c.exec_path = slot_binary(dir, st.current);
      c.note = "running update " + st.current;
    } else {  // the package is as new or newer (a store update): it wins
      if (c.note.empty()) c.note = "the installed package " + packaged_version + " replaces update " + st.current;
      remove_tree(dir + "/slots/" + st.current);
      st.current.clear();
      changed = true;
    }
  }
  if (changed) write_slot_state(dir, st);
  return c;
}

SlotUpdater::SlotUpdater(std::string dir, std::string board, bool pending, std::vector<std::string> relaunch_argv)
    : dir_(std::move(dir)), board_(std::move(board)), pending_(pending), relaunch_(std::move(relaunch_argv)) {}

bool SlotUpdater::begin(size_t size, std::string& error) {
  abort();
  if (size > kCapacity) {
    error = "the image is larger than the update slot";
    return false;
  }
  if (!make_private_dir(dir_)) {
    error = "cannot create " + dir_;
    return false;
  }
  fd_ = ::open((dir_ + "/incoming.part").c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd_ < 0) {
    error = std::string("cannot write the update: ") + std::strerror(errno);
    return false;
  }
  expected_ = size;
  got_ = 0;
  return true;
}

bool SlotUpdater::write(const uint8_t* data, size_t len, std::string& error) {
  if (fd_ < 0 || got_ + len > expected_) {
    error = "unexpected update data";
    return false;
  }
  size_t off = 0;
  while (off < len) {
    ssize_t n = ::write(fd_, data + off, len - off);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) {
      error = std::string("writing the update failed: ") + std::strerror(errno);
      return false;
    }
    off += static_cast<size_t>(n);
  }
  got_ += len;
  return true;
}

bool SlotUpdater::finish(std::string& error) {
  if (fd_ < 0) {
    error = "no update in progress";
    return false;
  }
  ::close(fd_);
  fd_ = -1;
  const std::string part = dir_ + "/incoming.part";
  std::ifstream f(part, std::ios::binary);
  std::vector<uint8_t> image((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  ::unlink(part.c_str());
  Envelope env;
  if (!parse_envelope(image, env, error)) return false;
  if (env.board != board_) {
    error = "the image is for " + env.board + ", not " + board_;
    return false;
  }
  if (env.version.empty() || env.version.find('/') != std::string::npos || env.version[0] == '.') {
    error = "the image has no usable version";
    return false;
  }
  if (!elf_for_this_cpu(env.payload, error)) return false;
  const std::string slot = dir_ + "/slots/" + env.version;
  if (!make_private_dir(slot) || !write_file_atomic(slot_binary(dir_, env.version), env.payload.data(), env.payload.size(), 0700)) {
    error = "cannot store the update";
    return false;
  }
  SlotState st;
  read_slot_state(dir_, st);
  st.pending = env.version;
  st.attempts = 0;
  if (!write_slot_state(dir_, st)) {
    error = "cannot record the update";
    return false;
  }
  installed_ = env.version;
  return true;
}

void SlotUpdater::abort() {
  if (fd_ >= 0) {
    ::close(fd_);
    fd_ = -1;
    ::unlink((dir_ + "/incoming.part").c_str());
  }
}

void SlotUpdater::restart() {
  if (relaunch_.empty()) return;
  std::vector<char*> argv;
  for (auto& a : relaunch_) argv.push_back(a.data());
  argv.push_back(nullptr);
  ::execv(argv[0], argv.data());
  // execv only returns on failure: leave, and the next start picks the slot.
  std::_Exit(75);
}

void SlotUpdater::confirm() {
  if (!pending_) return;
  pending_ = false;
  SlotState st;
  if (!read_slot_state(dir_, st) || st.pending.empty()) return;
  const std::string old = st.current;
  st.current = st.pending;
  st.pending.clear();
  st.attempts = 0;
  write_slot_state(dir_, st);
  if (!old.empty() && old != st.current) remove_tree(dir_ + "/slots/" + old);
}

}  // namespace cz
