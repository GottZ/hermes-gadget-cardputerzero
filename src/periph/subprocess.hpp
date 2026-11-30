// A child process started without a shell: argv goes to exec as it is, stdin is
// /dev/null, stdout and stderr optionally come back as non-blocking pipes. Used
// for the camera (rpicam-vid) and the power-off command.
//
// posix_spawn (glibc: clone(CLONE_VM | CLONE_VFORK) + exec) instead of a plain
// fork(): the parent's address space is not duplicated, which matters on a
// 352 MB device with a mapped framebuffer, and a failed exec is reported to the
// caller instead of surfacing as an exit status later. The child gets default
// signal dispositions and an empty signal mask, whatever the app set for itself
// (an ignored SIGPIPE would otherwise be inherited across exec).
//
// Every child is reaped: terminate() and the destructor wait for it, escalating
// to SIGKILL after a grace period, so no zombie is left behind.
#pragma once

#include <sys/types.h>

#include <csignal>
#include <string>
#include <vector>

namespace cz::periph {

class Subprocess {
 public:
  enum Flags : unsigned { kNone = 0, kPipeStdout = 1, kPipeStderr = 2 };

  Subprocess() = default;
  ~Subprocess() { terminate(); }
  Subprocess(const Subprocess&) = delete;
  Subprocess& operator=(const Subprocess&) = delete;
  Subprocess(Subprocess&& other) noexcept { *this = std::move(other); }
  Subprocess& operator=(Subprocess&& other) noexcept;

  // argv[0] is the program: a path, or a bare name looked up in PATH. `env`
  // adds or overrides NAME=value entries of the inherited environment.
  bool start(const std::vector<std::string>& argv, unsigned flags, std::string& error,
             const std::vector<std::string>& env = {});

  bool started() const { return pid_ > 0; }
  pid_t pid() const { return pid_; }
  int stdout_fd() const { return out_fd_; }
  int stderr_fd() const { return err_fd_; }
  void close_stdout();

  // Reaps the child if it has exited (non-blocking). True once it is gone; the
  // status is then in exit_status() (waitpid encoding; -1 when unknown).
  bool poll_exit();
  // Waits up to timeout_ms for the child to exit on its own.
  bool wait_exit(int timeout_ms);
  int exit_status() const { return status_; }
  // Human-readable "exit 0", "exit 3", "signal 15".
  std::string describe_exit() const;

  // Asks the child to end with `sig`, waits up to grace_ms, then SIGKILL; always
  // reaps it and closes the pipes. A no-op when there is no child.
  void terminate(int sig = SIGTERM, int grace_ms = 1000);

  // Reads whatever stderr holds right now (non-blocking) into a bounded tail.
  void drain_stderr();
  const std::string& stderr_tail() const { return err_tail_; }
  // The last non-empty line of the stderr tail.
  std::string stderr_last_line() const;

 private:
  void close_fds();
  pid_t pid_ = -1;
  int out_fd_ = -1;
  int err_fd_ = -1;
  int status_ = -1;
  std::string err_tail_;
  static constexpr size_t kTailBytes = 2048;
};

// Runs argv to completion (no pipes), at most timeout_ms, then terminates it.
// True when it exited with status 0; `error` says otherwise.
bool run_command(const std::vector<std::string>& argv, int timeout_ms, std::string& error);

}  // namespace cz::periph
