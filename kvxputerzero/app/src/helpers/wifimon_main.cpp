// kvxputerzero-wifimon — privileged helper for WiFi Analyzer monitor capture.
// Grant: sudo setcap cap_net_admin,cap_net_raw+ep <this binary>
//
// Usage: kvxputerzero-wifimon <iface>
//        kvxputerzero-wifimon <iface> --ids
//        kvxputerzero-wifimon <iface> --hold
// Stdin:  "F <mhz>\n" set frequency, "C <ch>\n" set by channel (1-14 / 32-177),
//         "Q\n" quit  (frame / hold modes)
// Stderr: "T <mhz>\n" tune ok, "E <mhz>\n" tune failed (frame mode)
// Stdout (all modes):  "OK <capture_iface>\n" on success, else one error line
//         frame mode: then length-prefixed (u32 LE) radiotap+802.11 frames
//         --ids:      then DEAUTH/DISASSOC/STATS text lines
//         --hold:     keeps monitor up for tcpdump/etc until Q / EOF

#include "ambient_net_caps.h"

#include <arpa/inet.h>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <poll.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#include <vector>

namespace {

volatile sig_atomic_t g_stop = 0;

void on_signal(int) { g_stop = 1; }

bool iface_name_ok(const char* name) {
    if (!name || !*name) return false;
    const size_t n = std::strlen(name);
    if (n < 1 || n > 15) return false;
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(name[i]);
        if (!(std::isalnum(c) || c == '.' || c == '_' || c == '-')) return false;
    }
    return true;
}

int run_cmd(const std::string& cmd) {
    return ::system(cmd.c_str());
}

std::string shell_quote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out.push_back('\'');
    return out;
}

std::string read_cmd(const std::string& cmd) {
    FILE* fp = ::popen(cmd.c_str(), "r");
    if (!fp) return {};
    std::string out;
    char buf[512];
    while (std::fgets(buf, sizeof(buf), fp)) out += buf;
    ::pclose(fp);
    return out;
}

std::string sysfs_driver(const std::string& ifname) {
    char path[256];
    std::snprintf(path, sizeof(path), "/sys/class/net/%s/device/driver", ifname.c_str());
    char link[512];
    const ssize_t n = ::readlink(path, link, sizeof(link) - 1);
    if (n <= 0) return {};
    link[n] = 0;
    const char* slash = std::strrchr(link, '/');
    return slash ? slash + 1 : link;
}

bool phy_has_monitor(const std::string& phy) {
    const std::string out = read_cmd("iw phy " + shell_quote(phy) + " info 2>/dev/null");
    bool in_modes = false;
    std::string line;
    for (size_t i = 0; i <= out.size(); ++i) {
        if (i == out.size() || out[i] == '\n') {
            if (line.find("Supported interface modes:") != std::string::npos) {
                in_modes = true;
            } else if (in_modes) {
                if (line.find("monitor") != std::string::npos) return true;
                if (!line.empty() && line[0] != '\t' && line[0] != ' ') in_modes = false;
            }
            line.clear();
        } else {
            line.push_back(out[i]);
        }
    }
    return false;
}

bool iface_exists(const std::string& ifname) {
    char path[256];
    std::snprintf(path, sizeof(path), "/sys/class/net/%s", ifname.c_str());
    return ::access(path, F_OK) == 0;
}

bool iface_is_monitor(const std::string& ifname) {
    const std::string out = read_cmd("iw dev " + shell_quote(ifname) + " info 2>/dev/null");
    return out.find("type monitor") != std::string::npos;
}

// Prefer sysfs — file caps on this helper do not pass to `iw` children.
std::string iface_phy_sysfs(const std::string& ifname) {
    char path[256];
    std::snprintf(path, sizeof(path), "/sys/class/net/%s/phy80211", ifname.c_str());
    char link[512];
    const ssize_t n = ::readlink(path, link, sizeof(link) - 1);
    if (n <= 0) return {};
    link[n] = 0;
    const char* slash = std::strrchr(link, '/');
    const char* name = slash ? slash + 1 : link;
    if (std::strncmp(name, "phy", 3) == 0) return name;
    return {};
}

std::string iface_phy_iw(const std::string& ifname) {
    const std::string out = read_cmd("iw dev " + shell_quote(ifname) + " info 2>/dev/null");
    const auto p = out.find("wiphy ");
    if (p != std::string::npos) {
        int n = 0;
        if (std::sscanf(out.c_str() + p, "wiphy %d", &n) == 1) {
            return "phy" + std::to_string(n);
        }
    }
    return {};
}

std::string iface_phy(const std::string& ifname) {
    std::string phy = iface_phy_sysfs(ifname);
    if (!phy.empty()) return phy;
    return iface_phy_iw(ifname);
}

int channel_to_mhz(int ch) {
    if (ch >= 1 && ch <= 13) return 2407 + ch * 5;
    if (ch == 14) return 2484;
    if (ch >= 32 && ch <= 177) return 5000 + ch * 5;
    return 0;
}

int mhz_to_channel(int mhz) {
    if (mhz == 2484) return 14;
    if (mhz >= 2412 && mhz <= 2472) return (mhz - 2407) / 5;
    if (mhz >= 5160 && mhz <= 5885) return (mhz - 5000) / 5;
    if (mhz >= 5955 && mhz <= 7115) return (mhz - 5950) / 5;
    return 0;
}

struct Session {
    std::string requested;
    std::string capture; // may be kvxmon
    std::string phy;
    bool created_mon{false};
    bool deleted_sta{false};
    bool unmanaged{false};
    int sock{-1};
};

bool set_freq(Session& s, int mhz) {
    if (mhz < 2412 || mhz > 7115) return false;
    // Prefer plain MHz; some USB drivers reject HT20. Fall back to channel number.
    const std::string by_freq =
        "iw dev " + shell_quote(s.capture) + " set freq " + std::to_string(mhz) + " 2>/dev/null";
    if (run_cmd(by_freq) == 0) return true;
    const int ch = mhz_to_channel(mhz);
    if (ch <= 0) return false;
    const std::string by_ch =
        "iw dev " + shell_quote(s.capture) + " set channel " + std::to_string(ch) + " 2>/dev/null";
    return run_cmd(by_ch) == 0;
}

void restore(Session& s) {
    if (s.sock >= 0) {
        ::close(s.sock);
        s.sock = -1;
    }
    if (!s.capture.empty()) {
        run_cmd("ip link set " + shell_quote(s.capture) + " down 2>/dev/null");
        if (s.created_mon) {
            run_cmd("iw dev " + shell_quote(s.capture) + " del 2>/dev/null");
            if (s.deleted_sta && !s.requested.empty() && !s.phy.empty()) {
                run_cmd("iw phy " + shell_quote(s.phy) + " interface add " + shell_quote(s.requested) +
                        " type managed 2>/dev/null");
                run_cmd("ip link set " + shell_quote(s.requested) + " up 2>/dev/null");
            }
        } else {
            run_cmd("iw dev " + shell_quote(s.capture) + " set type managed 2>/dev/null");
            run_cmd("ip link set " + shell_quote(s.capture) + " up 2>/dev/null");
        }
    }
    if (s.unmanaged && !s.requested.empty()) {
        run_cmd("nmcli device set " + shell_quote(s.requested) + " managed yes 2>/dev/null");
        s.unmanaged = false;
    }
}

bool setup(Session& s, std::string& err) {
    if (!iface_exists(s.requested)) {
        err = "interface " + s.requested + " not found";
        return false;
    }
    const std::string driver = sysfs_driver(s.requested);
    if (driver == "brcmfmac") {
        err = "onboard brcmfmac blocked";
        return false;
    }
    s.phy = iface_phy(s.requested);
    if (s.phy.empty()) {
        err = "cannot resolve phy for " + s.requested;
        return false;
    }
    if (!phy_has_monitor(s.phy)) {
        err = "phy lacks monitor mode (" + s.phy + " on " + s.requested + ")";
        return false;
    }

    run_cmd("nmcli device set " + shell_quote(s.requested) + " managed no 2>/dev/null");
    s.unmanaged = true;

    run_cmd("ip link set " + shell_quote(s.requested) + " down 2>/dev/null");
    if (run_cmd("iw dev " + shell_quote(s.requested) + " set type monitor 2>/dev/null") == 0) {
        s.capture = s.requested;
        s.created_mon = false;
    } else {
        // Some drivers refuse type change on the STA iface — delete and add a monitor iface.
        if (run_cmd("iw dev " + shell_quote(s.requested) + " del 2>/dev/null") == 0) {
            s.deleted_sta = true;
        }
        if (run_cmd("iw phy " + shell_quote(s.phy) + " interface add kvxmon type monitor 2>/dev/null") !=
            0) {
            err = "failed to create monitor iface on " + s.phy;
            return false;
        }
        if (!iface_exists("kvxmon")) {
            err = "kvxmon missing after create";
            return false;
        }
        s.capture = "kvxmon";
        s.created_mon = true;
    }

    // Promiscuous flags so other BSS beacons are delivered.
    run_cmd("iw dev " + shell_quote(s.capture) + " set monitor otherbss control 2>/dev/null");

    if (run_cmd("ip link set " + shell_quote(s.capture) + " up 2>/dev/null") != 0) {
        err = "failed to bring monitor iface up";
        return false;
    }

    // A session that just ended may still be restoring this stick to managed (its helper
    // gets ~1 s before SIGTERM); its late "set type managed" can undo ours. Re-apply briefly.
    for (int i = 0; i < 10 && !iface_is_monitor(s.capture); ++i) {
        ::usleep(150000);
        run_cmd("nmcli device set " + shell_quote(s.requested) + " managed no 2>/dev/null");
        run_cmd("ip link set " + shell_quote(s.capture) + " down 2>/dev/null");
        run_cmd("iw dev " + shell_quote(s.capture) + " set type monitor 2>/dev/null");
        run_cmd("iw dev " + shell_quote(s.capture) + " set monitor otherbss control 2>/dev/null");
        run_cmd("ip link set " + shell_quote(s.capture) + " up 2>/dev/null");
    }
    if (!iface_is_monitor(s.capture)) {
        err = "iface not in monitor mode (" + s.capture + ")";
        return false;
    }

    // Park on ch1 so the first client dwell is not on an unset radio.
    (void)set_freq(s, 2412);

    const int ifindex = static_cast<int>(::if_nametoindex(s.capture.c_str()));
    if (ifindex == 0) {
        err = "if_nametoindex failed";
        return false;
    }

    s.sock = ::socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
    if (s.sock < 0) {
        err = "AF_PACKET denied (need cap_net_raw). sudo setcap cap_net_admin,cap_net_raw+ep "
              "/usr/lib/kvxputerzero/kvxputerzero-wifimon";
        return false;
    }

    sockaddr_ll addr{};
    addr.sll_family = AF_PACKET;
    addr.sll_protocol = htons(ETH_P_ALL);
    addr.sll_ifindex = ifindex;
    if (::bind(s.sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        err = "bind failed";
        return false;
    }

    const int flags = ::fcntl(s.sock, F_GETFL, 0);
    ::fcntl(s.sock, F_SETFL, flags | O_NONBLOCK);
    return true;
}

void ack_tune(int mhz, bool ok) {
    std::fprintf(stderr, "%c %d\n", ok ? 'T' : 'E', mhz);
    std::fflush(stderr);
}

bool write_all(int fd, const void* data, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t left = len;
    while (left) {
        const ssize_t n = ::write(fd, p, left);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        p += n;
        left -= static_cast<size_t>(n);
    }
    return true;
}

} // namespace

size_t radiotap_len(const uint8_t* pkt, size_t len) {
    if (len < 8 || pkt[0] != 0) return 0;
    const uint16_t it_len = static_cast<uint16_t>(pkt[2]) | (static_cast<uint16_t>(pkt[3]) << 8);
    if (it_len < 8 || it_len > len) return 0;
    return it_len;
}

int8_t radiotap_rssi(const uint8_t* pkt, size_t it_len) {
    if (it_len < 8) return -128;
    const uint32_t present = static_cast<uint32_t>(pkt[4]) | (static_cast<uint32_t>(pkt[5]) << 8) |
                             (static_cast<uint32_t>(pkt[6]) << 16) | (static_cast<uint32_t>(pkt[7]) << 24);
    size_t off = 8;
    auto skip = [&](size_t n) {
        if (off + n > it_len) off = it_len;
        else off += n;
    };
    if (present & (1u << 0)) skip(8);  // TSFT
    if (present & (1u << 1)) skip(1);  // Flags
    if (present & (1u << 2)) skip(1);  // Rate
    if (present & (1u << 3)) skip(4);  // Channel
    if (present & (1u << 4)) skip(2);  // FHSS
    if (present & (1u << 5)) {
        if (off < it_len) return static_cast<int8_t>(pkt[off]);
    }
    return -128;
}

void mac_str(const uint8_t* m, char* out, size_t n) {
    std::snprintf(out, n, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

int run_ids_mode(Session& s) {
    // Auto-hop 2.4 GHz only; emit text lines for deauth / disassoc.
    static constexpr int kHopMhz[] = {2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462};
    static constexpr int kNhop = 11;
    uint8_t pkt[4096];
    int hop_i = 0;
    uint64_t total = 0;
    uint64_t window = 0;
    auto window_t0 = std::chrono::steady_clock::now();
    auto hop_t0 = window_t0;
    set_freq(s, kHopMhz[0]);

    {
        const int flags = ::fcntl(STDIN_FILENO, F_GETFL, 0);
        ::fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
    }
    std::string cmd_buf;

    while (!g_stop) {
        pollfd fds[2]{};
        fds[0].fd = STDIN_FILENO;
        fds[0].events = POLLIN;
        fds[1].fd = s.sock;
        fds[1].events = POLLIN;
        const int pr = ::poll(fds, 2, 100);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }

        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            char buf[64];
            const ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
            if (n == 0) break;
            if (n > 0) {
                cmd_buf.append(buf, buf + n);
                if (cmd_buf.find('Q') != std::string::npos || cmd_buf.find('q') != std::string::npos) {
                    g_stop = 1;
                    break;
                }
            }
        }

        const auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - hop_t0).count() >= 350) {
            hop_i = (hop_i + 1) % kNhop;
            set_freq(s, kHopMhz[hop_i]);
            hop_t0 = now;
        }
        const int hop_ch = mhz_to_channel(kHopMhz[hop_i]);
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - window_t0).count() >= 1000) {
            std::printf("STATS total=%llu rate=%llu/s ch=%d\n",
                        static_cast<unsigned long long>(total),
                        static_cast<unsigned long long>(window), hop_ch);
            std::fflush(stdout);
            window = 0;
            window_t0 = now;
        }

        if (!(fds[1].revents & POLLIN)) continue;
        for (;;) {
            const ssize_t n = ::recv(s.sock, pkt, sizeof(pkt), 0);
            if (n <= 0) break;
            const size_t rt = radiotap_len(pkt, static_cast<size_t>(n));
            if (rt == 0 || rt + 16 > static_cast<size_t>(n)) continue;
            const uint8_t* body = pkt + rt;
            const uint8_t fc0 = body[0];
            const char* kind = nullptr;
            if (fc0 == 0xC0) kind = "DEAUTH";
            else if (fc0 == 0xA0) kind = "DISASSOC";
            else continue;
            char src[24], dst[24];
            mac_str(body + 10, src, sizeof(src));
            mac_str(body + 4, dst, sizeof(dst));
            const int8_t rssi = radiotap_rssi(pkt, rt);
            ++total;
            ++window;
            std::printf("%s %s -> %s ch=%d rssi=%d\n", kind, src, dst, hop_ch, static_cast<int>(rssi));
            std::fflush(stdout);
        }
    }
    return 0;
}

int run_hold_mode(Session& s) {
    // Hop 2.4 GHz so tcpdump/sniffer/probes see more than a single channel.
    static constexpr int kHopMhz[] = {2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462};
    static constexpr int kNhop = 11;
    int hop_i = 0;
    set_freq(s, kHopMhz[0]);
    auto hop_t0 = std::chrono::steady_clock::now();
    {
        const int flags = ::fcntl(STDIN_FILENO, F_GETFL, 0);
        ::fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
    }
    std::string cmd_buf;
    while (!g_stop) {
        pollfd fd{};
        fd.fd = STDIN_FILENO;
        fd.events = POLLIN;
        const int pr = ::poll(&fd, 1, 100);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (fd.revents & (POLLIN | POLLHUP | POLLERR)) {
            char buf[64];
            const ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
            if (n == 0) break;
            if (n > 0) {
                cmd_buf.append(buf, buf + n);
                if (cmd_buf.find('Q') != std::string::npos || cmd_buf.find('q') != std::string::npos) {
                    break;
                }
            }
        }
        const auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - hop_t0).count() >= 350) {
            hop_i = (hop_i + 1) % kNhop;
            set_freq(s, kHopMhz[hop_i]);
            hop_t0 = now;
        }
    }
    return 0;
}

int main(int argc, char** argv) {
    const bool ids = (argc == 3 && std::strcmp(argv[2], "--ids") == 0);
    const bool hold = (argc == 3 && std::strcmp(argv[2], "--hold") == 0);
    if ((argc != 2 && !ids && !hold) || !iface_name_ok(argv[1])) {
        std::fprintf(stderr, "usage: kvxputerzero-wifimon <iface> [--ids|--hold]\n");
        return 2;
    }

    std::signal(SIGTERM, on_signal);
    std::signal(SIGINT, on_signal);
    std::signal(SIGPIPE, SIG_IGN);
    pass_net_caps_to_children();

    Session s;
    s.requested = argv[1];
    std::string err;
    if (!setup(s, err)) {
        std::printf("%s\n", err.c_str());
        std::fflush(stdout);
        restore(s);
        return 1;
    }
    std::printf("OK %s\n", s.capture.c_str());
    std::fflush(stdout);

    if (hold) {
        const int rc = run_hold_mode(s);
        restore(s);
        return rc;
    }

    if (ids) {
        const int rc = run_ids_mode(s);
        restore(s);
        return rc;
    }

    {
        const int flags = ::fcntl(STDIN_FILENO, F_GETFL, 0);
        ::fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
    }

    std::string cmd_buf;
    uint8_t pkt[4096];

    while (!g_stop) {
        pollfd fds[2]{};
        fds[0].fd = STDIN_FILENO;
        fds[0].events = POLLIN;
        fds[1].fd = s.sock;
        fds[1].events = POLLIN;

        const int pr = ::poll(fds, 2, 200);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }

        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            char buf[128];
            const ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
            if (n == 0) break;
            if (n > 0) {
                cmd_buf.append(buf, buf + n);
                size_t pos;
                while ((pos = cmd_buf.find('\n')) != std::string::npos) {
                    std::string line = cmd_buf.substr(0, pos);
                    cmd_buf.erase(0, pos + 1);
                    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                    if (line == "Q" || line == "q") {
                        g_stop = 1;
                        break;
                    }
                    if (line.size() >= 3 && (line[0] == 'F' || line[0] == 'f') && line[1] == ' ') {
                        int mhz = 0;
                        if (std::sscanf(line.c_str() + 2, "%d", &mhz) == 1) {
                            ack_tune(mhz, set_freq(s, mhz));
                        }
                    } else if (line.size() >= 3 && (line[0] == 'C' || line[0] == 'c') && line[1] == ' ') {
                        int ch = 0;
                        if (std::sscanf(line.c_str() + 2, "%d", &ch) == 1) {
                            const int mhz = channel_to_mhz(ch);
                            if (mhz) ack_tune(mhz, set_freq(s, mhz));
                            else ack_tune(0, false);
                        }
                    }
                }
            }
        }

        if (g_stop) break;

        if (fds[1].revents & POLLIN) {
            for (;;) {
                const ssize_t n = ::recv(s.sock, pkt, sizeof(pkt), 0);
                if (n <= 0) break;
                const uint32_t len = static_cast<uint32_t>(n);
                uint8_t hdr[4] = {
                    static_cast<uint8_t>(len & 0xff),
                    static_cast<uint8_t>((len >> 8) & 0xff),
                    static_cast<uint8_t>((len >> 16) & 0xff),
                    static_cast<uint8_t>((len >> 24) & 0xff),
                };
                if (!write_all(STDOUT_FILENO, hdr, 4)) {
                    g_stop = 1;
                    break;
                }
                if (!write_all(STDOUT_FILENO, pkt, static_cast<size_t>(n))) {
                    g_stop = 1;
                    break;
                }
            }
        }
    }

    restore(s);
    return 0;
}
