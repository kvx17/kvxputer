#pragma once

#include <functional>
#include <string>

namespace platform {

struct PingReply {
    int seq{0};
    bool lost{false};
    double rtt_ms{0.0};
};

// Streams replies from the system `ping` binary (no raw socket / root needed).
// Blocking: call from a worker thread. `on_reply` fires per sequence as ping
// prints it. Setting *cancel true SIGTERMs the child promptly.
void run_ping(const std::string& host, const std::string& iface, int count,
              const std::function<void(const PingReply&)>& on_reply, const bool* cancel);

} // namespace platform
