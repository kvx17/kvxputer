#pragma once

#include "gps_fix.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace app {

// Optional USB-monitor PCAPNG. Off unless WD Config enables it and a USB
// adapter is selected. Probe requests and client MACs stay off by default.
class CapturePcap {
public:
    CapturePcap() = default;
    ~CapturePcap();
    CapturePcap(const CapturePcap&) = delete;
    CapturePcap& operator=(const CapturePcap&) = delete;

    bool start(const std::string& ifname, const std::string& pcap_path, bool log_probes, bool log_clients,
               std::string& err);
    void set_gps(const platform::GpsSessionState& st, const std::string& when);
    void stop();
    bool running() const { return running_.load(); }

private:
    void thread_main(std::string ifname, std::string pcap_path, bool log_probes, bool log_clients);

    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};
    std::thread thr_;
    std::mutex mu_;
    platform::GpsSessionState gps_{};
    std::string gps_when_;
    std::string gps_sidecar_;
};

std::string wifi_captures_dir();

} // namespace app
