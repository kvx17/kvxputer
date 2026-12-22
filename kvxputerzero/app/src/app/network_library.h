#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace app::netlib {

inline constexpr size_t kMaxSheetRows = 500;

struct Sighting {
    std::string ssid;
    std::string bssid;
    std::string vendor;
    std::string channel;
    std::string frequency;
    std::string security;
    std::string pmf;
    std::string hidden;
    std::string rssi;          // original cell text
    int rssi_num{-1000};       // parsed; -1000 means missing
    std::string seen;          // FirstSeen text or mtime display
    std::int64_t seen_order{0}; // for newest-first sort (mtime ns or parsed)
    std::string latitude;
    std::string longitude;
    std::string source; // capture filename
};

struct NetworkRow {
    std::string identity; // BSSID hex upper, or SSID fallback
    std::string ssid;
    std::string bssid;
    std::string vendor;
    std::string channel;
    std::string frequency;
    std::string security;
    std::string pmf;
    std::string hidden;
    std::string best_rssi;
    int best_rssi_num{-1000};
    std::string first_seen;
    std::string last_seen;
    std::int64_t last_seen_order{0};
    std::int64_t first_seen_order{0};
    int times_seen{0};
    std::string latitude;
    std::string longitude;
    std::string profile;
    std::string connected;
    std::string sources;
    std::vector<Sighting> sightings;
};

struct SheetBuild {
    std::string bytes; // CSV for CsvSheetScreen
    size_t total_rows{0};
    size_t shown_rows{0};
    bool nmcli_ok{true};
    std::string status_note; // e.g. "showing 500 of N" / "no saved networks"
};

// Load every Wi-Fi sighting from analyzer, WiGLE wd_, and recon captures.
std::vector<Sighting> load_all_sightings();

// Merge sightings by identity (BSSID, else SSID).
std::vector<NetworkRow> merge_by_identity(const std::vector<Sighting>& sightings);

// Discovered Networks sheet: one row per identity across all sources.
SheetBuild build_discovered_sheet();

// Discovered networks matching a query (SSID/BSSID/vendor), over the full DB history.
SheetBuild search_discovered_sheet(const std::string& query);

// My Networks sheet: one row per saved SSID (or scan-only when nmcli missing).
SheetBuild build_my_networks_sheet();

// Past scans for one SSID on My Networks.
SheetBuild build_past_scans_sheet(const std::string& ssid);

// Discovered Devices sheet: one row per BLE address across wardrive / recon / ble-* captures.
SheetBuild build_discovered_devices_sheet();

// Merged BLE rows (no 500-row cap) for the Discovery map overlay.
struct DeviceRow {
    std::string identity;
    std::string name;
    std::string address;
    std::string vendor;
    std::string type;
    std::string best_rssi;
    std::string services;
    std::string mfg;
    std::string latitude;
    std::string longitude;
};
std::vector<DeviceRow> load_discovered_device_rows();

// Identity key used by the sheet (BSSID hex or SSID).
std::string network_identity(const std::string& bssid, const std::string& ssid);

// Detail card fields for a library identity (all sheet columns + source file list).
using DetailFields = std::vector<std::pair<std::string, std::string>>;
DetailFields network_detail_fields(const std::string& identity);
DetailFields device_detail_fields(const std::string& identity);
// My Networks: look up by SSID (profile row), falling back to identity if hex-like.
DetailFields my_network_detail_fields(const std::string& ssid_or_identity);

// OUI vendor guess + rough confidence (0–100) from prefix length.
std::pair<std::string, int> oui_vendor_guess(const std::string& mac);

} // namespace app::netlib
