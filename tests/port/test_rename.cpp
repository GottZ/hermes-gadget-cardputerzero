// The rename of the package from hermes-gadget-cz (0.1.0) to hermes-gadget
// (0.1.1): the first start takes over the old configuration and state
// directories, only where the app would use the default ones, and an update
// slot written by 0.1.0 is cleaned up under its old binary name.
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

#include "check.hpp"
#include "config.hpp"
#include "file_storage.hpp"
#include "updater.hpp"

namespace {

// A fresh directory under the build tree.
std::string fresh(const std::string& name) {
  const std::string d = std::string(CZ_TEST_DIR) + "/rename/" + name;
  (void)!std::system(("rm -rf '" + d + "'").c_str());
  (void)!std::system(("mkdir -p '" + d + "'").c_str());
  return d;
}

// HOME and the XDG variables set for one test and put back afterwards.
struct EnvGuard {
  struct Saved {
    const char* name;
    bool had;
    std::string value;
  };
  std::vector<Saved> saved;
  EnvGuard() {
    for (const char* n : {"HOME", "XDG_CONFIG_HOME", "XDG_STATE_HOME"}) {
      const char* v = std::getenv(n);
      saved.push_back({n, v != nullptr, v ? v : ""});
    }
  }
  ~EnvGuard() {
    for (const auto& s : saved) {
      if (s.had) ::setenv(s.name, s.value.c_str(), 1);
      else ::unsetenv(s.name);
    }
  }
  void home(const std::string& h) {
    ::setenv("HOME", h.c_str(), 1);
    ::unsetenv("XDG_CONFIG_HOME");
    ::unsetenv("XDG_STATE_HOME");
  }
};

bool exists(const std::string& p) {
  struct stat st{};
  return ::lstat(p.c_str(), &st) == 0;
}

unsigned mode_of(const std::string& p) {
  struct stat st{};
  return ::stat(p.c_str(), &st) == 0 ? (st.st_mode & 07777) : 0u;
}

ino_t inode_of(const std::string& p) {
  struct stat st{};
  return ::stat(p.c_str(), &st) == 0 ? st.st_ino : 0;
}

std::string read_file(const std::string& p) {
  std::ifstream f(p);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

void write_private(const std::string& p, const std::string& text) {
  const int fd = ::open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) return;
  (void)!::write(fd, text.data(), text.size());
  ::close(fd);
  ::chmod(p.c_str(), 0600);
}

// What 0.1.0 left behind: a configuration with a token, and a state directory
// with the device key and an update slot, all 0700/0600.
void make_old_config(const std::string& base, const std::string& token) {
  cz::make_private_dir(base + "/hermes-gadget-cz");
  write_private(base + "/hermes-gadget-cz/config.json", "{\"server\": \"ws://h:8765/gadget\", \"token\": \"" + token + "\"}\n");
}

void make_old_state(const std::string& base) {
  cz::make_private_dir(base + "/hermes-gadget-cz");
  write_private(base + "/hermes-gadget-cz/device.key", "key-bytes");
  cz::make_private_dir(base + "/hermes-gadget-cz/updates");
}

}  // namespace

TEST("rename: the app's directories are called hermes-gadget, under HOME or the XDG bases") {
  EnvGuard env;
  const std::string home = fresh("names");
  env.home(home);
  CHECK_EQ(cz::config_base(), home + "/.config");
  CHECK_EQ(cz::state_base(), home + "/.local/state");
  CHECK_EQ(cz::default_config_path(), home + "/.config/hermes-gadget/config.json");
  CHECK_EQ(cz::default_state_dir(), home + "/.local/state/hermes-gadget");
  ::setenv("XDG_CONFIG_HOME", (home + "/xc").c_str(), 1);
  ::setenv("XDG_STATE_HOME", (home + "/xs").c_str(), 1);
  CHECK_EQ(cz::default_config_path(), home + "/xc/hermes-gadget/config.json");
  CHECK_EQ(cz::default_state_dir(), home + "/xs/hermes-gadget");
}

TEST("rename: only the old directories: both are moved, contents and modes kept, nothing of them logged") {
  EnvGuard env;
  const std::string home = fresh("only-old");
  env.home(home);
  const std::string cbase = home + "/.config", sbase = home + "/.local/state";
  make_old_config(cbase, "secret-token-4711");
  make_old_state(sbase);
  const ino_t cfg_ino = inode_of(cbase + "/hermes-gadget-cz"), state_ino = inode_of(sbase + "/hermes-gadget-cz");

  std::vector<std::string> notes;
  const std::string cfg = cz::resolve_config_path("", true, notes);
  CHECK_EQ(cfg, cbase + "/hermes-gadget/config.json");
  CHECK(!exists(cbase + "/hermes-gadget-cz"));
  CHECK_EQ(inode_of(cbase + "/hermes-gadget"), cfg_ino);  // renamed, not copied
  CHECK_EQ(mode_of(cbase + "/hermes-gadget"), 0700u);
  CHECK_EQ(mode_of(cfg), 0600u);
  cz::Config c;
  CHECK(cz::load_config(cfg, c, nullptr));
  CHECK_EQ(c.token, std::string("secret-token-4711"));
  CHECK_EQ(c.server, std::string("ws://h:8765/gadget"));

  const std::string state = cz::resolve_state_dir("", true, notes);
  CHECK_EQ(state, sbase + "/hermes-gadget");
  CHECK(!exists(sbase + "/hermes-gadget-cz"));
  CHECK_EQ(inode_of(state), state_ino);
  CHECK_EQ(mode_of(state), 0700u);
  CHECK_EQ(mode_of(state + "/device.key"), 0600u);
  CHECK_EQ(read_file(state + "/device.key"), std::string("key-bytes"));
  CHECK_EQ(mode_of(state + "/updates"), 0700u);

  CHECK_EQ(notes.size(), size_t{2});  // one line per move
  for (const auto& n : notes) {
    CHECK(n.find("hermes-gadget-cz") != std::string::npos);
    CHECK(n.find("secret-token-4711") == std::string::npos);
    CHECK(n.find("key-bytes") == std::string::npos);
  }
  // The second start finds the new directories: nothing more to do.
  notes.clear();
  CHECK_EQ(cz::resolve_config_path("", true, notes), cfg);
  CHECK_EQ(cz::resolve_state_dir("", true, notes), state);
  CHECK(notes.empty());
}

TEST("rename: both directories: the new ones win and the old ones stay as they are") {
  EnvGuard env;
  const std::string home = fresh("both");
  env.home(home);
  const std::string cbase = home + "/.config", sbase = home + "/.local/state";
  make_old_config(cbase, "old-token");
  make_old_state(sbase);
  cz::make_private_dir(cbase + "/hermes-gadget");
  write_private(cbase + "/hermes-gadget/config.json", "{\"token\": \"new-token\"}\n");
  cz::make_private_dir(sbase + "/hermes-gadget");
  write_private(sbase + "/hermes-gadget/device.key", "new-key");

  std::vector<std::string> notes;
  const std::string cfg = cz::resolve_config_path("", true, notes);
  const std::string state = cz::resolve_state_dir("", true, notes);
  CHECK_EQ(cfg, cbase + "/hermes-gadget/config.json");
  CHECK_EQ(state, sbase + "/hermes-gadget");
  CHECK(notes.empty());
  CHECK_EQ(read_file(cfg), std::string("{\"token\": \"new-token\"}\n"));
  CHECK_EQ(read_file(state + "/device.key"), std::string("new-key"));
  CHECK(read_file(cbase + "/hermes-gadget-cz/config.json").find("old-token") != std::string::npos);
  CHECK_EQ(read_file(sbase + "/hermes-gadget-cz/device.key"), std::string("key-bytes"));
}

TEST("rename: only the new directories, or none: nothing is moved or created") {
  EnvGuard env;
  const std::string home = fresh("only-new");
  env.home(home);
  const std::string cbase = home + "/.config", sbase = home + "/.local/state";
  std::vector<std::string> notes;
  // A first install: no directory at all, and resolving creates none.
  CHECK_EQ(cz::resolve_config_path("", true, notes), cbase + "/hermes-gadget/config.json");
  CHECK_EQ(cz::resolve_state_dir("", true, notes), sbase + "/hermes-gadget");
  CHECK(!exists(cbase));
  CHECK(!exists(sbase));
  // Only the new ones.
  cz::make_private_dir(cbase + "/hermes-gadget");
  write_private(cbase + "/hermes-gadget/config.json", "{}\n");
  cz::make_private_dir(sbase + "/hermes-gadget");
  CHECK_EQ(cz::resolve_config_path("", true, notes), cbase + "/hermes-gadget/config.json");
  CHECK_EQ(cz::resolve_state_dir("", true, notes), sbase + "/hermes-gadget");
  CHECK(notes.empty());
  CHECK(!exists(cbase + "/hermes-gadget-cz"));
  CHECK(!exists(sbase + "/hermes-gadget-cz"));
  CHECK_EQ(read_file(cbase + "/hermes-gadget/config.json"), std::string("{}\n"));
}

TEST("rename: --config and --state-dir (or state_dir in the file) leave the old default directories alone") {
  EnvGuard env;
  const std::string home = fresh("override");
  env.home(home);
  const std::string cbase = home + "/.config", sbase = home + "/.local/state";
  make_old_config(cbase, "user-token");
  make_old_state(sbase);
  const std::string own = fresh("override-own");
  std::vector<std::string> notes;
  CHECK_EQ(cz::resolve_config_path(own + "/config.json", true, notes), own + "/config.json");
  CHECK_EQ(cz::resolve_state_dir(own + "/state", true, notes), own + "/state");
  CHECK(notes.empty());
  CHECK(exists(cbase + "/hermes-gadget-cz/config.json"));
  CHECK(exists(sbase + "/hermes-gadget-cz/device.key"));
  CHECK(!exists(cbase + "/hermes-gadget"));
  CHECK(!exists(sbase + "/hermes-gadget"));
  CHECK(!exists(own + "/state"));  // resolving creates nothing
  // Each override only covers its own directory: the other default still moves.
  CHECK_EQ(cz::resolve_state_dir("", true, notes), sbase + "/hermes-gadget");
  CHECK_EQ(notes.size(), size_t{1});
  CHECK(exists(cbase + "/hermes-gadget-cz/config.json"));
  CHECK(!exists(sbase + "/hermes-gadget-cz"));
}

TEST("rename: with XDG_CONFIG_HOME and XDG_STATE_HOME the move happens there, not under HOME") {
  EnvGuard env;
  const std::string home = fresh("xdg");
  env.home(home);
  make_old_config(home + "/.config", "home-token");
  make_old_state(home + "/.local/state");
  const std::string xc = home + "/xdg-config", xs = home + "/xdg-state";
  make_old_config(xc, "xdg-token");
  make_old_state(xs);
  ::setenv("XDG_CONFIG_HOME", xc.c_str(), 1);
  ::setenv("XDG_STATE_HOME", xs.c_str(), 1);
  std::vector<std::string> notes;
  const std::string cfg = cz::resolve_config_path("", true, notes);
  const std::string state = cz::resolve_state_dir("", true, notes);
  CHECK_EQ(cfg, xc + "/hermes-gadget/config.json");
  CHECK_EQ(state, xs + "/hermes-gadget");
  CHECK_EQ(notes.size(), size_t{2});
  CHECK(read_file(cfg).find("xdg-token") != std::string::npos);
  CHECK(!exists(xc + "/hermes-gadget-cz"));
  CHECK(!exists(xs + "/hermes-gadget-cz"));
  CHECK(exists(home + "/.config/hermes-gadget-cz/config.json"));
  CHECK(exists(home + "/.local/state/hermes-gadget-cz/device.key"));
  CHECK(!exists(home + "/.config/hermes-gadget"));
  CHECK(!exists(home + "/.local/state/hermes-gadget"));
}

TEST("rename: an update slot started by 0.1.0 uses the old directories in place and moves nothing") {
  EnvGuard env;
  const std::string home = fresh("slot");
  env.home(home);
  const std::string cbase = home + "/.config", sbase = home + "/.local/state";
  make_old_config(cbase, "slot-token");
  make_old_state(sbase);
  std::vector<std::string> notes;
  CHECK_EQ(cz::resolve_config_path("", false, notes), cbase + "/hermes-gadget-cz/config.json");
  CHECK_EQ(cz::resolve_state_dir("", false, notes), sbase + "/hermes-gadget-cz");
  CHECK(notes.empty());
  CHECK(!exists(cbase + "/hermes-gadget"));
  CHECK(!exists(sbase + "/hermes-gadget"));
  // Once the new directories exist (the 0.1.1 package moved them), a slot uses those.
  CHECK_EQ(cz::resolve_state_dir("", true, notes), sbase + "/hermes-gadget");
  CHECK_EQ(cz::resolve_state_dir("", false, notes), sbase + "/hermes-gadget");
}

TEST("rename: while 0.1.0 still runs (its state lock held) nothing moves; the old directories stay in use") {
  EnvGuard env;
  const std::string home = fresh("running");
  env.home(home);
  const std::string cbase = home + "/.config", sbase = home + "/.local/state";
  make_old_config(cbase, "running-token");
  make_old_state(sbase);
  // The old app holds <state>/lock (flock on its own open file, as main.cpp does).
  const int held = ::open((sbase + "/hermes-gadget-cz/lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  CHECK(held >= 0);
  CHECK(::flock(held, LOCK_EX | LOCK_NB) == 0);
  std::vector<std::string> notes;
  CHECK_EQ(cz::resolve_config_path("", true, notes), cbase + "/hermes-gadget-cz/config.json");
  CHECK_EQ(cz::resolve_state_dir("", true, notes), sbase + "/hermes-gadget-cz");
  CHECK(!exists(cbase + "/hermes-gadget"));
  CHECK(!exists(sbase + "/hermes-gadget"));
  CHECK_EQ(notes.size(), size_t{2});  // said once per directory, nothing of the contents
  for (const auto& n : notes) CHECK(n.find("running-token") == std::string::npos);
  // It has quit: the next start moves both.
  ::close(held);
  notes.clear();
  CHECK_EQ(cz::resolve_config_path("", true, notes), cbase + "/hermes-gadget/config.json");
  CHECK_EQ(cz::resolve_state_dir("", true, notes), sbase + "/hermes-gadget");
  CHECK_EQ(notes.size(), size_t{2});
  CHECK(!exists(sbase + "/hermes-gadget-cz"));
}

TEST("rename: the update slot's binary is called hermes-gadget; a slot 0.1.0 left is removed whole") {
  const std::string d = fresh("slots");
  CHECK_EQ(cz::slot_binary(d, "0.2.0"), d + "/slots/0.2.0/hermes-gadget");
  // 0.1.0 stored its slots under the old binary name; the package 0.1.1 replaces such a slot.
  cz::make_private_dir(d + "/slots");
  cz::make_private_dir(d + "/slots/0.1.0");
  write_private(d + "/slots/0.1.0/hermes-gadget-cz", "old binary");
  cz::SlotState st;
  st.current = "0.1.0";
  CHECK(cz::write_slot_state(d, st));
  const auto boot = cz::choose_boot(d, "0.1.1");
  CHECK(boot.exec_path.empty());
  CHECK(!exists(d + "/slots/0.1.0"));
}
