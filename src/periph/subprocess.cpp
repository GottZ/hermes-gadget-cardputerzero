#include "periph/subprocess.hpp"

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <utility>

#include "periph/common.hpp"

extern char** environ;

namespace cz::periph {

Subprocess& Subprocess::operator=(Subprocess&& other) noexcept {
  if (this != &other) {
    terminate();
    pid_ = std::exchange(other.pid_, -1);
    out_fd_ = std::exchange(other.out_fd_, -1);
    err_fd_ = std::exchange(other.err_fd_, -1);
    status_ = std::exchange(other.status_, -1);
    err_tail_ = std::move(other.err_tail_);
  }
  return *this;
}

bool Subprocess::start(const std::vector<std::string>& argv, unsigned flags, std::string& error,
                       const std::vector<std::string>& env) {
  terminate();
  status_ = -1;
  err_tail_.clear();
  if (argv.empty() || argv[0].empty()) {
    error = "no program given";
    return false;
  }
  int out_pipe[2] = {-1, -1}, err_pipe[2] = {-1, -1};
  auto close_pipe = [](int p[2]) {
    for (int i = 0; i < 2; ++i)
      if (p[i] >= 0) ::close(p[i]);
  };
  if ((flags & kPipeStdout) && ::pipe2(out_pipe, O_CLOEXEC) != 0) {
    error = std::string("pipe: ") + std::strerror(errno);
    return false;
  }
  if ((flags & kPipeStderr) && ::pipe2(err_pipe, O_CLOEXEC) != 0) {
    error = std::string("pipe: ") + std::strerror(errno);
    close_pipe(out_pipe);
    return false;
  }

  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  if (flags & kPipeStdout) posix_spawn_file_actions_adddup2(&fa, out_pipe[1], STDOUT_FILENO);
  else posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
  if (flags & kPipeStderr) posix_spawn_file_actions_adddup2(&fa, err_pipe[1], STDERR_FILENO);
  else posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY, 0);

  posix_spawnattr_t attr;
  posix_spawnattr_init(&attr);
  sigset_t empty, defaults;
  sigemptyset(&empty);
  sigemptyset(&defaults);
  for (int sig : {SIGPIPE, SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGCHLD, SIGUSR1, SIGUSR2, SIGALRM})
    sigaddset(&defaults, sig);
  posix_spawnattr_setsigmask(&attr, &empty);
  posix_spawnattr_setsigdefault(&attr, &defaults);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);

  std::vector<char*> args;
  args.reserve(argv.size() + 1);
  for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
  args.push_back(nullptr);

  // The environment: the inherited one with `env` laid over it.
  std::vector<std::string> env_store;
  std::vector<char*> envp;
  char** use_env = environ;
  if (!env.empty()) {
    for (char** e = environ; e && *e; ++e) {
      const std::string_view entry(*e);
      const std::string_view key = entry.substr(0, entry.find('='));
      bool overridden = false;
      for (const auto& o : env)
        if (std::string_view(o).substr(0, o.find('=')) == key) overridden = true;
      if (!overridden) env_store.emplace_back(entry);
    }
    for (const auto& o : env) env_store.push_back(o);
    for (auto& s : env_store) envp.push_back(s.data());
    envp.push_back(nullptr);
    use_env = envp.data();
  }

  pid_t pid = -1;
  const bool search = argv[0].find('/') == std::string::npos;
  const int rc = search ? ::posix_spawnp(&pid, argv[0].c_str(), &fa, &attr, args.data(), use_env)
                        : ::posix_spawn(&pid, argv[0].c_str(), &fa, &attr, args.data(), use_env);
  posix_spawn_file_actions_destroy(&fa);
  posix_spawnattr_destroy(&attr);
  // The write ends belong to the child now.
  if (out_pipe[1] >= 0) ::close(out_pipe[1]);
  if (err_pipe[1] >= 0) ::close(err_pipe[1]);
  if (rc != 0) {
    error = "cannot start " + argv[0] + ": " + std::strerror(rc);
    if (out_pipe[0] >= 0) ::close(out_pipe[0]);
    if (err_pipe[0] >= 0) ::close(err_pipe[0]);
    return false;
  }
  pid_ = pid;
  out_fd_ = out_pipe[0];
  err_fd_ = err_pipe[0];
  for (int fd : {out_fd_, err_fd_})
    if (fd >= 0) ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
  return true;
}

void Subprocess::close_stdout() {
  if (out_fd_ >= 0) ::close(out_fd_);
  out_fd_ = -1;
}

void Subprocess::close_fds() {
  if (err_fd_ >= 0) drain_stderr();
  close_stdout();
  if (err_fd_ >= 0) ::close(err_fd_);
  err_fd_ = -1;
}

bool Subprocess::poll_exit() {
  if (pid_ <= 0) return true;
  int st = 0;
  const pid_t r = ::waitpid(pid_, &st, WNOHANG);
  if (r == pid_) {
    status_ = st;
    pid_ = -1;
    return true;
  }
  if (r < 0 && errno == ECHILD) {
    // Reaped elsewhere (SIGCHLD ignored by the app): gone, status unknown.
    status_ = -1;
    pid_ = -1;
    return true;
  }
  return false;
}

bool Subprocess::wait_exit(int timeout_ms) {
  const uint64_t deadline = mono_ms() + static_cast<uint64_t>(timeout_ms < 0 ? 0 : timeout_ms);
  while (true) {
    if (poll_exit()) return true;
    if (mono_ms() >= deadline) return false;
    ::usleep(5000);
  }
}

std::string Subprocess::describe_exit() const {
  if (status_ < 0) return "exit status unknown";
  if (WIFEXITED(status_)) return "exit " + std::to_string(WEXITSTATUS(status_));
  if (WIFSIGNALED(status_)) return "signal " + std::to_string(WTERMSIG(status_));
  return "status " + std::to_string(status_);
}

void Subprocess::terminate(int sig, int grace_ms) {
  if (pid_ > 0 && !poll_exit()) {
    ::kill(pid_, sig);
    if (!wait_exit(grace_ms)) {
      ::kill(pid_, SIGKILL);
      int st = 0;
      while (::waitpid(pid_, &st, 0) < 0 && errno == EINTR) {
      }
      status_ = st;
      pid_ = -1;
    }
  }
  close_fds();
}

void Subprocess::drain_stderr() {
  if (err_fd_ < 0) return;
  char buf[1024];
  while (true) {
    const ssize_t n = ::read(err_fd_, buf, sizeof(buf));
    if (n > 0) {
      err_tail_.append(buf, static_cast<size_t>(n));
      if (err_tail_.size() > kTailBytes) err_tail_.erase(0, err_tail_.size() - kTailBytes);
      continue;
    }
    if (n < 0 && errno == EINTR) continue;
    break;  // EAGAIN, EOF or an error: nothing more right now
  }
}

std::string Subprocess::stderr_last_line() const {
  std::string_view t = trim(err_tail_);
  const size_t nl = t.find_last_of('\n');
  if (nl != std::string_view::npos) t = t.substr(nl + 1);
  return std::string(trim(t));
}

bool run_command(const std::vector<std::string>& argv, int timeout_ms, std::string& error) {
  Subprocess p;
  if (!p.start(argv, Subprocess::kNone, error)) return false;
  if (!p.wait_exit(timeout_ms)) {
    p.terminate();
    error = argv[0] + " did not finish within " + std::to_string(timeout_ms) + " ms";
    return false;
  }
  const int st = p.exit_status();
  if (st >= 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) return true;
  error = argv[0] + " failed (" + p.describe_exit() + ")";
  return false;
}

}  // namespace cz::periph
