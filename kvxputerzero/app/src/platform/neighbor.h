#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace platform {

struct NeighborInfo {
    bool valid{false};
    std::string sw, port, pdesc, mgmt, poe, sduplex, eap, src;
    int nvlan{-1}, vvlan{-1}, sspeed{-1};
};

// Runs the kvxputerzero-netdiag `lldp` helper and parses its NBR snapshot lines.
// Needs the helper installed + granted cap_net_raw. Desktop/ungranted: start()
// fails with an error and running() stays false.
class NeighborListener {
public:
    NeighborListener() = default;
    ~NeighborListener();

    NeighborListener(const NeighborListener&) = delete;
    NeighborListener& operator=(const NeighborListener&) = delete;

    bool start(const std::string& iface, std::string& error);
    void stop();
    bool running() const { return running_.load(); }

    NeighborInfo snapshot() const;

private:
    void thread_main(int rfd);

    std::thread thr_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_{false};
    int pid_{-1};
    mutable std::mutex mu_;
    NeighborInfo info_;
    std::string start_error_;
};

} // namespace platform
