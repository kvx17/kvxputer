#include "wifi_monitor.h"

#include "i18n.h"
#include "shell_util.h"
#include "user_paths.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <signal.h>
#include <sstream>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace platform {
namespace {

std::string config_dir() {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME")) {
        if (*xdg) {
            const fs::path root = fs::path(xdg) / "kvxputerzero";
            fs::create_directories(root, ec);
            return root.string();
        }
    }
    if (const char* home = std::getenv("HOME")) {
        if (*home) {
            const fs::path root = fs::path(home) / ".config" / "kvxputerzero";
            fs::create_directories(root, ec);
            return root.string();
        }
    }
    const fs::path root = fs::path(".") / "kvxputerzero-config";
    fs::create_directories(root, ec);
    return root.string();
}

std::string config_file(const char* name) {
    return (std::filesystem::path(config_dir()) / name).string();
}

std::string read_file_trim(const std::filesystem::path& p) {
    std::ifstream in(p);
    if (!in) return {};
    std::string s;
    std::getline(in, s);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s;
}

std::string sysfs_driver(const std::string& ifname) {
    const auto link = std::filesystem::path("/sys/class/net") / ifname / "device" / "driver";
    std::error_code ec;
    if (!std::filesystem::exists(link, ec)) return {};
    auto target = std::filesystem::read_symlink(link, ec);
    if (ec) return {};
    return target.filename().string();
}

void fill_usb_info(const std::string& ifname, std::string& product, std::string& vid_pid) {
    product.clear();
    vid_pid.clear();
    namespace fs = std::filesystem;
    fs::path device = fs::path("/sys/class/net") / ifname / "device";
    std::error_code ec;
    for (int i = 0; i < 8; ++i) {
        if (!fs::exists(device, ec)) break;
        const auto id_vendor = read_file_trim(device / "idVendor");
        const auto id_product = read_file_trim(device / "idProduct");
        if (!id_vendor.empty() && !id_product.empty()) {
            vid_pid = id_vendor + ":" + id_product;
            product = read_file_trim(device / "product");
            if (product.empty()) product = "USB " + vid_pid;
            return;
        }
        device = device.parent_path();
    }
}

bool iface_name_ok(const std::string& name) {
    if (name.empty() || name.size() > 15) return false;
    for (char c : name) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

struct PhyInfo {
    std::string name;
    bool monitor{false};
};

std::vector<PhyInfo> parse_iw_phy(const std::string& text) {
    std::vector<PhyInfo> out;
    PhyInfo cur;
    bool in_modes = false;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        if (line.rfind("Wiphy ", 0) == 0) {
            if (!cur.name.empty()) out.push_back(cur);
            cur = {};
            cur.name = line.substr(6);
            while (!cur.name.empty() && cur.name.back() == ' ') cur.name.pop_back();
            in_modes = false;
            continue;
        }
        if (line.find("Supported interface modes:") != std::string::npos) {
            in_modes = true;
            continue;
        }
        if (in_modes) {
            if (!line.empty() && line[0] == '\t' && line.find('\t', 1) == std::string::npos &&
                line.find("Supported") == std::string::npos) {
                if (line.size() > 1 && line[1] != '\t' && line.find(':') != std::string::npos) {
                    in_modes = false;
                }
            }
            if (in_modes && line.find("monitor") != std::string::npos) cur.monitor = true;
            if (in_modes && !line.empty() && line[0] != '\t' && line[0] != ' ') in_modes = false;
        }
    }
    if (!cur.name.empty()) out.push_back(cur);
    return out;
}

struct DevInfo {
    std::string ifname;
    std::string phy;
};

std::vector<DevInfo> parse_iw_dev(const std::string& text) {
    std::vector<DevInfo> out;
    DevInfo cur;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        if (line.rfind("phy#", 0) == 0) {
            if (!cur.ifname.empty()) out.push_back(cur);
            cur = {};
            cur.phy = "phy" + line.substr(4);
            continue;
        }
        const auto pos = line.find("Interface ");
        if (pos != std::string::npos) {
            if (!cur.ifname.empty()) out.push_back(cur);
            DevInfo next;
            next.phy = cur.phy;
            next.ifname = line.substr(pos + 10);
            while (!next.ifname.empty() && (next.ifname.back() == '\r' || next.ifname.back() == ' '))
                next.ifname.pop_back();
            cur = next;
        }
    }
    if (!cur.ifname.empty()) out.push_back(cur);
    return out;
}

const PhyInfo* find_phy(const std::vector<PhyInfo>& phys, const std::string& name) {
    for (const auto& p : phys) {
        if (p.name == name) return &p;
    }
    return nullptr;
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

std::string iface_phy_name(const std::string& ifname) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto link = fs::path("/sys/class/net") / ifname / "phy80211";
    if (fs::exists(link, ec)) {
        auto target = fs::read_symlink(link, ec);
        if (!ec) return target.filename().string();
    }
    std::string out;
    run_shell("iw dev " + shell_quote(ifname) + " info 2>/dev/null", out);
    const auto p = out.find("wiphy ");
    if (p != std::string::npos) {
        int n = 0;
        if (std::sscanf(out.c_str() + p, "wiphy %d", &n) == 1) return "phy" + std::to_string(n);
    }
    return {};
}

struct FreqRow {
    uint16_t mhz{0};
    bool disabled{false};
    bool radar{false};
};

// Parse `iw phy <phy> info` Frequencies sections.
std::vector<FreqRow> parse_phy_freqs(const std::string& text) {
    std::vector<FreqRow> out;
    std::istringstream iss(text);
    std::string line;
    bool in_freqs = false;
    while (std::getline(iss, line)) {
        if (line.find("Frequencies:") != std::string::npos) {
            in_freqs = true;
            continue;
        }
        if (in_freqs) {
            if (!line.empty() && line[0] != '\t' && line[0] != ' ') {
                in_freqs = false;
                continue;
            }
            // "\t\t* 2412.0 MHz [1] ..."
            const auto star = line.find("* ");
            if (star == std::string::npos) continue;
            int mhz = 0;
            if (std::sscanf(line.c_str() + star + 2, "%d", &mhz) != 1) continue;
            if (mhz < 2000 || mhz > 7000) continue;
            FreqRow row;
            row.mhz = static_cast<uint16_t>(mhz);
            row.disabled = line.find("disabled") != std::string::npos;
            row.radar = line.find("radar detection") != std::string::npos ||
                        line.find("radar") != std::string::npos;
            out.push_back(row);
        }
    }
    return out;
}

void push_bin(WifiAnalyzerState& st, uint16_t mhz, bool dfs, bool hop) {
    if (st.bin_count >= WifiAnalyzerState::kBinMax) return;
    for (int i = 0; i < st.bin_count; ++i) {
        if (st.bins[i].freq_mhz == mhz) return;
    }
    WifiChannelBin& b = st.bins[st.bin_count++];
    b = {};
    b.freq_mhz = mhz;
    b.channel = wifi_freq_to_channel(mhz);
    b.band = (mhz >= 5925) ? 6 : (mhz >= 5000) ? 5 : 2;
    b.dfs = dfs;
    b.hop = hop && !dfs;
    b.rssi = -128;
}

void sort_bins(WifiAnalyzerState& st) {
    const int n = st.bin_count;
    for (int i = 0; i + 1 < n; ++i) {
        for (int j = i + 1; j < n; ++j) {
            if (st.bins[j].freq_mhz < st.bins[i].freq_mhz) std::swap(st.bins[i], st.bins[j]);
        }
    }
}

int next_hop_idx(const WifiAnalyzerState& st, int from) {
    if (st.bin_count <= 0) return 0;
    for (int step = 1; step <= st.bin_count; ++step) {
        const int i = (from + step) % st.bin_count;
        if (st.bins[i].hop) return i;
    }
    return from % st.bin_count;
}

} // namespace

uint16_t wifi_channel_to_freq(uint8_t ch) {
    if (ch >= 1 && ch <= 13) return static_cast<uint16_t>(2407 + ch * 5);
    if (ch == 14) return 2484;
    if (ch >= 32 && ch <= 177) return static_cast<uint16_t>(5000 + ch * 5);
    return 0;
}

uint8_t wifi_freq_to_channel(uint16_t mhz) {
    if (mhz == 2484) return 14;
    if (mhz >= 2412 && mhz <= 2472) return static_cast<uint8_t>((mhz - 2407) / 5);
    if (mhz >= 5160 && mhz <= 5885) return static_cast<uint8_t>((mhz - 5000) / 5);
    if (mhz >= 5955 && mhz <= 7115) return static_cast<uint8_t>((mhz - 5950) / 5);
    return 0;
}

std::vector<WifiMonitorIface> list_monitor_ifaces(std::string& error) {
    error.clear();
    std::string phy_out, dev_out;
    if (run_shell("iw phy 2>/dev/null", phy_out) != 0 || phy_out.empty()) {
        error = "iw unavailable or no wireless phys";
        return {};
    }
    run_shell("iw dev 2>/dev/null", dev_out);

    const auto phys = parse_iw_phy(phy_out);
    const auto devs = parse_iw_dev(dev_out);
    std::vector<WifiMonitorIface> out;

    for (const auto& d : devs) {
        WifiMonitorIface row;
        row.ifname = d.ifname;
        row.phy = d.phy;
        row.driver = sysfs_driver(d.ifname);
        fill_usb_info(d.ifname, row.usb_product, row.usb_vid_pid);

        const PhyInfo* phy = find_phy(phys, d.phy);
        const bool mon = phy && phy->monitor;

        if (row.driver == "brcmfmac" && !mon) {
            row.selectable = false;
            row.unavailable_reason = "onboard brcmfmac (no monitor)";
        } else if (row.driver.find("sr9800") != std::string::npos ||
                   row.driver.find("sr9900") != std::string::npos ||
                   row.driver == "cdc_ether") {
            row.selectable = false;
            row.unavailable_reason = "Ethernet (not wireless)";
        } else if (!mon) {
            row.selectable = false;
            row.unavailable_reason = "phy lacks monitor mode";
        } else if (row.driver == "brcmfmac") {
            row.selectable = false;
            row.unavailable_reason = "onboard brcmfmac (blocked)";
        } else {
            row.selectable = true;
        }
        out.push_back(std::move(row));
    }

    if (out.empty() && error.empty()) {
        error = "No monitor-capable USB adapter. Host mode switch must be toward the hub, "
                "and the stick's driver must already be loaded.";
    }
    return out;
}

std::string load_monitor_iface() {
    return read_file_trim(config_file("wifi_monitor_iface"));
}

void save_monitor_iface(const std::string& ifname) {
    const auto path = config_file("wifi_monitor_iface");
    std::ofstream out(path, std::ios::trunc);
    if (out) out << ifname << '\n';
#if !defined(_WIN32)
    ::chmod(path.c_str(), 0600);
#endif
}

bool monitor_iface_is_onboard(const std::string& ifname) {
    return ifname.empty() || ifname == "onboard" || ifname == "-";
}

bool monitor_iface_valid(const std::string& ifname, std::string& error) {
    error.clear();
    if (monitor_iface_is_onboard(ifname)) return true;
    if (!iface_name_ok(ifname)) {
        error = "invalid interface name";
        return false;
    }
    std::string enum_err;
    const auto list = list_monitor_ifaces(enum_err);
    for (const auto& r : list) {
        if (r.ifname == ifname) {
            if (!r.selectable) {
                error = r.unavailable_reason.empty() ? "iface not selectable" : r.unavailable_reason;
                return false;
            }
            return true;
        }
    }
    error = enum_err.empty() ? "saved adapter missing" : enum_err;
    return false;
}

std::string find_wifimon_helper() {
    const char* candidates[] = {
        "/usr/libexec/kvxputerzero/kvxputerzero-wifimon",
        "/usr/lib/kvxputerzero/kvxputerzero-wifimon",
        "/usr/bin/kvxputerzero-wifimon",
    };
    for (const char* c : candidates) {
        if (::access(c, X_OK) == 0) return c;
    }
    char self[4096];
    const ssize_t n = ::readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (n > 0) {
        self[n] = 0;
        std::filesystem::path p(self);
        auto sibling = p.parent_path() / "kvxputerzero-wifimon";
        if (::access(sibling.c_str(), X_OK) == 0) return sibling.string();
    }
    return {};
}

std::string wifi_ap_mac_str(const uint8_t bssid[6]) {
    char buf[18];
    std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", bssid[0], bssid[1], bssid[2],
                  bssid[3], bssid[4], bssid[5]);
    return buf;
}

std::string wifi_ap_auth_label(const WifiApEntry& ap) {
    const bool privacy = (ap.capab & 0x0010) != 0;
    if (!privacy && !ap.has_wpa && !ap.has_rsn) return "Open";
    if (ap.has_sae) return "WPA3";
    if (ap.has_rsn) return "WPA2";
    if (ap.has_wpa) return "WPA";
    if (privacy) return "WEP/Privacy";
    return "Unknown";
}

void wifi_analyzer_default_24_bins(WifiAnalyzerState& st) {
    std::array<uint8_t, WifiAnalyzerState::kBinMax> peak{};
    std::array<uint8_t, WifiAnalyzerState::kBinMax> load{};
    std::array<int8_t, WifiAnalyzerState::kBinMax> rssi{};
    std::array<uint16_t, WifiAnalyzerState::kBinMax> old_freq{};
    const int old_n = st.bin_count;
    for (int i = 0; i < old_n; ++i) {
        peak[i] = st.bins[i].peak;
        load[i] = st.bins[i].load;
        rssi[i] = st.bins[i].rssi;
        old_freq[i] = st.bins[i].freq_mhz;
    }
    st.bin_count = 0;
    for (uint8_t ch = 1; ch <= 13; ++ch) {
        push_bin(st, wifi_channel_to_freq(ch), false, true);
    }
    for (int i = 0; i < st.bin_count; ++i) {
        for (int j = 0; j < old_n; ++j) {
            if (old_freq[j] == st.bins[i].freq_mhz) {
                st.bins[i].peak = peak[j];
                st.bins[i].load = load[j];
                st.bins[i].rssi = rssi[j];
                break;
            }
        }
    }
    if (st.nav_freq == 0 || wifi_analyzer_bin_index(st, st.nav_freq) < 0) {
        st.nav_ch = 1;
        st.nav_freq = 2412;
    }
    if (st.sweep_freq == 0 || wifi_analyzer_bin_index(st, st.sweep_freq) < 0) {
        st.sweep_ch = 1;
        st.sweep_freq = 2412;
        st.sweep_idx = 0;
    }
}

bool wifi_analyzer_build_bins(WifiAnalyzerState& st, const std::string& ifname, std::string& error) {
    error.clear();
    std::array<uint8_t, WifiAnalyzerState::kBinMax> peak{};
    std::array<uint16_t, WifiAnalyzerState::kBinMax> old_freq{};
    const int old_n = st.bin_count;
    for (int i = 0; i < old_n; ++i) {
        peak[i] = st.bins[i].peak;
        old_freq[i] = st.bins[i].freq_mhz;
    }

    st.bin_count = 0;
    if (ifname.empty() || monitor_iface_is_onboard(ifname)) {
        wifi_analyzer_default_24_bins(st);
        return true;
    }

    const std::string phy = iface_phy_name(ifname);
    if (phy.empty()) {
        error = "cannot resolve phy";
        wifi_analyzer_default_24_bins(st);
        return false;
    }
    std::string text;
    run_shell("iw phy " + shell_quote(phy) + " info 2>/dev/null", text);
    const auto freqs = parse_phy_freqs(text);
    if (freqs.empty()) {
        error = "no frequencies on " + phy;
        wifi_analyzer_default_24_bins(st);
        return false;
    }

    for (const auto& f : freqs) {
        if (f.disabled) continue;
        const bool is24 = (f.mhz >= 2412 && f.mhz <= 2484);
        const bool is5 = (f.mhz >= 5160 && f.mhz <= 5885);
        if (!is24 && !is5) continue;
        // DFS: keep in table, hop=false (locked dwell only).
        push_bin(st, f.mhz, f.radar, !f.radar);
    }
    if (st.bin_count == 0) {
        error = "no usable frequencies";
        wifi_analyzer_default_24_bins(st);
        return false;
    }
    sort_bins(st);
    for (int i = 0; i < st.bin_count; ++i) {
        for (int j = 0; j < old_n; ++j) {
            if (old_freq[j] == st.bins[i].freq_mhz) {
                st.bins[i].peak = peak[j];
                break;
            }
        }
    }
    // Prefer first hoppable bin for sweep/nav.
    int first_hop = -1;
    for (int i = 0; i < st.bin_count; ++i) {
        if (st.bins[i].hop) {
            first_hop = i;
            break;
        }
    }
    if (first_hop < 0) first_hop = 0;
    st.sweep_idx = first_hop;
    st.sweep_freq = st.bins[first_hop].freq_mhz;
    st.sweep_ch = st.bins[first_hop].channel;
    if (wifi_analyzer_bin_index(st, st.nav_freq) < 0) {
        st.nav_freq = st.sweep_freq;
        st.nav_ch = st.sweep_ch;
        st.view_band = st.bins[first_hop].band;
    }
    return true;
}

int wifi_analyzer_bin_index(const WifiAnalyzerState& st, uint16_t freq_mhz) {
    if (!freq_mhz) return -1;
    for (int i = 0; i < st.bin_count; ++i) {
        if (st.bins[i].freq_mhz == freq_mhz) return i;
    }
    return -1;
}

int wifi_analyzer_bin_index_ch(const WifiAnalyzerState& st, uint8_t ch) {
    if (!ch) return -1;
    for (int i = 0; i < st.bin_count; ++i) {
        if (st.bins[i].channel == ch) return i;
    }
    return -1;
}

int wifi_analyzer_bin_count_band(const WifiAnalyzerState& st, uint8_t band) {
    int n = 0;
    for (int i = 0; i < st.bin_count; ++i) {
        if (st.bins[i].band == band) ++n;
    }
    return n;
}

int wifi_analyzer_nth_bin_band(const WifiAnalyzerState& st, uint8_t band, int nth) {
    int n = 0;
    for (int i = 0; i < st.bin_count; ++i) {
        if (st.bins[i].band != band) continue;
        if (n == nth) return i;
        ++n;
    }
    return -1;
}

void wifi_analyzer_reset(WifiAnalyzerState& st) {
    st = {};
    st.dwell_ms = 350;
    st.nav_ch = 1;
    st.nav_freq = 2412;
    st.sweep_ch = 1;
    st.sweep_freq = 2412;
    st.view_band = 2;
    wifi_analyzer_default_24_bins(st);
}

void wifi_analyzer_set_dwell(WifiAnalyzerState& st, int dwell_ms) {
    dwell_ms = std::clamp(dwell_ms, 150, 1000);
    dwell_ms = (dwell_ms / 100) * 100;
    if (dwell_ms < 150) dwell_ms = 150;
    st.dwell_ms = static_cast<uint16_t>(dwell_ms);
}

void wifi_analyzer_toggle_lock(WifiAnalyzerState& st) {
    if (st.lock_freq && st.lock_freq == st.nav_freq) {
        st.lock_ch = 0;
        st.lock_freq = 0;
    } else {
        st.lock_ch = st.nav_ch;
        st.lock_freq = st.nav_freq;
    }
}

void wifi_analyzer_toggle_band(WifiAnalyzerState& st) {
    const uint8_t next = (st.view_band == 2) ? 5 : 2;
    if (wifi_analyzer_bin_count_band(st, next) == 0) return;
    st.view_band = next;
    const int bi = wifi_analyzer_nth_bin_band(st, next, 0);
    if (bi >= 0) {
        st.nav_ch = st.bins[bi].channel;
        st.nav_freq = st.bins[bi].freq_mhz;
    }
}

void wifi_analyzer_finish_dwell(WifiAnalyzerState& st, uint32_t frame_bytes, uint32_t pkt_count,
                                int8_t peak_rssi, uint32_t elapsed_ms) {
    if (elapsed_ms < 20) elapsed_ms = 20;
    const uint32_t airtime_us = (frame_bytes * 8UL) / 6UL + pkt_count * 60UL;
    const uint32_t dwell_us = elapsed_ms * 1000UL;
    uint32_t load = dwell_us ? (airtime_us * 100UL / dwell_us) : 0;
    if (load > 100) load = 100;

    const int bi = wifi_analyzer_bin_index(st, st.sweep_freq);
    if (bi >= 0) {
        st.bins[bi].load = static_cast<uint8_t>(load);
        if (st.bins[bi].load > st.bins[bi].peak) st.bins[bi].peak = st.bins[bi].load;
        st.bins[bi].rssi = (peak_rssi == -128) ? 0 : peak_rssi;
    }

    if (st.lock_freq) {
        st.sweep_freq = st.lock_freq;
        st.sweep_ch = st.lock_ch;
        const int li = wifi_analyzer_bin_index(st, st.lock_freq);
        if (li >= 0) st.sweep_idx = li;
    } else if (st.bin_count > 0) {
        st.sweep_idx = next_hop_idx(st, st.sweep_idx);
        st.sweep_freq = st.bins[st.sweep_idx].freq_mhz;
        st.sweep_ch = st.bins[st.sweep_idx].channel;
    }
}

namespace {

bool parse_mac(const std::string& s, uint8_t out[6]) {
    unsigned v[6]{};
    if (std::sscanf(s.c_str(), "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
        return false;
    }
    for (int i = 0; i < 6; ++i) out[i] = static_cast<uint8_t>(v[i]);
    return true;
}

bool channel_ok_scan(int ch) {
    if (ch >= 1 && ch <= 14) return true;
    if (ch >= 32 && ch <= 177) return true;
    return false;
}

} // namespace

void wifi_analyzer_apply_scan(WifiAnalyzerState& st, const std::vector<WifiAp>& aps) {
    const uint8_t nav = st.nav_ch;
    const uint16_t nav_f = st.nav_freq;
    const uint16_t dwell = st.dwell_ms;
    const uint8_t lock = st.lock_ch;
    const uint16_t lock_f = st.lock_freq;
    const uint8_t view = st.view_band;

    std::array<uint8_t, WifiAnalyzerState::kBinMax> peak{};
    std::array<uint16_t, WifiAnalyzerState::kBinMax> old_freq{};
    const int old_n = st.bin_count;
    for (int i = 0; i < old_n; ++i) {
        peak[i] = st.bins[i].peak;
        old_freq[i] = st.bins[i].freq_mhz;
    }

    for (auto& a : st.aps) a = {};
    st.ap_count = 0;

    // Always show 2.4 bins 1–13; add 5 GHz bins only for APs seen (no empty 5 GHz columns).
    st.bin_count = 0;
    for (uint8_t ch = 1; ch <= 13; ++ch) push_bin(st, wifi_channel_to_freq(ch), false, true);

    auto fill_ap = [](WifiApEntry& ap, const WifiAp& src, uint8_t ch) -> bool {
        ap = {};
        if (!parse_mac(src.bssid, ap.bssid)) return false;
        ap.used = true;
        ap.channel = ch;
        ap.rssi = static_cast<int8_t>(src.rssi);
        const size_t n = std::min<size_t>(32, src.ssid.size());
        if (n) {
            std::memcpy(ap.ssid, src.ssid.data(), n);
            ap.ssid[n] = 0;
            ap.ssid_len = static_cast<uint8_t>(n);
        }
        ap.hidden = src.ssid.empty();
        const std::string& sec = src.security_raw.empty() ? src.security : src.security_raw;
        ap.has_sae = sec.find("WPA3") != std::string::npos || sec.find("SAE") != std::string::npos;
        ap.has_rsn = ap.has_sae || sec.find("WPA2") != std::string::npos || sec.find("RSN") != std::string::npos;
        ap.has_wpa = sec.find("WPA1") != std::string::npos ||
                     (sec.find("WPA") != std::string::npos && !ap.has_rsn);
        ap.capab = src.open ? 0 : 0x10;
        ap.pmf = src.pmf;
        return true;
    };

    for (const auto& src : aps) {
        if (!channel_ok_scan(src.channel)) continue;
        const uint8_t ch = static_cast<uint8_t>(src.channel);
        const uint16_t mhz = wifi_channel_to_freq(ch);
        if (!mhz) continue;
        if (mhz >= 5000) push_bin(st, mhz, false, true);

        int bi = wifi_analyzer_bin_index(st, mhz);
        if (bi >= 0) {
            if (src.rssi > st.bins[bi].rssi) st.bins[bi].rssi = static_cast<int8_t>(src.rssi);
        }

        if (st.ap_count < WifiAnalyzerState::kApMax) {
            if (fill_ap(st.aps[st.ap_count], src, ch)) st.ap_count++;
            continue;
        }
        int weakest = 0;
        for (int a = 1; a < WifiAnalyzerState::kApMax; ++a) {
            if (st.aps[a].rssi < st.aps[weakest].rssi) weakest = a;
        }
        if (src.rssi <= st.aps[weakest].rssi) continue;
        (void)fill_ap(st.aps[weakest], src, ch);
    }

    sort_bins(st);

    // Restore peaks; set load from AP density.
    for (int i = 0; i < st.bin_count; ++i) {
        for (int j = 0; j < old_n; ++j) {
            if (old_freq[j] == st.bins[i].freq_mhz) {
                st.bins[i].peak = peak[j];
                break;
            }
        }
        uint16_t count = 0;
        for (int a = 0; a < WifiAnalyzerState::kApMax; ++a) {
            if (st.aps[a].used && st.aps[a].channel == st.bins[i].channel) ++count;
        }
        uint32_t load = count * 12u;
        if (load > 100) load = 100;
        st.bins[i].load = static_cast<uint8_t>(load);
        if (st.bins[i].load > st.bins[i].peak) st.bins[i].peak = st.bins[i].load;
        if (st.bins[i].rssi == -128) st.bins[i].rssi = 0;
    }

    st.nav_ch = nav;
    st.nav_freq = nav_f ? nav_f : wifi_channel_to_freq(nav);
    st.dwell_ms = dwell;
    st.lock_ch = lock;
    st.lock_freq = lock_f;
    st.view_band = view;
    if (wifi_analyzer_bin_index(st, st.nav_freq) < 0 && st.bin_count > 0) {
        st.nav_freq = st.bins[0].freq_mhz;
        st.nav_ch = st.bins[0].channel;
    }
    if (lock_f) {
        st.sweep_freq = lock_f;
        st.sweep_ch = lock;
    } else if (st.bin_count > 0) {
        st.sweep_idx = next_hop_idx(st, st.sweep_idx);
        st.sweep_freq = st.bins[st.sweep_idx].freq_mhz;
        st.sweep_ch = st.bins[st.sweep_idx].channel;
    }
}

namespace {

void parse_ies(WifiApEntry& ap, const uint8_t* ie, int ie_len) {
    ap.has_wpa = false;
    ap.has_rsn = false;
    ap.has_sae = false;
    WifiPmf pmf = WifiPmf::Unknown;
    bool saw_rsn = false;
    bool truncated = false;
    int pos = 0;
    while (pos + 1 < ie_len) {
        const uint8_t tag = ie[pos];
        const uint8_t tlen = ie[pos + 1];
        if (pos + 2 + tlen > ie_len) {
            truncated = true;
            break;
        }
        const uint8_t* val = ie + pos + 2;
        if (tag == 0) {
            if (tlen == 0) {
                ap.hidden = true;
            } else {
                const uint8_t n = tlen > 32 ? 32 : tlen;
                std::memcpy(ap.ssid, val, n);
                ap.ssid[n] = 0;
                ap.ssid_len = n;
                if (ap.hidden || ap.revealed[0] == 0) {
                    std::memcpy(ap.revealed, ap.ssid, n + 1);
                }
            }
        } else if (tag == 3 && tlen >= 1) {
            ap.channel = val[0];
        } else if (tag == 0x30) {
            ap.has_rsn = true;
            saw_rsn = true;
            pmf = wifi_pmf_from_rsn(val, tlen);
            if (tlen >= 8) {
                for (int i = 0; i + 3 < tlen; ++i) {
                    if (val[i] == 0x00 && val[i + 1] == 0x0F && val[i + 2] == 0xAC && val[i + 3] == 0x08) {
                        ap.has_sae = true;
                        break;
                    }
                }
            }
        } else if (tag == 0xDD && tlen >= 4) {
            if (val[0] == 0x00 && val[1] == 0x50 && val[2] == 0xF2 && val[3] == 0x01) ap.has_wpa = true;
        }
        pos += 2 + tlen;
    }
    // A cut-off frame must not wipe a PMF value learned from an earlier beacon.
    if (saw_rsn) ap.pmf = pmf;
    else if (!truncated) ap.pmf = WifiPmf::None;
}

} // namespace

void wifi_analyzer_ingest_frame(WifiAnalyzerState& st, const uint8_t* frame, size_t len, int8_t rssi_dbm,
                                uint8_t radiotap_ch, uint32_t& out_bytes, uint32_t& out_pkts,
                                int8_t& out_peak_rssi) {
    out_bytes += static_cast<uint32_t>(len);
    out_pkts += 1;
    if (rssi_dbm > out_peak_rssi) out_peak_rssi = rssi_dbm;

    if (len < 36) return;
    const uint8_t ftype = frame[0];
    if (ftype != 0x80 && ftype != 0x50) return;

    uint8_t bssid[6];
    std::memcpy(bssid, frame + 16, 6);
    const uint16_t beacon_interval =
        static_cast<uint16_t>(frame[32]) | (static_cast<uint16_t>(frame[33]) << 8);
    const uint16_t capab = static_cast<uint16_t>(frame[34]) | (static_cast<uint16_t>(frame[35]) << 8);

    int ie_off = 36;
    int ie_avail = static_cast<int>(len) - ie_off;
    if (ie_avail < 0) ie_avail = 0;

    int found = -1;
    for (int a = 0; a < WifiAnalyzerState::kApMax; ++a) {
        if (!st.aps[a].used) continue;
        if (std::memcmp(st.aps[a].bssid, bssid, 6) == 0) {
            found = a;
            break;
        }
    }
    if (found < 0) {
        if (st.ap_count >= WifiAnalyzerState::kApMax) {
            int weakest = 0;
            for (int a = 1; a < WifiAnalyzerState::kApMax; ++a) {
                if (st.aps[a].rssi < st.aps[weakest].rssi) weakest = a;
            }
            found = weakest;
        } else {
            for (int a = 0; a < WifiAnalyzerState::kApMax; ++a) {
                if (!st.aps[a].used) {
                    found = a;
                    st.ap_count++;
                    break;
                }
            }
        }
    }
    if (found < 0) return;

    WifiApEntry& ap = st.aps[found];
    const bool was_new = !ap.used;
    ap.used = true;
    std::memcpy(ap.bssid, bssid, 6);
    ap.rssi = rssi_dbm;
    if (radiotap_ch) ap.channel = radiotap_ch;
    ap.beacon_interval = beacon_interval;
    ap.capab = capab;
    if (was_new) {
        ap.ssid[0] = 0;
        ap.ssid_len = 0;
        ap.revealed[0] = 0;
        ap.hidden = false;
    }
    if (ie_avail > 0) parse_ies(ap, frame + ie_off, ie_avail);
}

bool wifi_sta_from_data_frame(const uint8_t* frame, size_t len, const uint8_t bssid[6],
                              uint8_t sta_out[6]) {
    if (!frame || !bssid || !sta_out || len < 24) return false;
    if ((frame[0] & 0x0c) != 0x08) return false;
    const bool to_ds = (frame[1] & 0x01) != 0;
    const bool from_ds = (frame[1] & 0x02) != 0;
    const uint8_t* addr1 = frame + 4;
    const uint8_t* addr2 = frame + 10;
    const uint8_t* addr3 = frame + 16;
    if (to_ds && !from_ds) {
        if (std::memcmp(addr1, bssid, 6) != 0) return false;
        std::memcpy(sta_out, addr2, 6);
        return true;
    }
    if (!to_ds && from_ds) {
        if (std::memcmp(addr2, bssid, 6) != 0) return false;
        std::memcpy(sta_out, addr1, 6);
        return true;
    }
    if (!to_ds && !from_ds) {
        if (std::memcmp(addr3, bssid, 6) != 0) return false;
        std::memcpy(sta_out, addr2, 6);
        return true;
    }
    return false;
}

bool wifi_parse_radiotap(const uint8_t* pkt, size_t len, size_t& header_len, int8_t& rssi_dbm,
                         uint8_t& channel, uint16_t& freq_mhz) {
    header_len = 0;
    rssi_dbm = -128;
    channel = 0;
    freq_mhz = 0;
    if (len < 8) return false;
    if (pkt[0] != 0) return false;
    const uint16_t it_len = static_cast<uint16_t>(pkt[2]) | (static_cast<uint16_t>(pkt[3]) << 8);
    if (it_len < 8 || it_len > len) return false;
    header_len = it_len;

    uint32_t present = static_cast<uint32_t>(pkt[4]) | (static_cast<uint32_t>(pkt[5]) << 8) |
                       (static_cast<uint32_t>(pkt[6]) << 16) | (static_cast<uint32_t>(pkt[7]) << 24);
    size_t off = 8;
    uint32_t cur = present;
    while (cur & (1u << 31)) {
        if (off + 4 > it_len) return false;
        cur = static_cast<uint32_t>(pkt[off]) | (static_cast<uint32_t>(pkt[off + 1]) << 8) |
              (static_cast<uint32_t>(pkt[off + 2]) << 16) | (static_cast<uint32_t>(pkt[off + 3]) << 24);
        off += 4;
    }

    auto align = [&](size_t a) {
        const size_t m = off % a;
        if (m) off += a - m;
    };

    if (present & (1u << 0)) {
        align(8);
        off += 8;
    }
    if (present & (1u << 1)) {
        align(1);
        off += 1;
    }
    if (present & (1u << 2)) {
        align(1);
        off += 1;
    }
    if (present & (1u << 3)) {
        align(2);
        if (off + 4 <= it_len) {
            const uint16_t freq =
                static_cast<uint16_t>(pkt[off]) | (static_cast<uint16_t>(pkt[off + 1]) << 8);
            freq_mhz = freq;
            channel = wifi_freq_to_channel(freq);
        }
        off += 4;
    }
    if (present & (1u << 4)) {
        align(2);
        off += 2;
    }
    if (present & (1u << 5)) {
        align(1);
        if (off < it_len) rssi_dbm = static_cast<int8_t>(pkt[off]);
        off += 1;
    }
    return true;
}

namespace {

std::vector<int> ap_indices_by_rssi(const WifiAnalyzerState& st, uint8_t filter_ch) {
    std::vector<int> order;
    for (int i = 0; i < WifiAnalyzerState::kApMax; ++i) {
        if (!st.aps[i].used) continue;
        if (filter_ch && st.aps[i].channel != filter_ch) continue;
        order.push_back(i);
    }
    std::sort(order.begin(), order.end(),
              [&](int a, int b) { return st.aps[a].rssi > st.aps[b].rssi; });
    return order;
}

} // namespace

std::vector<std::string> wifi_ap_row_labels(const WifiAnalyzerState& st, uint8_t filter_ch) {
    std::vector<std::string> rows;
    for (int i : ap_indices_by_rssi(st, filter_ch)) {
        const auto& ap = st.aps[i];
        const char* ssid = ap.ssid_len == 0 ? "<hidden>" : ap.ssid;
        const char* band = ap.channel >= 32 ? "5" : "2.4";
        char line[96];
        std::snprintf(line, sizeof(line), "%s ch%u %s %ddBm", band, static_cast<unsigned>(ap.channel),
                      ssid, static_cast<int>(ap.rssi));
        rows.emplace_back(line);
    }
    return rows;
}

int wifi_ap_index_at_row(const WifiAnalyzerState& st, uint8_t filter_ch, int row) {
    const auto order = ap_indices_by_rssi(st, filter_ch);
    if (row < 0 || row >= static_cast<int>(order.size())) return -1;
    return order[static_cast<size_t>(row)];
}

std::vector<std::pair<std::string, std::string>> wifi_ap_detail_fields(const WifiApEntry& ap) {
    std::vector<std::pair<std::string, std::string>> f;
    f.push_back({"SSID", ap.ssid_len == 0 ? "<hidden>" : ap.ssid});
    if (ap.hidden && ap.revealed[0]) f.push_back({N_("Revealed"), ap.revealed});
    f.push_back({"BSSID", wifi_ap_mac_str(ap.bssid)});
    f.push_back({N_("Channel"), std::to_string(ap.channel)});
    f.push_back({"RSSI", std::to_string(ap.rssi) + " dBm"});
    f.push_back({N_("Auth"), wifi_ap_auth_label(ap)});
    const char* pmf = wifi_pmf_label(ap.pmf);
    f.push_back({"PMF", pmf[0] ? pmf : "—"});
    f.push_back({N_("Beacon int"), std::to_string(ap.beacon_interval) + " TU"});
    f.push_back({N_("Hidden"), (ap.hidden || ap.ssid_len == 0) ? N_("yes") : N_("no")});
    return f;
}

bool wifi_analyzer_export_csv(const WifiAnalyzerState& st, std::string& path_out, std::string& error) {
    error.clear();
    const std::time_t t = std::time(nullptr);
    std::tm tmv{};
    gmtime_r(&t, &tmv);
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%dT%H%M%SZ", &tmv);
    path_out =
        (std::filesystem::path(tools::data_dir("wifi-analyzer")) / (std::string("wifi.analyzer-") + stamp + ".csv"))
            .string();
    std::ofstream out(path_out);
    if (!out) {
        error = "cannot write CSV";
        return false;
    }
    out << "section,ch,freq,band,load,peak,rssi,dfs\n";
    for (int i = 0; i < st.bin_count; ++i) {
        const auto& b = st.bins[i];
        out << "channel," << static_cast<int>(b.channel) << ',' << b.freq_mhz << ','
            << static_cast<int>(b.band) << ',' << static_cast<int>(b.load) << ','
            << static_cast<int>(b.peak) << ',' << static_cast<int>(b.rssi) << ','
            << (b.dfs ? "true" : "false") << '\n';
    }
    out << "\nsection,ssid,bssid,ch,rssi,auth,hidden,pmf\n";
    std::vector<int> order;
    for (int i = 0; i < WifiAnalyzerState::kApMax; ++i) {
        if (st.aps[i].used) order.push_back(i);
    }
    std::sort(order.begin(), order.end(), [&](int a, int b) { return st.aps[a].rssi > st.aps[b].rssi; });
    for (int i : order) {
        const auto& ap = st.aps[i];
        out << "ap,\"" << (ap.ssid_len ? ap.ssid : "") << "\"," << wifi_ap_mac_str(ap.bssid) << ','
            << static_cast<int>(ap.channel) << ',' << static_cast<int>(ap.rssi) << ','
            << wifi_ap_auth_label(ap) << ',' << ((ap.hidden || ap.ssid_len == 0) ? "true" : "false") << ','
            << wifi_pmf_label(ap.pmf) << '\n';
    }
    return true;
}

WifiMonitorSession::~WifiMonitorSession() { stop(); }

bool WifiMonitorSession::start(const std::string& ifname, std::string& error, Mode mode) {
    error.clear();
    stop();
    capture_ = ifname;
    if (!iface_name_ok(ifname)) {
        error = "invalid interface name";
        return false;
    }
    const std::string helper = find_wifimon_helper();
    if (helper.empty()) {
        error = "kvxputerzero-wifimon missing (reinstall kvxputerzero package)";
        return false;
    }

    int in_pipe[2]{-1, -1};
    int out_pipe[2]{-1, -1};
    int err_pipe[2]{-1, -1};
    if (::pipe(in_pipe) != 0 || ::pipe(out_pipe) != 0 || ::pipe(err_pipe) != 0) {
        error = "pipe failed";
        return false;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        error = "fork failed";
        ::close(in_pipe[0]);
        ::close(in_pipe[1]);
        ::close(out_pipe[0]);
        ::close(out_pipe[1]);
        ::close(err_pipe[0]);
        ::close(err_pipe[1]);
        return false;
    }
    if (pid == 0) {
        ::dup2(in_pipe[0], STDIN_FILENO);
        ::dup2(out_pipe[1], STDOUT_FILENO);
        ::dup2(err_pipe[1], STDERR_FILENO);
        ::close(in_pipe[0]);
        ::close(in_pipe[1]);
        ::close(out_pipe[0]);
        ::close(out_pipe[1]);
        ::close(err_pipe[0]);
        ::close(err_pipe[1]);
        if (mode == Mode::Hold) {
            ::execl(helper.c_str(), "kvxputerzero-wifimon", ifname.c_str(), "--hold",
                    static_cast<char*>(nullptr));
        } else {
            ::execl(helper.c_str(), "kvxputerzero-wifimon", ifname.c_str(),
                    static_cast<char*>(nullptr));
        }
        _exit(127);
    }

    ::close(in_pipe[0]);
    ::close(out_pipe[1]);
    ::close(err_pipe[1]);
    child_ = pid;
    stdin_fd_ = in_pipe[1];
    stdout_fd_ = out_pipe[0];
    stderr_fd_ = err_pipe[0];
    fcntl(stdout_fd_, F_SETFL, fcntl(stdout_fd_, F_GETFL, 0) | O_NONBLOCK);
    fcntl(stderr_fd_, F_SETFL, fcntl(stderr_fd_, F_GETFL, 0) | O_NONBLOCK);
    running_ = true;
    pending_.clear();
    stderr_pending_.clear();

    std::string banner;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        char buf[256];
        const ssize_t n = ::read(stdout_fd_, buf, sizeof(buf));
        if (n > 0) {
            banner.append(buf, buf + n);
            if (banner.find('\n') != std::string::npos) break;
        } else if (n == 0) {
            break;
        } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
            break;
        }
        ::usleep(20000);
    }
    const auto nl = banner.find('\n');
    std::string first = (nl == std::string::npos) ? banner : banner.substr(0, nl);
    if (nl != std::string::npos && nl + 1 < banner.size()) {
        pending_.assign(banner.begin() + static_cast<std::ptrdiff_t>(nl + 1), banner.end());
    }
    while (!first.empty() && (first.back() == '\r' || first.back() == ' ')) first.pop_back();
    // Banner is "OK" or "OK <capture_iface>".
    if (first.rfind("OK", 0) != 0 || (first.size() > 2 && first[2] != ' ')) {
        error = first.empty()
                    ? ("helper failed (reinstall package if privileges missing): " + helper)
                    : first;
        stop();
        return false;
    }
    if (first.size() > 3) {
        capture_ = first.substr(3);
        while (!capture_.empty() && (capture_.front() == ' ')) capture_.erase(capture_.begin());
    }
    if (capture_.empty()) capture_ = ifname;
    return true;
}

bool WifiMonitorSession::read_exact(uint8_t* dst, size_t len, int timeout_ms, std::string& error) {
    size_t got = 0;
    while (got < len && !pending_.empty()) {
        dst[got++] = pending_.front();
        pending_.erase(pending_.begin());
    }
    while (got < len) {
        pollfd pfd{};
        pfd.fd = stdout_fd_;
        pfd.events = POLLIN;
        const int pr = ::poll(&pfd, 1, timeout_ms);
        if (pr == 0) {
            error = "timeout";
            return false;
        }
        if (pr < 0) {
            error = "poll failed";
            return false;
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            error = "helper closed";
            return false;
        }
        const ssize_t n = ::read(stdout_fd_, dst + got, len - got);
        if (n > 0) {
            got += static_cast<size_t>(n);
            continue;
        }
        if (n == 0) {
            error = "helper EOF";
            return false;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
        error = "read failed";
        return false;
    }
    return true;
}

// 1 = T (ok), 0 = E (fail), -1 = timeout / no reply.
int WifiMonitorSession::wait_tune_ack(uint16_t mhz, int timeout_ms) {
    if (stderr_fd_ < 0) return -1;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        size_t pos;
        while ((pos = stderr_pending_.find('\n')) != std::string::npos) {
            std::string line = stderr_pending_.substr(0, pos);
            stderr_pending_.erase(0, pos + 1);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (line.size() < 3) continue;
            char kind = 0;
            int got = 0;
            if (std::sscanf(line.c_str(), "%c %d", &kind, &got) != 2) continue;
            if (got != static_cast<int>(mhz)) continue;
            if (kind == 'T' || kind == 't') return 1;
            if (kind == 'E' || kind == 'e') return 0;
        }
        pollfd pfd{};
        pfd.fd = stderr_fd_;
        pfd.events = POLLIN;
        const int left = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline -
                                                                  std::chrono::steady_clock::now())
                .count());
        if (left <= 0) break;
        const int pr = ::poll(&pfd, 1, std::min(left, 50));
        if (pr <= 0) continue;
        char buf[128];
        const ssize_t n = ::read(stderr_fd_, buf, sizeof(buf));
        if (n > 0) stderr_pending_.append(buf, buf + n);
        else if (n == 0) break;
    }
    return -1;
}

void WifiMonitorSession::restore_child() {
    if (stdin_fd_ >= 0) {
        const char q[] = "Q\n";
        (void)::write(stdin_fd_, q, sizeof(q) - 1);
        ::close(stdin_fd_);
        stdin_fd_ = -1;
    }
    if (stdout_fd_ >= 0) {
        ::close(stdout_fd_);
        stdout_fd_ = -1;
    }
    if (stderr_fd_ >= 0) {
        ::close(stderr_fd_);
        stderr_fd_ = -1;
    }
    if (child_ > 0) {
        int status = 0;
        for (int i = 0; i < 50; ++i) {
            const pid_t r = ::waitpid(child_, &status, WNOHANG);
            if (r == child_) break;
            if (i == 40) ::kill(child_, SIGTERM);
            if (i == 45) ::kill(child_, SIGKILL);
            ::usleep(20000);
        }
        child_ = -1;
    }
    running_ = false;
    capture_.clear();
    stderr_pending_.clear();
}

void WifiMonitorSession::stop() {
    if (!running_ && child_ < 0 && stdin_fd_ < 0 && stdout_fd_ < 0 && stderr_fd_ < 0) return;
    restore_child();
}

bool WifiMonitorSession::set_freq(uint16_t mhz) {
    if (!running_ || stdin_fd_ < 0) return false;
    if (mhz < 2412 || mhz > 5885) return false;
    char cmd[32];
    const int n = std::snprintf(cmd, sizeof(cmd), "F %u\n", static_cast<unsigned>(mhz));
    if (::write(stdin_fd_, cmd, static_cast<size_t>(n)) != n) return false;
    // Only an explicit E is a hard failure. Timeout still dwells — USB sticks are slow
    // and a missing ack must not blank every channel bar.
    const int ack = wait_tune_ack(mhz, 2000);
    return ack != 0;
}

void WifiMonitorSession::flush_frames(int timeout_ms) {
    if (!running_ || stdout_fd_ < 0) return;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        std::vector<uint8_t> dump;
        std::string err;
        if (!read_frame(dump, 20, err)) break;
    }
}

bool WifiMonitorSession::read_frame(std::vector<uint8_t>& out, int timeout_ms, std::string& error) {
    out.clear();
    error.clear();
    if (!running_ || stdout_fd_ < 0) {
        error = "not running";
        return false;
    }
    if (pending_.empty()) {
        pollfd pfd{};
        pfd.fd = stdout_fd_;
        pfd.events = POLLIN;
        const int pr = ::poll(&pfd, 1, timeout_ms);
        if (pr == 0) return false;
        if (pr < 0) {
            error = "poll failed";
            return false;
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            error = "helper closed";
            return false;
        }
    }

    uint8_t hdr[4];
    if (!read_exact(hdr, 4, timeout_ms, error)) {
        if (error == "timeout") {
            error.clear();
            return false;
        }
        return false;
    }
    const uint32_t flen = static_cast<uint32_t>(hdr[0]) | (static_cast<uint32_t>(hdr[1]) << 8) |
                          (static_cast<uint32_t>(hdr[2]) << 16) | (static_cast<uint32_t>(hdr[3]) << 24);
    if (flen == 0 || flen > 65536) {
        error = "bad frame length";
        return false;
    }
    out.resize(flen);
    if (!read_exact(out.data(), flen, timeout_ms, error)) return false;
    return true;
}

bool run_deauth_ids(const std::string& ifname, std::atomic<bool>& cancel,
                    const std::function<void(const std::string&)>& on_line, std::string& error) {
    error.clear();
    if (!iface_name_ok(ifname)) {
        error = "invalid interface name";
        return false;
    }
    if (monitor_iface_is_onboard(ifname)) {
        error = "Deauth IDS needs a USB monitor adapter (WiFi → Monitor adapter)";
        return false;
    }
    const std::string helper = find_wifimon_helper();
    if (helper.empty()) {
        error = "kvxputerzero-wifimon missing (reinstall kvxputerzero package)";
        return false;
    }

    int out_pipe[2]{-1, -1};
    int in_pipe[2]{-1, -1};
    if (::pipe(out_pipe) != 0 || ::pipe(in_pipe) != 0) {
        error = "pipe failed";
        return false;
    }
    const pid_t pid = ::fork();
    if (pid < 0) {
        error = "fork failed";
        ::close(out_pipe[0]);
        ::close(out_pipe[1]);
        ::close(in_pipe[0]);
        ::close(in_pipe[1]);
        return false;
    }
    if (pid == 0) {
        ::dup2(in_pipe[0], STDIN_FILENO);
        ::dup2(out_pipe[1], STDOUT_FILENO);
        ::close(in_pipe[0]);
        ::close(in_pipe[1]);
        ::close(out_pipe[0]);
        ::close(out_pipe[1]);
        ::execl(helper.c_str(), "kvxputerzero-wifimon", ifname.c_str(), "--ids",
                static_cast<char*>(nullptr));
        _exit(127);
    }
    ::close(in_pipe[0]);
    ::close(out_pipe[1]);
    const int stdin_fd = in_pipe[1];
    const int stdout_fd = out_pipe[0];
    ::fcntl(stdout_fd, F_SETFL, ::fcntl(stdout_fd, F_GETFL, 0) | O_NONBLOCK);

    std::string buf;
    bool ok_seen = false;
    std::string last_stats;
    auto finish = [&](bool ok) {
        const char q = 'Q';
        (void)::write(stdin_fd, &q, 1);
        ::close(stdin_fd);
        ::close(stdout_fd);
        ::kill(pid, SIGTERM);
        int status = 0;
        ::waitpid(pid, &status, 0);
        return ok;
    };

    while (!cancel.load()) {
        pollfd pfd{};
        pfd.fd = stdout_fd;
        pfd.events = POLLIN;
        const int pr = ::poll(&pfd, 1, 200);
        if (pr < 0) {
            if (errno == EINTR) continue;
            error = "poll failed";
            return finish(false);
        }
        if (pr == 0) continue;
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) break;

        char chunk[512];
        const ssize_t n = ::read(stdout_fd, chunk, sizeof(chunk));
        if (n == 0) break;
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
            error = "read failed";
            return finish(false);
        }
        buf.append(chunk, chunk + n);
        size_t pos;
        while ((pos = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, pos);
            buf.erase(0, pos + 1);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!ok_seen) {
                if (line.rfind("OK", 0) != 0 || (line.size() > 2 && line[2] != ' ')) {
                    error = line.empty() ? "helper failed" : line;
                    return finish(false);
                }
                ok_seen = true;
                if (on_line) on_line("listening for deauth/disassoc…");
                continue;
            }
            if (line.rfind("STATS ", 0) == 0) {
                // One STATS line per second per hop: only show it when the counts change.
                const std::string counts = line.substr(0, line.find(" ch="));
                if (counts == last_stats) continue;
                last_stats = counts;
            }
            if (on_line && !line.empty()) on_line(line);
        }
    }
    return finish(ok_seen);
}

std::vector<WifiPhyChannel> wifi_phy_channels(const std::string& ifname) {
    std::string dev = ifname;
    if (dev.empty()) {
        std::string err;
        const auto ifaces = wifi_scan_ifaces(err);
        if (ifaces.empty()) return {};
        dev = ifaces.front();
    }
    const std::string phy = iface_phy_name(dev);
    if (phy.empty()) return {};
    std::string text;
    run_shell("iw phy " + shell_quote(phy) + " info 2>/dev/null", text);
    std::vector<WifiPhyChannel> out;
    for (const auto& f : parse_phy_freqs(text)) {
        if (f.disabled) continue;
        WifiPhyChannel ch;
        ch.mhz = f.mhz;
        ch.channel = wifi_freq_to_channel(f.mhz);
        if (f.mhz >= 2412 && f.mhz <= 2484) ch.band = 2;
        else if (f.mhz >= 5160 && f.mhz <= 5885) ch.band = 5;
        else continue; // 6 GHz and others are not charted
        if (ch.channel == 0) continue;
        ch.dfs = f.radar;
        out.push_back(ch);
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.mhz < b.mhz; });
    out.erase(std::unique(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.mhz == b.mhz; }),
              out.end());
    return out;
}

} // namespace platform
