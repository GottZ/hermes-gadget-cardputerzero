#include "network.hpp"

#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <fstream>
#include <sstream>

namespace cz {

NetState read_net_state(const std::string& root) {
  NetState st;
  {
    std::ifstream f(root + "/proc/net/route");
    std::string line;
    std::getline(f, line);  // header
    while (std::getline(f, line)) {
      std::istringstream ss(line);
      std::string iface, dest, gw;
      unsigned flags = 0;
      ss >> iface >> dest >> gw >> std::hex >> flags;
      if (dest == "00000000" && (flags & 0x1) && iface != "lo") {
        st.up = true;
        st.detail = iface;
        return st;
      }
    }
  }
  std::ifstream f6(root + "/proc/net/ipv6_route");
  std::string line;
  while (std::getline(f6, line)) {
    std::istringstream ss(line);
    std::string dest, dlen, src, slen, next, metric, ref, use, flags, iface;
    ss >> dest >> dlen >> src >> slen >> next >> metric >> ref >> use >> flags >> iface;
    if (dest == "00000000000000000000000000000000" && dlen == "00" && iface != "lo" &&
        (std::stoul(flags.empty() ? "0" : flags, nullptr, 16) & 0x1)) {
      st.up = true;
      st.detail = iface;
      return st;
    }
  }
  return st;
}

std::string current_wifi_ssid() {
  // nmcli without a shell; "yes:<ssid>" marks the active network.
  int out[2];
  if (pipe(out) != 0) return {};
  const pid_t pid = fork();
  if (pid < 0) {
    close(out[0]);
    close(out[1]);
    return {};
  }
  if (pid == 0) {
    dup2(out[1], 1);
    close(out[0]);
    close(out[1]);
    execlp("nmcli", "nmcli", "-t", "-f", "active,ssid", "dev", "wifi", static_cast<char*>(nullptr));
    _exit(127);
  }
  close(out[1]);
  std::string text;
  char buf[512];
  ssize_t n;
  while ((n = read(out[0], buf, sizeof(buf))) > 0 && text.size() < 64 * 1024) text.append(buf, static_cast<size_t>(n));
  close(out[0]);
  int status = 0;
  waitpid(pid, &status, 0);
  std::istringstream ss(text);
  std::string line;
  while (std::getline(ss, line))
    if (line.rfind("yes:", 0) == 0) return line.substr(4);
  return {};
}

}  // namespace cz
