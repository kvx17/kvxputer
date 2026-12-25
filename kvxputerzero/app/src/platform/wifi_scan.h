#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace platform {

// 802.11w / Protected Management Frames, from the RSN Capabilities bits.
// Unknown: the beacon's RSN IE was not available (no iw cache, truncated frame).
enum class WifiPmf : uint8_t { Unknown = 0, None, Optional, Required };

struct WifiAp {
    std::string ssid;
    std::string bssid;
    int channel{-1};
    int frequency_mhz{-1};
    int rssi{-127};
    bool open{false};
    std::string security;     // open | other
    std::string security_raw; // nmcli text, e.g. WPA2
    WifiPmf pmf{WifiPmf::Unknown};
    int last_seen_ms{-1}; // age from iw dump; -1 unknown
    std::string auth_detail; // ciphers + AKMs from iw
    std::string wps;
    std::string bss_load;
    std::string tsf;
    int beacon_interval{-1};
    std::string width;
    std::string generation; // n / ac / ax
    std::string country;
    std::string rates;
    std::string roam; // 802.11k/r/v flags
    std::string iw_stanza; // BSS text from iw scan dump
};

// "none" / "optional" / "required", or "" when Unknown.
const char* wifi_pmf_label(WifiPmf pmf);

// RSN Capabilities word: bit 6 MFPR, bit 7 MFPC. MFPR classifies as required.
WifiPmf wifi_pmf_from_caps(uint16_t caps);

// RSN IE body (tag 48, after the id and length bytes).
WifiPmf wifi_pmf_from_rsn(const uint8_t* body, size_t len);

// Fill ap.pmf from an `iw dev <iface> scan dump` transcript (BSSID match).
void wifi_pmf_apply_iw_dump(std::vector<WifiAp>& aps, const std::string& dump);

// Read the kernel scan cache via iw and apply it. No-op when iw is missing.
void wifi_pmf_annotate(std::vector<WifiAp>& aps, const std::string& ifname);

// Uses `nmcli` when available. Desktop without NM returns a clear error.
// Empty ifname scans NetworkManager's default Wi-Fi device.
std::vector<WifiAp> wifi_scan(std::string& error, bool* cancel = nullptr, const std::string& ifname = {});

// Wi-Fi device names from nmcli (wlan0, wlan1, …). Empty with error set when nmcli is missing.
std::vector<std::string> wifi_scan_ifaces(std::string& error);

bool wifi_connect_open(const std::string& ssid, std::string& error);

// Passphrase is passed to nmcli on the command line; never written to a world-readable file.
bool wifi_connect_psk(const std::string& ssid, const std::string& psk, std::string& error);

// One saved infrastructure Wi‑Fi profile (Hotspot / AP mode omitted).
struct WifiSavedProfile {
    std::string name;  // NM connection id
    std::string ssid;
    std::string bssid; // empty when unset
};

struct WifiSavedProfilesResult {
    std::vector<WifiSavedProfile> profiles;
    bool nmcli_ok{false}; // false when the nmcli binary is missing
};

// All infrastructure Wi‑Fi profiles. Empty profiles with nmcli_ok false means
// nmcli is unavailable; empty with nmcli_ok true means no saved networks.
WifiSavedProfilesResult wifi_saved_profiles();

// NM connection id for a previously saved infrastructure Wi‑Fi profile matching `ssid`.
// Empty when none (caller should prompt for a password on secured networks).
std::string wifi_saved_connection_name(const std::string& ssid);

// Activate a saved profile (`nmcli connection up`), else fall back to passwordless
// `nmcli device wifi connect` (works for open SSIDs and known secured ones).
bool wifi_connect_known(const std::string& ssid, std::string& error);

bool wifi_disconnect(std::string& error);
bool wifi_radio_off(std::string& error);
bool wifi_radio_on(std::string& error);
// True when nmcli reports the Wi-Fi radio enabled.
bool wifi_radio_is_on();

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
