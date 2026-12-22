// Self-check for the 802.11 capture parser. Builds frames by hand and asserts the
// SSID / BSSID / channel / handshake extraction, plus a minimal pcap wrapper.
#include "cap_networks.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using kvx::redteam::CapNetwork;

namespace {

std::vector<uint8_t> beacon_frame() {
    std::vector<uint8_t> f = {
        0x80, 0x00,                          // FC: mgmt, beacon
        0x00, 0x00,                          // duration
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  // Addr1 DA (broadcast)
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55,  // Addr2 SA
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55,  // Addr3 BSSID
        0x00, 0x00,                          // seq ctl
    };
    f.insert(f.end(), 12, 0x00);  // fixed params (timestamp/interval/caps)
    const uint8_t ssid[] = {0x00, 0x04, 'T', 'e', 's', 't'};
    f.insert(f.end(), ssid, ssid + sizeof(ssid));
    const uint8_t ds[] = {0x03, 0x01, 0x06};  // channel 6
    f.insert(f.end(), ds, ds + sizeof(ds));
    return f;
}

std::vector<uint8_t> eapol_data_frame() {
    std::vector<uint8_t> f = {
        0x08, 0x01,                          // FC: data, toDS=1
        0x00, 0x00,                          // duration
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55,  // Addr1 = BSSID (toDS)
        0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,  // Addr2 SA
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55,  // Addr3 DA
        0x00, 0x00,                          // seq ctl
        0xaa, 0xaa, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8e,  // LLC/SNAP EAPOL
        0x02, 0x03,                          // EAPOL-Key start
    };
    return f;
}

std::string le32(uint32_t v) {
    return std::string({char(v & 0xff), char((v >> 8) & 0xff), char((v >> 16) & 0xff), char((v >> 24) & 0xff)});
}

}  // namespace

int main() {
    // Direct frame parsing.
    {
        std::map<std::string, CapNetwork> out;
        const auto b = beacon_frame();
        kvx::redteam::parse_dot11_frame(b.data(), b.size(), out);
        assert(out.count("00:11:22:33:44:55") == 1);
        const auto& n = out["00:11:22:33:44:55"];
        assert(n.ssid == "Test");
        assert(n.channel == 6);
        assert(n.beacons == 1);
        assert(n.eapol == 0);

        const auto e = eapol_data_frame();
        kvx::redteam::parse_dot11_frame(e.data(), e.size(), out);
        assert(out["00:11:22:33:44:55"].eapol == 1);
    }

    // Short / junk input must not crash and must find nothing.
    {
        std::map<std::string, CapNetwork> out;
        const uint8_t junk[] = {0x80, 0x00, 0x01};
        kvx::redteam::parse_dot11_frame(junk, sizeof(junk), out);
        assert(out.empty());
    }

    // Minimal classic pcap (link type 105 = raw 802.11) wrapping one beacon.
    {
        std::string cap;
        cap += le32(0xA1B2C3D4);  // magic
        cap += std::string({0x02, 0x00, 0x04, 0x00});  // version 2.4
        cap += le32(0);           // thiszone
        cap += le32(0);           // sigfigs
        cap += le32(65535);       // snaplen
        cap += le32(105);         // network = DLT_IEEE802_11
        const auto b = beacon_frame();
        cap += le32(0);                               // ts_sec
        cap += le32(0);                               // ts_usec
        cap += le32(static_cast<uint32_t>(b.size())); // incl_len
        cap += le32(static_cast<uint32_t>(b.size())); // orig_len
        cap.append(reinterpret_cast<const char*>(b.data()), b.size());

        std::istringstream in(cap, std::ios::binary);
        std::map<std::string, CapNetwork> out;
        kvx::redteam::scan_capture_stream(in, out);
        assert(out.count("00:11:22:33:44:55") == 1);
        assert(out["00:11:22:33:44:55"].ssid == "Test");
        assert(out["00:11:22:33:44:55"].channel == 6);
    }

    std::printf("cap_networks_test ok\n");
    return 0;
}
