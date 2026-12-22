#pragma once

#include <cstddef>
#include <cstdint>
#include <istream>
#include <map>
#include <string>

namespace kvx::redteam {

// One access point seen in a capture, keyed by BSSID.
struct CapNetwork {
    std::string bssid;    // "aa:bb:cc:dd:ee:ff"
    std::string ssid;     // empty when hidden / not seen in a beacon
    int channel = 0;      // from the DS-parameter IE (0 = unknown)
    int beacons = 0;      // beacon / probe-response frames seen
    int eapol = 0;        // EAPOL (802.1X) frames attributed to this BSSID
};

// Parse one bare 802.11 MAC frame (radiotap/PPI already stripped) and merge what it
// reveals into `out` (keyed by BSSID). Pure and allocation-light; safe on short input.
// Exposed for unit tests.
void parse_dot11_frame(const uint8_t* f, size_t n, std::map<std::string, CapNetwork>& out);

// Parse a pcap or pcapng capture (radiotap or raw 802.11 link layer) from `in`,
// merging every AP into `out`. Safe on truncated / garbage input. Streams block by
// block, so it never loads the whole file into memory.
void scan_capture_stream(std::istream& in, std::map<std::string, CapNetwork>& out);

// Convenience: open `path` and scan it. Missing / unreadable files are ignored.
void scan_capture_file(const std::string& path, std::map<std::string, CapNetwork>& out);

}  // namespace kvx::redteam
