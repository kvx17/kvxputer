#include "eth_stat.h"

#include "net_info.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace platform {
namespace {

std::string read_sysfs(const std::string& iface, const char* leaf) {
    std::ifstream in("/sys/class/net/" + iface + "/" + leaf);
    std::string v;
    if (in) std::getline(in, v);
    // Trim trailing whitespace/newline.
    while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' ')) v.pop_back();
    return v;
}

// Default gateway for `iface` from /proc/net/route (little-endian hex).
std::string default_gateway(const std::string& iface) {
    std::ifstream in("/proc/net/route");
    if (!in) return {};
    std::string line;
    std::getline(in, line);  // header
    std::string best;
    while (std::getline(in, line)) {
        std::istringstream ss(line);
        std::string name, dest, gw;
        ss >> name >> dest >> gw;
        if (dest != "00000000") continue;  // default route only
        if (!iface.empty() && name != iface) continue;
        unsigned long g = std::strtoul(gw.c_str(), nullptr, 16);
        if (g == 0) continue;
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%lu.%lu.%lu.%lu", g & 0xFF, (g >> 8) & 0xFF, (g >> 16) & 0xFF,
                      (g >> 24) & 0xFF);
        best = buf;
        break;
    }
    return best;
}

// First non-loopback nameserver from resolv.conf (skips 127.* stub resolvers).
std::string first_dns() {
    const char* files[] = {"/run/systemd/resolve/resolv.conf", "/etc/resolv.conf"};
    for (const char* f : files) {
        std::ifstream in(f);
        if (!in) continue;
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("nameserver", 0) != 0) continue;
            std::istringstream ss(line);
            std::string kw, ip;
            ss >> kw >> ip;
            if (!ip.empty() && ip.rfind("127.", 0) != 0) return ip;
        }
    }
    return {};
}

} // namespace

std::string pick_eth_iface(const std::string& override_name) {
    namespace fs = std::filesystem;
    // Enumerate real wired NICs straight from /sys/class/net so a port with no
    // IP yet (link down, 802.1X, waiting on DHCP) still shows up.
    std::vector<std::string> wired;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator("/sys/class/net", ec)) {
        const std::string n = e.path().filename().string();
        if (n == "lo") continue;
        if (n.rfind("wl", 0) == 0 || n.rfind("p2p", 0) == 0) continue;
        if (fs::exists(e.path() / "wireless")) continue;       // Wi-Fi
        if (!fs::exists(e.path() / "device")) continue;        // skip virtual (veth, docker, ...)
        wired.push_back(n);
    }
    if (!override_name.empty() &&
        std::find(wired.begin(), wired.end(), override_name) != wired.end())
        return override_name;
    // en*/eth* first, then the rest; among equals prefer a carrier that is up.
    auto rank = [](const std::string& n) { return (n.rfind("en", 0) == 0 || n.rfind("eth", 0) == 0) ? 0 : 1; };
    std::sort(wired.begin(), wired.end(), [&](const std::string& a, const std::string& b) {
        return rank(a) < rank(b);
    });
    std::string first;
    for (const auto& n : wired) {
        if (first.empty()) first = n;
        std::ifstream c("/sys/class/net/" + n + "/carrier");
        std::string v;
        if (c && std::getline(c, v) && v == "1") return n;  // prefer a live link
    }
    return first;
}

EthStat read_eth_stat(const std::string& iface, long flap_base) {
    EthStat s;
    s.iface = iface;
    if (iface.empty()) {
        s.error = "no wired interface";
        return s;
    }
    s.present = true;
    s.carrier = read_sysfs(iface, "carrier") == "1";
    s.hw = read_sysfs(iface, "address");
    const std::string cc = read_sysfs(iface, "carrier_changes");
    if (!cc.empty()) {
        s.carrier_changes = std::strtol(cc.c_str(), nullptr, 10);
        s.flaps = (s.carrier_changes - flap_base) / 2;
        if (s.flaps < 0) s.flaps = 0;
    }
    if (s.carrier) {
        const std::string sp = read_sysfs(iface, "speed");
        if (!sp.empty()) s.speed_mbps = static_cast<int>(std::strtol(sp.c_str(), nullptr, 10));
        s.duplex = read_sysfs(iface, "duplex");
    }

    std::string err;
    const NetIface ni = find_iface(iface, err);
    s.ipv4 = ni.ipv4;
    s.prefix = ni.prefix;
    s.gateway = default_gateway(iface);
    if (s.gateway.empty()) s.gateway = ni.gateway;
    s.dns = ni.dns.empty() ? first_dns() : ni.dns;
    if (s.dns.empty()) s.dns = first_dns();
    return s;
}

} // namespace platform
