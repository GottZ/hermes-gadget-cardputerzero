// Whether the network is up, for App::on_network. The CardputerZero's Wi-Fi
// belongs to the OS (NetworkManager, set up in the launcher's settings or its
// first-start wizard), so the app only watches for a default route.
#pragma once

#include <cstdint>
#include <string>

namespace cz {

struct NetState {
  bool up = false;
  std::string detail;  // the interface carrying the default route
};

// Reads <root>/proc/net/route and <root>/proc/net/ipv6_route.
NetState read_net_state(const std::string& root = "");

// The Wi-Fi network the device is on (NetworkManager), or empty.
std::string current_wifi_ssid();

}  // namespace cz
