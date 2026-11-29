#pragma once

#include <functional>
#include <string>

namespace platform {

struct TraceHop {
    int ttl{0};
    std::string ip;      // responder IP, empty on timeout
    double rtt_ms{0.0};
    bool timeout{false};
    bool reached{false}; // destination reached (port unreachable)
};

// UDP-probe traceroute using IP_RECVERR / MSG_ERRQUEUE — no root, no traceroute
// binary. Blocking: call from a worker thread; *cancel true stops it. Emits one
// hop per TTL via on_hop; stops at the destination or after several silent hops.
void run_traceroute(const std::string& host, const std::string& iface, int max_hops,
                    const std::function<void(const TraceHop&)>& on_hop, const bool* cancel);

} // namespace platform
