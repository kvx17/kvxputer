// kvxputerzero-netdiag — privileged helper for the Network Analyzer (kvxnetwork
// analyzer). Does the AF_PACKET / NETLINK work the main app cannot. Granted via:
//   sudo setcap cap_net_raw,cap_net_admin+ep <this binary>
//
// Subcommands (Phase 3):
//   netdiag lldp <iface>
//     Passively listens for LLDP (0x88cc), CDP (802.3 LLC) and EAPOL (0x888e)
//     and prints one pipe-delimited snapshot line whenever the neighbor changes:
//       NBR|sw=<switch>|port=<id>|pdesc=<desc>|mgmt=<ip>|nvlan=N|vvlan=N|
//           poe=<text>|sspeed=N|sduplex=<full|half>|eap=<state>|src=<lldp|cdp>
//     Runs until SIGTERM/stdin close. A single "ERR <msg>" line on fatal failure.

#include "ambient_net_caps.h"

#include <arpa/inet.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <ctime>
#include <string>

#include <fcntl.h>
#include <ifaddrs.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <net/if_arp.h>
#include <unistd.h>
#include <vector>

namespace {

volatile sig_atomic_t g_stop = 0;
void on_signal(int) { g_stop = 1; }

struct Neighbor {
    std::string sw, port, pdesc, mgmt, poe, sduplex, eap, src;
    int nvlan = -1, vvlan = -1, sspeed = -1;

    bool operator==(const Neighbor& o) const {
        return sw == o.sw && port == o.port && pdesc == o.pdesc && mgmt == o.mgmt && poe == o.poe &&
               sduplex == o.sduplex && eap == o.eap && nvlan == o.nvlan && vvlan == o.vvlan &&
               sspeed == o.sspeed;
    }
};

uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
uint32_t rd32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

std::string clean(const uint8_t* p, size_t n) {
    std::string s;
    for (size_t i = 0; i < n; ++i) {
        const char c = static_cast<char>(p[i]);
        if (c == '|' || c == '\n' || c == '\r') continue;
        if (c >= 32 && c < 127) s.push_back(c);
    }
    return s;
}

// dot3 MAU type (RFC 4836) -> speed Mb + duplex.
void mau_to_speed(int mau, int& speed, std::string& duplex) {
    switch (mau) {
    case 10: speed = 10; duplex = "half"; break;   // 10BASE-T HD
    case 11: speed = 10; duplex = "full"; break;   // 10BASE-T FD
    case 15: speed = 100; duplex = "half"; break;  // 100BASE-TX HD
    case 16: speed = 100; duplex = "full"; break;  // 100BASE-TX FD
    case 29:
    case 30: speed = 1000; duplex = "full"; break; // 1000BASE-T
    default: break;
    }
}

void parse_lldp(const uint8_t* f, size_t len, Neighbor& n) {
    size_t i = 14;  // skip Ethernet header
    n.src = "lldp";
    while (i + 2 <= len) {
        const uint16_t hdr = rd16(f + i);
        const int type = hdr >> 9;
        const int tl = hdr & 0x1FF;
        i += 2;
        if (type == 0 || i + tl > len) break;
        const uint8_t* v = f + i;
        switch (type) {
        case 1:  // chassis id (subtype + id)
            if (n.sw.empty() && tl > 1) n.sw = clean(v + 1, static_cast<size_t>(tl - 1));
            break;
        case 2:  // port id
            if (tl > 1) n.port = clean(v + 1, static_cast<size_t>(tl - 1));
            break;
        case 4:  // port description
            n.pdesc = clean(v, static_cast<size_t>(tl));
            break;
        case 5:  // system name (overrides chassis as switch label)
            n.sw = clean(v, static_cast<size_t>(tl));
            break;
        case 8:  // management address
            if (tl >= 2) {
                const int alen = v[0];           // addr string len (family + addr)
                if (alen >= 5 && v[1] == 1) {     // family 1 = IPv4
                    char ip[16];
                    std::snprintf(ip, sizeof(ip), "%u.%u.%u.%u", v[2], v[3], v[4], v[5]);
                    n.mgmt = ip;
                }
            }
            break;
        case 127:  // org specific: OUI(3) subtype(1) info...
            if (tl >= 4) {
                const uint32_t oui = (v[0] << 16) | (v[1] << 8) | v[2];
                const int sub = v[3];
                const uint8_t* d = v + 4;
                const int dl = tl - 4;
                if (oui == 0x0080C2) {  // IEEE 802.1
                    if (sub == 1 && dl >= 2) n.nvlan = rd16(d);  // Port VLAN ID
                } else if (oui == 0x00120F) {                    // IEEE 802.3
                    if (sub == 1 && dl >= 5) {                   // MAC/PHY: autoneg + PMD + MAU
                        const int mau = rd16(d + 3);
                        mau_to_speed(mau, n.sspeed, n.sduplex);
                    } else if (sub == 2 && dl >= 7) {            // Power via MDI
                        // d[0] MDI power support, class in d[2]; 802.3at ext d[3..].
                        char p[48];
                        std::snprintf(p, sizeof(p), "PoE class %d", (d[2] & 0x0F));
                        n.poe = p;
                    }
                } else if (oui == 0x0012BB) {  // TIA LLDP-MED
                    if (sub == 2 && dl >= 4) {  // Network policy: VLAN = bits 9..20
                        const uint32_t pol = (d[1] << 16) | (d[2] << 8) | d[3];
                        n.vvlan = static_cast<int>((pol >> 9) & 0xFFF);
                    }
                }
            }
            break;
        default: break;
        }
        i += static_cast<size_t>(tl);
    }
}

void parse_cdp(const uint8_t* f, size_t len, Neighbor& n) {
    // 802.3: dst6 src6 len2, LLC AA AA 03, SNAP 00 00 0C 20 00. CDP at 14+8=22,
    // then version(1) ttl(1) checksum(2) => TLVs at 26.
    if (len < 26) return;
    if (!(f[14] == 0xAA && f[15] == 0xAA && f[16] == 0x03)) return;
    if (!(f[20] == 0x20 && f[21] == 0x00)) return;  // SNAP PID 0x2000 = CDP
    n.src = "cdp";
    size_t i = 26;
    while (i + 4 <= len) {
        const uint16_t t = rd16(f + i);
        const uint16_t tl = rd16(f + i + 2);
        if (tl < 4 || i + tl > len) break;
        const uint8_t* v = f + i + 4;
        const int vl = tl - 4;
        switch (t) {
        case 0x0001: n.sw = clean(v, static_cast<size_t>(vl)); break;    // device id
        case 0x0003: n.port = clean(v, static_cast<size_t>(vl)); break;  // port id
        case 0x000A: if (vl >= 2) n.nvlan = rd16(v); break;              // native vlan
        case 0x000B: if (vl >= 1) n.sduplex = v[0] ? "full" : "half"; break;  // duplex
        case 0x000E: if (vl >= 3) n.vvlan = rd16(v + 1); break;          // voice vlan (appid+vlan)
        case 0x0010: if (vl >= 4) { char p[48]; std::snprintf(p, sizeof(p), "PoE %u mW", rd32(v)); n.poe = p; } break;
        default: break;
        }
        i += tl;
    }
}

void parse_eapol(const uint8_t* f, size_t len, Neighbor& n) {
    // ethertype 0x888e: version(14) type(15) len(16,17). EAP at 18 when type==0.
    if (len < 18) return;
    const int etype = f[15];
    if (etype != 0) {  // 0 = EAP-Packet; 1 = Start, etc. Still signals 802.1X present.
        if (n.eap.empty()) n.eap = "802.1X present";
        return;
    }
    if (len < 23) {
        n.eap = "802.1X present";
        return;
    }
    const int code = f[18];      // 1 req, 2 resp, 3 success, 4 failure
    const int method = f[22];    // EAP type (1 = Identity)
    if (code == 1 && method == 1) n.eap = "request-identity";
    else if (code == 1) n.eap = "request";
    else if (code == 3) n.eap = "success";
    else if (code == 4) n.eap = "failure";
    else if (n.eap.empty()) n.eap = "802.1X present";
}

int open_raw(const char* iface, uint16_t proto, const uint8_t mac[6]) {
    const int ifindex = static_cast<int>(if_nametoindex(iface));
    if (ifindex == 0) return -1;
    const int fd = ::socket(AF_PACKET, SOCK_RAW, htons(proto));
    if (fd < 0) return -1;
    sockaddr_ll addr{};
    addr.sll_family = AF_PACKET;
    addr.sll_protocol = htons(proto);
    addr.sll_ifindex = ifindex;
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    packet_mreq mr{};
    mr.mr_ifindex = ifindex;
    mr.mr_type = PACKET_MR_MULTICAST;
    mr.mr_alen = 6;
    std::memcpy(mr.mr_address, mac, 6);
    ::setsockopt(fd, SOL_PACKET, PACKET_ADD_MEMBERSHIP, &mr, sizeof(mr));
    return fd;
}

void emit(const Neighbor& n) {
    std::printf("NBR|sw=%s|port=%s|pdesc=%s|mgmt=%s|nvlan=%d|vvlan=%d|poe=%s|sspeed=%d|sduplex=%s|eap=%s|src=%s\n",
                n.sw.c_str(), n.port.c_str(), n.pdesc.c_str(), n.mgmt.c_str(), n.nvlan, n.vvlan,
                n.poe.c_str(), n.sspeed, n.sduplex.c_str(), n.eap.c_str(), n.src.c_str());
    std::fflush(stdout);
}

int run_lldp(const char* iface) {
    static const uint8_t kLldpMac[6] = {0x01, 0x80, 0xc2, 0x00, 0x00, 0x0e};
    static const uint8_t kCdpMac[6] = {0x01, 0x00, 0x0c, 0xcc, 0xcc, 0xcc};
    static const uint8_t kEapMac[6] = {0x01, 0x80, 0xc2, 0x00, 0x00, 0x03};

    const int s_lldp = open_raw(iface, 0x88CC, kLldpMac);
    const int s_cdp = open_raw(iface, 0x0004, kCdpMac);   // ETH_P_802_2 catches 802.3 LLC (CDP)
    const int s_eap = open_raw(iface, 0x888E, kEapMac);
    if (s_lldp < 0 && s_cdp < 0 && s_eap < 0) {
        std::printf("ERR AF_PACKET denied (need cap_net_raw)\n");
        std::fflush(stdout);
        return 1;
    }
    std::printf("OK\n");
    std::fflush(stdout);

    Neighbor n, last;
    bool have = false;
    uint8_t buf[2048];
    while (!g_stop) {
        pollfd pfds[3] = {{s_lldp, POLLIN, 0}, {s_cdp, POLLIN, 0}, {s_eap, POLLIN, 0}};
        const int pr = ::poll(pfds, 3, 1000);
        if (pr <= 0) continue;
        for (int k = 0; k < 3; ++k) {
            if (!(pfds[k].revents & POLLIN)) continue;
            const ssize_t len = ::recv(pfds[k].fd, buf, sizeof(buf), 0);
            if (len <= 0) continue;
            if (pfds[k].fd == s_lldp) parse_lldp(buf, static_cast<size_t>(len), n);
            else if (pfds[k].fd == s_cdp) parse_cdp(buf, static_cast<size_t>(len), n);
            else parse_eapol(buf, static_cast<size_t>(len), n);
        }
        if (!have || !(n == last)) {
            emit(n);
            last = n;
            have = true;
        }
    }
    return 0;
}

bool get_if_mac(const char* iface, uint8_t mac[6]) {
    const int s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return false;
    ifreq ifr{};
    std::strncpy(ifr.ifr_name, iface, IFNAMSIZ - 1);
    const bool ok = ::ioctl(s, SIOCGIFHWADDR, &ifr) == 0;
    if (ok) std::memcpy(mac, ifr.ifr_hwaddr.sa_data, 6);
    ::close(s);
    return ok;
}

uint32_t get_if_ipv4(const char* iface) {  // network byte order, 0 if none
    ifaddrs* ifa = nullptr;
    uint32_t ip = 0;
    if (::getifaddrs(&ifa) != 0) return 0;
    for (ifaddrs* p = ifa; p; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
        if (std::strcmp(p->ifa_name, iface) != 0) continue;
        ip = reinterpret_cast<sockaddr_in*>(p->ifa_addr)->sin_addr.s_addr;
        break;
    }
    ::freeifaddrs(ifa);
    return ip;
}

uint16_t ip_csum(const uint8_t* d, int len) {
    uint32_t sum = 0;
    for (int i = 0; i + 1 < len; i += 2) sum += (d[i] << 8) | d[i + 1];
    if (len & 1) sum += d[len - 1] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return static_cast<uint16_t>(~sum);
}

void send_frame(int fd, int ifindex, const uint8_t* dst, const uint8_t* frame, size_t len) {
    sockaddr_ll addr{};
    addr.sll_family = AF_PACKET;
    addr.sll_ifindex = ifindex;
    addr.sll_halen = 6;
    std::memcpy(addr.sll_addr, dst, 6);
    ::sendto(fd, frame, len, 0, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
}

double now_ms() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

// ---- DHCP discover (no lease) -----------------------------------------------

int run_dhcp(const char* iface) {
    const int ifindex = static_cast<int>(if_nametoindex(iface));
    uint8_t mac[6];
    if (ifindex == 0 || !get_if_mac(iface, mac)) {
        std::printf("ERR interface not found\n");
        return 1;
    }
    const int fd = ::socket(AF_PACKET, SOCK_RAW, htons(ETH_P_IP));
    if (fd < 0) {
        std::printf("ERR AF_PACKET denied (need cap_net_raw)\n");
        return 1;
    }
    sockaddr_ll bindaddr{};
    bindaddr.sll_family = AF_PACKET;
    bindaddr.sll_protocol = htons(ETH_P_IP);
    bindaddr.sll_ifindex = ifindex;
    ::bind(fd, reinterpret_cast<sockaddr*>(&bindaddr), sizeof(bindaddr));

    const uint32_t xid = static_cast<uint32_t>(::time(nullptr)) ^ (mac[4] << 8) ^ mac[5];
    uint8_t pkt[400];
    std::memset(pkt, 0, sizeof(pkt));
    // Ethernet
    std::memset(pkt, 0xFF, 6);
    std::memcpy(pkt + 6, mac, 6);
    pkt[12] = 0x08; pkt[13] = 0x00;
    // IPv4 (20)
    uint8_t* ip = pkt + 14;
    ip[0] = 0x45; ip[1] = 0x00;
    ip[8] = 64;    // TTL
    ip[9] = 17;    // UDP
    std::memset(ip + 16, 0xFF, 4);  // dst 255.255.255.255
    // UDP (8)
    uint8_t* udp = ip + 20;
    udp[0] = 0x00; udp[1] = 68;   // src 68
    udp[2] = 0x00; udp[3] = 67;   // dst 67
    // BOOTP (236) + cookie + options
    uint8_t* bp = udp + 8;
    bp[0] = 1; bp[1] = 1; bp[2] = 6;  // op=BOOTREQUEST htype=eth hlen=6
    bp[4] = xid >> 24; bp[5] = xid >> 16; bp[6] = xid >> 8; bp[7] = xid;
    bp[10] = 0x80;  // flags: broadcast
    std::memcpy(bp + 28, mac, 6);   // chaddr
    uint8_t* opt = bp + 236;
    opt[0] = 0x63; opt[1] = 0x82; opt[2] = 0x53; opt[3] = 0x63;  // magic cookie
    int o = 4;
    opt[o++] = 53; opt[o++] = 1; opt[o++] = 1;  // DHCP Discover
    opt[o++] = 55; opt[o++] = 14;               // param request list
    for (uint8_t p : {1, 3, 6, 15, 51, 54, 42, 66, 67, 43, 119, 121, 150, 252}) opt[o++] = p;
    opt[o++] = 57; opt[o++] = 2; opt[o++] = 0x05; opt[o++] = 0xDC;  // max msg size 1500
    opt[o++] = 255;  // end
    const int dhcp_len = 240 + (o - 4);
    const int udp_len = 8 + dhcp_len;
    const int ip_len = 20 + udp_len;
    udp[4] = udp_len >> 8; udp[5] = udp_len & 0xFF;
    ip[2] = ip_len >> 8; ip[3] = ip_len & 0xFF;
    const uint16_t c = ip_csum(ip, 20);
    ip[10] = c >> 8; ip[11] = c & 0xFF;
    const int frame_len = 14 + ip_len;

    const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    std::printf("OK\n");
    std::fflush(stdout);
    send_frame(fd, ifindex, bcast, pkt, static_cast<size_t>(frame_len));

    // Collect OFFERs for ~4s (resend once at the halfway point).
    std::string seen_servers;
    int server_count = 0;
    const double start = now_ms();
    bool resent = false;
    uint8_t buf[2048];
    timeval tv{0, 300 * 1000};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    while (!g_stop && now_ms() - start < 4000.0) {
        if (!resent && now_ms() - start > 2000.0) {
            send_frame(fd, ifindex, bcast, pkt, static_cast<size_t>(frame_len));
            resent = true;
        }
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n < 34) continue;
        const uint8_t* rip = buf + 14;
        if ((rip[0] >> 4) != 4 || rip[9] != 17) continue;  // IPv4 UDP
        const int ihl = (rip[0] & 0x0F) * 4;
        const uint8_t* rudp = rip + ihl;
        const int sport = (rudp[0] << 8) | rudp[1];
        if (sport != 67) continue;
        const uint8_t* rbp = rudp + 8;
        if ((rbp + 240) - buf > n || rbp[0] != 2) continue;  // BOOTREPLY
        // yiaddr at rbp+16; giaddr at rbp+24; options at rbp+240.
        char yi[16];
        std::snprintf(yi, sizeof(yi), "%u.%u.%u.%u", rbp[16], rbp[17], rbp[18], rbp[19]);
        char gi[16];
        std::snprintf(gi, sizeof(gi), "%u.%u.%u.%u", rbp[24], rbp[25], rbp[26], rbp[27]);
        std::string server, router, dns, domain, tftp;
        int lease = 0, msgtype = 0;
        const uint8_t* op = rbp + 240;
        const uint8_t* end = buf + n;
        while (op + 2 <= end && *op != 255) {
            const int code = op[0];
            const int ln = op[1];
            const uint8_t* val = op + 2;
            if (val + ln > end) break;
            char ip4[16];
            std::snprintf(ip4, sizeof(ip4), "%u.%u.%u.%u", val[0], ln > 1 ? val[1] : 0,
                          ln > 2 ? val[2] : 0, ln > 3 ? val[3] : 0);
            switch (code) {
            case 53: msgtype = val[0]; break;
            case 54: server = ip4; break;
            case 3: router = ip4; break;
            case 6: dns = ip4; break;
            case 51: if (ln >= 4) lease = (val[0] << 24) | (val[1] << 16) | (val[2] << 8) | val[3]; break;
            case 15: domain.assign(reinterpret_cast<const char*>(val), ln); break;
            case 66: tftp.assign(reinterpret_cast<const char*>(val), ln); break;
            default: break;
            }
            op += 2 + ln;
        }
        if (msgtype != 2) continue;  // DHCPOFFER only
        if (server.empty()) continue;
        if (seen_servers.find("[" + server + "]") != std::string::npos) continue;
        seen_servers += "[" + server + "]";
        ++server_count;
        const bool has_relay = !(rbp[24] == 0 && rbp[25] == 0 && rbp[26] == 0 && rbp[27] == 0);
        std::printf("OFFER|server=%s|ip=%s|gw=%s|dns=%s|lease=%d|domain=%s|tftp=%s|relay=%s\n",
                    server.c_str(), yi, router.empty() ? gi : router.c_str(), dns.c_str(), lease,
                    domain.c_str(), tftp.c_str(), has_relay ? gi : "");
        std::fflush(stdout);
    }
    if (server_count >= 2) {
        std::printf("ROGUE|%d servers\n", server_count);
    }
    std::printf("DONE\n");
    std::fflush(stdout);
    ::close(fd);
    return 0;
}

// ---- ARP sweep --------------------------------------------------------------

int run_arp(const char* iface, const char* cidr) {
    const int ifindex = static_cast<int>(if_nametoindex(iface));
    uint8_t mac[6];
    if (ifindex == 0 || !get_if_mac(iface, mac)) {
        std::printf("ERR interface not found\n");
        return 1;
    }
    // Parse CIDR a.b.c.d/p -> base network, capped to /24.
    char ipbuf[64];
    std::strncpy(ipbuf, cidr, sizeof(ipbuf) - 1);
    ipbuf[sizeof(ipbuf) - 1] = 0;
    int prefix = 24;
    if (char* slash = std::strchr(ipbuf, '/')) {
        *slash = 0;
        prefix = std::atoi(slash + 1);
    }
    if (prefix < 24) prefix = 24;
    in_addr net{};
    if (::inet_pton(AF_INET, ipbuf, &net) != 1) {
        std::printf("ERR bad cidr\n");
        return 1;
    }
    const uint32_t base = ntohl(net.s_addr) & 0xFFFFFF00u;  // /24
    const uint32_t myip = get_if_ipv4(iface);

    const int fd = ::socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ARP));
    if (fd < 0) {
        std::printf("ERR AF_PACKET denied (need cap_net_raw)\n");
        return 1;
    }
    sockaddr_ll ba{};
    ba.sll_family = AF_PACKET;
    ba.sll_protocol = htons(ETH_P_ARP);
    ba.sll_ifindex = ifindex;
    ::bind(fd, reinterpret_cast<sockaddr*>(&ba), sizeof(ba));
    timeval tv{0, 100 * 1000};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    std::printf("OK\n");
    std::fflush(stdout);

    const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    uint8_t buf[512];
    int host = 1;
    const double start = now_ms();
    const double pace_ms = 1000.0 / 12.0;  // 12 ARP/s to stay under Cisco DAI
    double next_send = start;
    while (!g_stop && now_ms() - start < 23000.0) {
        const double t = now_ms();
        if (host <= 254 && t >= next_send) {
            const uint32_t target = htonl(base | static_cast<uint32_t>(host));
            ++host;
            next_send += pace_ms;
            if (target == myip) continue;
            uint8_t f[42];
            std::memset(f, 0, sizeof(f));
            std::memset(f, 0xFF, 6);          // dst broadcast
            std::memcpy(f + 6, mac, 6);       // src
            f[12] = 0x08; f[13] = 0x06;       // ARP
            f[14] = 0x00; f[15] = 0x01;       // htype eth
            f[16] = 0x08; f[17] = 0x00;       // ptype IPv4
            f[18] = 6; f[19] = 4;             // hlen plen
            f[20] = 0x00; f[21] = 0x01;       // op request
            std::memcpy(f + 22, mac, 6);      // sha
            std::memcpy(f + 28, &myip, 4);    // spa
            std::memcpy(f + 38, &target, 4);  // tpa
            send_frame(fd, ifindex, bcast, f, sizeof(f));
        }
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n >= 42) {
            const uint16_t op = (buf[20] << 8) | buf[21];
            if (op == 2) {  // reply
                char ip[16];
                std::snprintf(ip, sizeof(ip), "%u.%u.%u.%u", buf[28], buf[29], buf[30], buf[31]);
                std::printf("ARP|ip=%s|mac=%02x:%02x:%02x:%02x:%02x:%02x\n", ip, buf[22], buf[23],
                            buf[24], buf[25], buf[26], buf[27]);
                std::fflush(stdout);
            }
        }
        if (host > 254 && now_ms() - start > 2500.0) break;  // swept + settle
    }
    std::printf("DONE\n");
    std::fflush(stdout);
    ::close(fd);
    return 0;
}

// ---- VLAN watch (passive 802.1Q on a trunk) ---------------------------------

int run_vlan_watch(const char* iface) {
    const int ifindex = static_cast<int>(if_nametoindex(iface));
    if (ifindex == 0) {
        std::printf("ERR interface not found\n");
        return 1;
    }
    const int fd = ::socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
    if (fd < 0) {
        std::printf("ERR AF_PACKET denied (need cap_net_raw)\n");
        return 1;
    }
    sockaddr_ll ba{};
    ba.sll_family = AF_PACKET;
    ba.sll_protocol = htons(ETH_P_ALL);
    ba.sll_ifindex = ifindex;
    ::bind(fd, reinterpret_cast<sockaddr*>(&ba), sizeof(ba));
    int on = 1;
    ::setsockopt(fd, SOL_PACKET, PACKET_AUXDATA, &on, sizeof(on));  // kernel-provided VLAN tag
    packet_mreq mr{};
    mr.mr_ifindex = ifindex;
    mr.mr_type = PACKET_MR_PROMISC;
    ::setsockopt(fd, SOL_PACKET, PACKET_ADD_MEMBERSHIP, &mr, sizeof(mr));

    std::printf("OK\n");
    std::fflush(stdout);

    // Per-VLAN stats: frames, distinct source MACs (cap), a guessed /24.
    struct VInfo { long frames = 0; std::string macs; int macn = 0; std::string subnet; };
    VInfo vlans[4096];
    double last_emit = now_ms();
    uint8_t buf[2048];
    char cbuf[256];
    while (!g_stop) {
        // Poll with a timeout so g_stop/SIGTERM is honored even with no frames
        // (a blocking recvmsg under SA_RESTART would hang the parent's stop()).
        pollfd pfd{fd, POLLIN, 0};
        const int pr = ::poll(&pfd, 1, 500);
        if (pr <= 0) {
            if (now_ms() - last_emit > 1000.0) last_emit = now_ms();
            continue;
        }
        iovec iov{buf, sizeof(buf)};
        msghdr msg{};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = cbuf;
        msg.msg_controllen = sizeof(cbuf);
        const ssize_t n = ::recvmsg(fd, &msg, 0);
        if (n < 14) {
            if (now_ms() - last_emit > 1000.0) last_emit = now_ms();
            continue;
        }
        int vid = -1;
        for (cmsghdr* cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
            if (cm->cmsg_level == SOL_PACKET && cm->cmsg_type == PACKET_AUXDATA) {
                auto* aux = reinterpret_cast<tpacket_auxdata*>(CMSG_DATA(cm));
                if (aux->tp_status & TP_STATUS_VLAN_VALID) vid = aux->tp_vlan_tci & 0x0FFF;
            }
        }
        if (vid < 0) {  // tag still in-frame (NIC did not strip it)
            if (rd16(buf + 12) == 0x8100 || rd16(buf + 12) == 0x88A8) vid = rd16(buf + 14) & 0x0FFF;
        }
        if (vid < 0 || vid >= 4096) continue;
        VInfo& v = vlans[vid];
        ++v.frames;
        char mac[20];
        std::snprintf(mac, sizeof(mac), "[%02x%02x%02x%02x%02x%02x]", buf[6], buf[7], buf[8], buf[9],
                      buf[10], buf[11]);
        if (v.macn < 64 && v.macs.find(mac) == std::string::npos) {
            v.macs += mac;
            ++v.macn;
        }
        if (v.subnet.empty()) {  // guess /24 from an IPv4 source
            const int eth_off = (rd16(buf + 12) == 0x8100) ? 18 : 14;
            if (rd16(buf + eth_off - 2) == 0x0800 && n > eth_off + 16) {
                const uint8_t* ip = buf + eth_off + 12;  // source IP
                if (ip[0] == 10 || (ip[0] == 192 && ip[1] == 168) || (ip[0] == 172)) {
                    char s[20];
                    std::snprintf(s, sizeof(s), "%u.%u.%u.0/24", ip[0], ip[1], ip[2]);
                    v.subnet = s;
                }
            }
        }
        if (now_ms() - last_emit > 1000.0) {
            last_emit = now_ms();
            for (int id = 0; id < 4096; ++id) {
                if (vlans[id].frames == 0) continue;
                std::printf("VLAN|id=%d|frames=%ld|hosts=%d|subnet=%s\n", id, vlans[id].frames,
                            vlans[id].macn, vlans[id].subnet.c_str());
            }
            std::fflush(stdout);
        }
    }
    ::close(fd);
    return 0;
}

// ---- VLAN join / leave ------------------------------------------------------

bool exec_wait(const std::vector<std::string>& argv) {
    const pid_t pid = ::fork();
    if (pid < 0) return false;
    if (pid == 0) {
        // Silence the child so `ip` output never pollutes our structured stdout.
        const int devnull = ::open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            ::dup2(devnull, STDOUT_FILENO);
            ::dup2(devnull, STDERR_FILENO);
        }
        std::vector<const char*> a;
        for (const auto& s : argv) a.push_back(s.c_str());
        a.push_back(nullptr);
        ::execvp(a[0], const_cast<char* const*>(a.data()));
        _exit(127);
    }
    int status = 0;
    ::waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

std::string sub_name(const char* iface, const char* id) {
    std::string s = std::string(iface) + "." + id;
    if (s.size() > 15) s = std::string("ldv") + id;  // kernel IFNAMSIZ
    return s;
}

// Full DORA on `ifc`; fills ip/prefix/server. No default route is ever added.
bool dhcp_lease(const char* ifc, std::string& ip_out, int& prefix_out, std::string& server_out) {
    const int ifindex = static_cast<int>(if_nametoindex(ifc));
    uint8_t mac[6];
    if (ifindex == 0 || !get_if_mac(ifc, mac)) return false;
    const int fd = ::socket(AF_PACKET, SOCK_RAW, htons(ETH_P_IP));
    if (fd < 0) return false;
    sockaddr_ll ba{};
    ba.sll_family = AF_PACKET;
    ba.sll_protocol = htons(ETH_P_IP);
    ba.sll_ifindex = ifindex;
    ::bind(fd, reinterpret_cast<sockaddr*>(&ba), sizeof(ba));
    timeval tv{0, 300 * 1000};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    const uint32_t xid = static_cast<uint32_t>(::time(nullptr)) ^ (mac[4] << 8) ^ mac[5];
    const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

    auto build = [&](uint8_t* pkt, int dhcp_msgtype, uint32_t req_ip, uint32_t req_server) -> int {
        std::memset(pkt, 0, 400);
        std::memset(pkt, 0xFF, 6);
        std::memcpy(pkt + 6, mac, 6);
        pkt[12] = 0x08; pkt[13] = 0x00;
        uint8_t* ip = pkt + 14;
        ip[0] = 0x45; ip[8] = 64; ip[9] = 17;
        std::memset(ip + 16, 0xFF, 4);
        uint8_t* udp = ip + 20;
        udp[1] = 68; udp[3] = 67;
        uint8_t* bp = udp + 8;
        bp[0] = 1; bp[1] = 1; bp[2] = 6;
        bp[4] = xid >> 24; bp[5] = xid >> 16; bp[6] = xid >> 8; bp[7] = xid;
        bp[10] = 0x80;
        std::memcpy(bp + 28, mac, 6);
        uint8_t* opt = bp + 236;
        opt[0] = 0x63; opt[1] = 0x82; opt[2] = 0x53; opt[3] = 0x63;
        int o = 4;
        opt[o++] = 53; opt[o++] = 1; opt[o++] = static_cast<uint8_t>(dhcp_msgtype);
        if (req_ip) { opt[o++] = 50; opt[o++] = 4; std::memcpy(opt + o, &req_ip, 4); o += 4; }
        if (req_server) { opt[o++] = 54; opt[o++] = 4; std::memcpy(opt + o, &req_server, 4); o += 4; }
        opt[o++] = 55; opt[o++] = 4; opt[o++] = 1; opt[o++] = 3; opt[o++] = 6; opt[o++] = 51;
        opt[o++] = 255;
        const int udp_len = 8 + 240 + (o - 4);
        const int ip_len = 20 + udp_len;
        udp[4] = udp_len >> 8; udp[5] = udp_len & 0xFF;
        ip[2] = ip_len >> 8; ip[3] = ip_len & 0xFF;
        const uint16_t c = ip_csum(ip, 20);
        ip[10] = c >> 8; ip[11] = c & 0xFF;
        return 14 + ip_len;
    };

    uint8_t pkt[400];
    uint8_t buf[2048];
    auto recv_reply = [&](int want_type, uint32_t& yi, uint32_t& server, int& prefix) -> bool {
        const double start = now_ms();
        while (now_ms() - start < 4000.0 && !g_stop) {
            const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
            if (n < 240) continue;
            const uint8_t* rip = buf + 14;
            if ((rip[0] >> 4) != 4 || rip[9] != 17) continue;
            const int ihl = (rip[0] & 0x0F) * 4;
            const uint8_t* rbp = rip + ihl + 8;
            if (rbp[0] != 2) continue;
            std::memcpy(&yi, rbp + 16, 4);
            const uint8_t* op = rbp + 240;
            const uint8_t* end = buf + n;
            int mt = 0;
            prefix = 24;
            while (op + 2 <= end && *op != 255) {
                const int code = op[0], ln = op[1];
                if (op + 2 + ln > end) break;
                if (code == 53) mt = op[2];
                else if (code == 54) std::memcpy(&server, op + 2, 4);
                else if (code == 1 && ln == 4) {
                    uint32_t m = (op[2] << 24) | (op[3] << 16) | (op[4] << 8) | op[5];
                    prefix = 0;
                    while (m & 0x80000000u) { ++prefix; m <<= 1; }
                }
                op += 2 + ln;
            }
            if (mt == want_type) return true;
        }
        return false;
    };

    int len = build(pkt, 1, 0, 0);  // DISCOVER
    send_frame(fd, ifindex, bcast, pkt, static_cast<size_t>(len));
    uint32_t yi = 0, server = 0;
    int prefix = 24;
    if (!recv_reply(2, yi, server, prefix)) { ::close(fd); return false; }  // OFFER
    len = build(pkt, 3, yi, server);  // REQUEST
    send_frame(fd, ifindex, bcast, pkt, static_cast<size_t>(len));
    uint32_t ack_ip = 0, ack_srv = server;
    if (!recv_reply(5, ack_ip, ack_srv, prefix)) { ::close(fd); return false; }  // ACK
    ::close(fd);
    char ip[16];
    std::snprintf(ip, sizeof(ip), "%u.%u.%u.%u", (ack_ip) & 0xFF, (ack_ip >> 8) & 0xFF,
                  (ack_ip >> 16) & 0xFF, (ack_ip >> 24) & 0xFF);
    char sv[16];
    std::snprintf(sv, sizeof(sv), "%u.%u.%u.%u", (ack_srv) & 0xFF, (ack_srv >> 8) & 0xFF,
                  (ack_srv >> 16) & 0xFF, (ack_srv >> 24) & 0xFF);
    ip_out = ip;
    server_out = sv;
    prefix_out = prefix;
    return true;
}

int run_vlan_join(const char* iface, const char* id) {
    const std::string sub = sub_name(iface, id);
    exec_wait({"ip", "link", "del", sub});  // clear any stale sub-interface
    if (!exec_wait({"ip", "link", "add", "link", iface, "name", sub, "type", "vlan", "id", id})) {
        std::printf("ERR could not create %s\n", sub.c_str());
        return 1;
    }
    exec_wait({"ip", "link", "set", sub, "up"});
    ::usleep(500 * 1000);
    std::string ip, server;
    int prefix = 24;
    if (!dhcp_lease(sub.c_str(), ip, prefix, server)) {
        exec_wait({"ip", "link", "del", sub});
        std::printf("ERR no DHCP lease on VLAN %s\n", id);
        return 1;
    }
    // Add the address only (NO default route -> Wi-Fi/SSH stay intact).
    exec_wait({"ip", "addr", "add", ip + "/" + std::to_string(prefix), "dev", sub});
    std::printf("JOINED|vlan=%s|sub=%s|ip=%s/%d|server=%s\n", id, sub.c_str(), ip.c_str(), prefix,
                server.c_str());
    std::fflush(stdout);
    return 0;
}

int run_vlan_leave(const char* iface, const char* id) {
    const std::string sub = sub_name(iface, id);
    exec_wait({"ip", "link", "del", sub});  // removing the sub-interface drops the lease
    std::printf("LEFT|vlan=%s\n", id);
    std::fflush(stdout);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    ::signal(SIGTERM, on_signal);
    ::signal(SIGINT, on_signal);
    pass_net_caps_to_children();
    if (argc >= 3 && std::strcmp(argv[1], "lldp") == 0) return run_lldp(argv[2]);
    if (argc >= 3 && std::strcmp(argv[1], "dhcp") == 0) return run_dhcp(argv[2]);
    if (argc >= 4 && std::strcmp(argv[1], "arp") == 0) return run_arp(argv[2], argv[3]);
    if (argc >= 3 && std::strcmp(argv[1], "vlan-watch") == 0) return run_vlan_watch(argv[2]);
    if (argc >= 4 && std::strcmp(argv[1], "vlan-join") == 0) return run_vlan_join(argv[2], argv[3]);
    if (argc >= 4 && std::strcmp(argv[1], "vlan-leave") == 0) return run_vlan_leave(argv[2], argv[3]);
    std::printf("ERR usage: netdiag <lldp|dhcp|arp|vlan-watch|vlan-join|vlan-leave> <iface> [arg]\n");
    return 2;
}
