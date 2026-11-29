#pragma once

#include <functional>
#include <string>
#include <vector>

namespace platform {

// Resolve the kvxputerzero-netdiag helper (installed path, else next to the exe).
std::string netdiag_path();

// Launch the helper with args (e.g. {"dhcp","eth0"} or {"arp","eth0","10.0.0.0/24"})
// and stream its stdout lines to on_line until it exits or *cancel. Blocking:
// call from a worker thread. Returns false if the helper could not be launched.
bool run_netdiag(const std::vector<std::string>& args,
                 const std::function<void(const std::string&)>& on_line, const bool* cancel);

} // namespace platform
