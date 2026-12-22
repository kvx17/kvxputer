#include "cap_networks.h"

#include <array>
#include <cstdio>
#include <fstream>
#include <vector>

namespace kvx::redteam {
namespace {

constexpr size_t kMaxFrame = 65535;       // a single 802.11 frame never exceeds this
constexpr size_t kMaxBlock = 4 * 1024 * 1024;  // sanity cap for one pcapng block / pcap record
constexpr size_t kMaxFrames = 2'000'000;  // bound total work on a pathological file

uint16_t rd_u16(const uint8_t* p, bool swap) {
    const uint16_t v = static_cast<uint16_t>(p[0] | (p[1] << 8));
    return swap ? static_cast<uint16_t>((v >> 8) | (v << 8)) : v;
}

uint32_t rd_u32(const uint8_t* p, bool swap) {
    const uint32_t v = static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
                       (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
    if (!swap) return v;
    return (v >> 24) | ((v >> 8) & 0x0000FF00u) | ((v << 8) & 0x00FF0000u) | (v << 24);
}

std::string mac_str(const uint8_t* a) {
    char b[18];
    std::snprintf(b, sizeof(b), "%02x:%02x:%02x:%02x:%02x:%02x", a[0], a[1], a[2], a[3], a[4], a[5]);
    return std::string(b);
}

bool ssid_printable(const uint8_t* p, size_t n) {
    bool any = false;
    for (size_t i = 0; i < n; ++i) {
        if (p[i] == 0) return false;                 // NUL-padded hidden SSID
        if (p[i] < 0x20 || p[i] == 0x7f) return false;
        if (p[i] != ' ') any = true;
    }
    return any;  // reject all-blank
}

bool frame_has_eapol(const uint8_t* f, size_t n) {
    for (size_t i = 0; i + 1 < n; ++i)
        if (f[i] == 0x88 && f[i + 1] == 0x8e) return true;
    return false;
}

// Link-layer types we may find in a wifi capture.
enum : uint16_t {
    DLT_EN10MB = 1,
    DLT_IEEE802_11 = 105,
    DLT_PPI = 192,
    DLT_IEEE802_11_RADIOTAP = 127,
};

// Strip the link-layer encapsulation down to the bare 802.11 MAC frame, then parse it.
void handle_link_frame(uint16_t linktype, const uint8_t* p, size_t n,
                       std::map<std::string, CapNetwork>& out) {
    if (!p || n == 0) return;
    if (linktype == DLT_IEEE802_11_RADIOTAP) {
        if (n < 4) return;
        const uint16_t rt_len = static_cast<uint16_t>(p[2] | (p[3] << 8));  // radiotap is little-endian
        if (rt_len >= n) return;
        parse_dot11_frame(p + rt_len, n - rt_len, out);
    } else if (linktype == DLT_PPI) {
        if (n < 4) return;
        const uint16_t ppi_len = static_cast<uint16_t>(p[2] | (p[3] << 8));
        if (ppi_len >= n) return;
        parse_dot11_frame(p + ppi_len, n - ppi_len, out);
    } else if (linktype == DLT_IEEE802_11) {
        parse_dot11_frame(p, n, out);
    }
    // DLT_EN10MB and others carry no 802.11 management info we use; ignore.
}

}  // namespace

void parse_dot11_frame(const uint8_t* f, size_t n, std::map<std::string, CapNetwork>& out) {
    if (!f || n < 24) return;  // smallest header we read is 24 bytes
    const uint8_t fc0 = f[0];
    const uint8_t fc1 = f[1];
    const int type = (fc0 >> 2) & 0x3;
    const int subtype = (fc0 >> 4) & 0xf;
    const bool to_ds = (fc1 & 0x01) != 0;
    const bool from_ds = (fc1 & 0x02) != 0;

    if (type == 0) {  // management
        const bool beacon = subtype == 8;
        const bool probe_resp = subtype == 5;
        if (!beacon && !probe_resp) return;
        if (n < 36) return;  // 24 MAC header + 12 fixed params before the IEs
        const std::string bssid = mac_str(f + 16);  // Addr3
        CapNetwork& net = out[bssid];
        net.bssid = bssid;
        if (beacon) ++net.beacons;
        size_t i = 36;
        while (i + 2 <= n) {
            const uint8_t tag = f[i];
            const uint8_t len = f[i + 1];
            i += 2;
            if (i + len > n) break;
            if (tag == 0) {  // SSID
                if (net.ssid.empty() && len > 0 && len <= 32 && ssid_printable(f + i, len))
                    net.ssid.assign(reinterpret_cast<const char*>(f + i), len);
            } else if (tag == 3 && len >= 1) {  // DS parameter set -> channel
                net.channel = f[i];
            }
            i += len;
        }
        return;
    }

    if (type == 2) {  // data: look for EAPOL (unencrypted, so the 0x888e is visible)
        if (!frame_has_eapol(f, n)) return;
        const uint8_t* b;
        if (to_ds && !from_ds)
            b = f + 4;   // Addr1 = BSSID
        else if (!to_ds && from_ds)
            b = f + 10;  // Addr2 = BSSID
        else
            b = f + 16;  // Addr3 (IBSS / WDS best-effort)
        const std::string bssid = mac_str(b);
        CapNetwork& net = out[bssid];
        net.bssid = bssid;
        ++net.eapol;
    }
}

void scan_capture_stream(std::istream& in, std::map<std::string, CapNetwork>& out) {
    uint8_t magic[4];
    if (!in.read(reinterpret_cast<char*>(magic), 4)) return;
    const uint32_t m = static_cast<uint32_t>(magic[0]) | (static_cast<uint32_t>(magic[1]) << 8) |
                       (static_cast<uint32_t>(magic[2]) << 16) | (static_cast<uint32_t>(magic[3]) << 24);

    std::vector<uint8_t> buf;
    size_t frames = 0;

    if (m == 0x0A0D0D0A) {  // pcapng: first block is the Section Header Block
        bool swap = false;
        uint16_t linktype = DLT_IEEE802_11_RADIOTAP;  // sane default until an IDB says otherwise
        // We have already consumed the 4-byte block type of the SHB; keep streaming blocks.
        bool first = true;
        while (frames < kMaxFrames) {
            uint8_t type_bytes[4];
            if (first) {
                type_bytes[0] = magic[0];
                type_bytes[1] = magic[1];
                type_bytes[2] = magic[2];
                type_bytes[3] = magic[3];
                first = false;
            } else if (!in.read(reinterpret_cast<char*>(type_bytes), 4)) {
                break;
            }
            const uint32_t block_type_le = static_cast<uint32_t>(type_bytes[0]) |
                                           (static_cast<uint32_t>(type_bytes[1]) << 8) |
                                           (static_cast<uint32_t>(type_bytes[2]) << 16) |
                                           (static_cast<uint32_t>(type_bytes[3]) << 24);
            uint8_t len_bytes[4];
            if (!in.read(reinterpret_cast<char*>(len_bytes), 4)) break;

            if (block_type_le == 0x0A0D0D0A) {
                // SHB: byte-order magic lives at the start of the body; read it to set endianness.
                uint8_t bom[4];
                if (!in.read(reinterpret_cast<char*>(bom), 4)) break;
                swap = !(bom[0] == 0x4D && bom[1] == 0x3C && bom[2] == 0x2B && bom[3] == 0x1A);
                const uint32_t btl = rd_u32(len_bytes, swap);
                if (btl < 12 || btl > kMaxBlock) break;
                // Body already read: 4 (BOM). Skip the rest of the block.
                const std::streamoff rest = static_cast<std::streamoff>(btl) - 8 - 4;
                if (rest > 0) in.seekg(rest, std::ios::cur);
                if (!in) break;
                continue;
            }

            const uint32_t btl = rd_u32(len_bytes, swap);
            if (btl < 12 || btl > kMaxBlock) break;
            const size_t body_len = btl - 8;  // excludes leading type+length
            buf.resize(body_len);
            if (!in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(body_len))) break;

            const uint32_t block_type = swap ? rd_u32(type_bytes, false) : block_type_le;
            if (block_type == 0x00000001) {  // Interface Description Block
                if (body_len >= 2) linktype = rd_u16(buf.data(), swap);
            } else if (block_type == 0x00000006) {  // Enhanced Packet Block
                if (body_len >= 20) {
                    const uint32_t cap_len = rd_u32(buf.data() + 12, swap);
                    if (cap_len <= kMaxFrame && 20 + cap_len <= body_len) {
                        handle_link_frame(linktype, buf.data() + 20, cap_len, out);
                        ++frames;
                    }
                }
            } else if (block_type == 0x00000003) {  // Simple Packet Block
                if (body_len >= 4) {
                    uint32_t cap_len = rd_u32(buf.data(), swap);
                    if (cap_len > body_len - 4) cap_len = static_cast<uint32_t>(body_len - 4);
                    if (cap_len <= kMaxFrame) {
                        handle_link_frame(linktype, buf.data() + 4, cap_len, out);
                        ++frames;
                    }
                }
            }
        }
        return;
    }

    // Classic pcap.
    bool swap;
    if (m == 0xA1B2C3D4 || m == 0xA1B23C4D)
        swap = false;
    else if (m == 0xD4C3B2A1 || m == 0x4D3CB2A1)
        swap = true;
    else
        return;  // not a capture we understand

    uint8_t rest_hdr[20];  // remaining 20 bytes of the 24-byte global header
    if (!in.read(reinterpret_cast<char*>(rest_hdr), 20)) return;
    const uint16_t linktype = static_cast<uint16_t>(rd_u32(rest_hdr + 16, swap) & 0xFFFF);

    uint8_t rec[16];
    while (frames < kMaxFrames && in.read(reinterpret_cast<char*>(rec), 16)) {
        const uint32_t incl = rd_u32(rec + 8, swap);
        if (incl > kMaxFrame) break;  // corrupt / not what we expect
        buf.resize(incl);
        if (!in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(incl))) break;
        handle_link_frame(linktype, buf.data(), incl, out);
        ++frames;
    }
}

void scan_capture_file(const std::string& path, std::map<std::string, CapNetwork>& out) {
    std::ifstream in(path, std::ios::binary);
    if (in) scan_capture_stream(in, out);
}

}  // namespace kvx::redteam
