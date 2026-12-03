#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace platform {

struct WifiAp {
    std::string ssid;
    std::string bssid;
    int channel{-1};
    int rssi{-127};
    bool open{false};
    std::string security;     // open | other
    std::string security_raw; // nmcli text, e.g. WPA2
};

// Uses `nmcli` when available. Desktop without NM returns a clear error.
std::vector<WifiAp> wifi_scan(std::string& error, bool* cancel = nullptr);

bool wifi_connect_open(const std::string& ssid, std::string& error);

// Passphrase is passed to nmcli on the command line; never written to a world-readable file.
bool wifi_connect_psk(const std::string& ssid, const std::string& psk, std::string& error);

bool wifi_disconnect(std::string& error);
bool wifi_radio_off(std::string& error);

// Soft AP / hotspot via nmcli. Password must be at least 8 characters.
bool wifi_start_hotspot(const std::string& ssid, const std::string& psk, std::string& error);
bool wifi_stop_hotspot(std::string& error);

// Active Wi-Fi association details for the AP Info card (nmcli).
struct WifiLinkInfo {
    bool associated{false};
    std::string ssid;
    std::string bssid;
    std::string device;
    std::string connection; // NM connection name (for secrets lookup)
    int channel{-1};
    int frequency_mhz{-1};
    int signal{-1}; // 0-100 from nmcli
    std::string security;
    std::string bitrate;
    std::string mode;
};
WifiLinkInfo wifi_active_link();

// Saved PSK for an active connection. Empty if open/unknown. Never writes to disk.
std::string wifi_connection_psk(const std::string& connection_name);

} // namespace platform
