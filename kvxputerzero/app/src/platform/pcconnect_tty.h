#pragma once

#include <string>
#include <vector>

namespace platform {

struct PcConnectDevice {
    std::string port;
    std::string board;
    std::string mac;
    std::string version;
    std::string name;
    bool ready = false;
    std::vector<std::string> apps;
};

class PcConnectSession {
public:
    PcConnectSession() = default;
    ~PcConnectSession();
    PcConnectSession(const PcConnectSession&) = delete;
    PcConnectSession& operator=(const PcConnectSession&) = delete;

    bool open(const std::string& path, std::string& error);
    void close();
    bool is_open() const { return fd_ >= 0; }
    const std::string& port() const { return port_; }

    bool write_line(const std::string& line, std::string& error);
    // Returns empty string on timeout; sets hangup if the peer closed.
    std::string read_line(int timeout_ms, bool& hangup);

    bool hello(PcConnectDevice& out, std::string& error, int timeout_ms = 3000);
    bool ensure_ready(PcConnectDevice& out, std::string& error, int timeout_ms = 12000);
    bool stop(std::string& error);

private:
    int fd_{-1};
    std::string port_;
    std::string buf_;
};

std::vector<std::string> pcconnect_list_ports();
std::vector<PcConnectDevice> pcconnect_scan(std::string& error);

std::string json_get_string(const std::string& line, const char* key);
bool json_get_bool(const std::string& line, const char* key, bool fallback = false);
std::vector<std::string> json_get_string_array(const std::string& line, const char* key);

} // namespace platform
