#include "wifi_scan.h"

#include "i18n.h"

#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <unordered_map>

namespace platform {
namespace {

std::string run_capture(const char* cmd) {
    FILE* fp = popen(cmd, "r");
    if (!fp) return {};
    std::string out;
    char buf[512];
    while (fgets(buf, sizeof(buf), fp)) out += buf;
    pclose(fp);
    return out;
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

int freq_to_channel(int mhz) {
    if (mhz == 2484) return 14;
    if (mhz >= 2412 && mhz <= 2472) return (mhz - 2407) / 5;
    if (mhz >= 5160 && mhz <= 5885) return (mhz - 5000) / 5;
    if (mhz >= 5955 && mhz <= 7115) return (mhz - 5950) / 5;
    return -1;
}

int channel_from_fields(const std::string& chan, const std::string& freq) {
    try {
        const int ch = std::stoi(chan);
        if (ch >= 1 && ch <= 233) return ch;
    } catch (...) {
    }
    try {
        return freq_to_channel(std::stoi(freq));
    } catch (...) {
        return -1;
    }
}

bool nmcli_ok(const std::string& cmd, std::string& error) {
    FILE* fp = popen(cmd.c_str(), "r");
    if (!fp) {
        error = "nmcli unavailable";
        return false;
    }
    std::string out;
    char buf[256];
    while (fgets(buf, sizeof(buf), fp)) out += buf;
    const int rc = pclose(fp);
    if (rc != 0) {
        error = out.empty() ? "nmcli failed" : out;
        return false;
    }
    return true;
}

bool iface_name_ok(const std::string& name) {
    if (name.empty() || name.size() > 15) return false;
    for (unsigned char c : name) {
        if (!(std::isalnum(c) || c == '.' || c == '_' || c == '-')) return false;
    }
    return true;
}

} // namespace

bool nmcli_error(const std::string& text) {
    for (size_t i = 0; i < text.size();) {
        const size_t end = text.find('\n', i);
        const std::string line = text.substr(i, end == std::string::npos ? std::string::npos : end - i);
        i = end == std::string::npos ? text.size() : end + 1;
        if (line.empty()) continue;
        return line.rfind("Error", 0) == 0;
    }
    return false;
}

std::vector<std::string> wifi_scan_ifaces(std::string& error) {
    error.clear();
    const std::string text = run_capture("nmcli -t -f DEVICE,TYPE device 2>/dev/null");
    if (text.empty()) {
        error = "nmcli unavailable";
        return {};
    }
    std::vector<std::string> out;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string dev = line.substr(0, colon);
        const std::string type = line.substr(colon + 1);
        if (type != "wifi" || !iface_name_ok(dev)) continue;
        out.push_back(dev);
    }
    return out;
}

namespace {

std::string ltrim_copy(const std::string& s) {
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r')) ++i;
    return s.substr(i);
}

std::string norm_mac(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (unsigned char c : s) {
        if (c == ' ' || c == '\t') continue;
        o.push_back(static_cast<char>(std::tolower(c)));
    }
    return o;
}

bool mac_at(const std::string& s, size_t i) {
    if (i + 17 > s.size()) return false;
    for (int b = 0; b < 6; ++b) {
        const size_t p = i + static_cast<size_t>(b) * 3;
        if (!std::isxdigit(static_cast<unsigned char>(s[p])) ||
            !std::isxdigit(static_cast<unsigned char>(s[p + 1])))
            return false;
        if (b < 5 && s[p + 2] != ':') return false;
    }
    return true;
}

} // namespace

const char* wifi_pmf_label(WifiPmf pmf) {
    switch (pmf) {
    case WifiPmf::None: return N_("none");
    case WifiPmf::Optional: return N_("optional");
    case WifiPmf::Required: return N_("required");
    default: return "";
    }
}

WifiPmf wifi_pmf_from_caps(uint16_t caps) {
    if ((caps & 0x0040) != 0) return WifiPmf::Required; // MFPR
    if ((caps & 0x0080) != 0) return WifiPmf::Optional; // MFPC
    return WifiPmf::None;
}

WifiPmf wifi_pmf_from_rsn(const uint8_t* body, size_t len) {
    // Capabilities follow the AKM list. A PMKID list and the group management
    // cipher (present when PMF is on) come after, so they are not the tail bytes.
    if (!body || len < 8) return WifiPmf::Unknown;
    auto u16 = [&](size_t off) -> uint16_t {
        return static_cast<uint16_t>(body[off] | (static_cast<uint16_t>(body[off + 1]) << 8));
    };
    size_t off = 2; // version
    if (off + 4 > len) return WifiPmf::Unknown;
    off += 4; // group cipher
    if (off + 2 > len) return WifiPmf::Unknown;
    const unsigned pairwise = u16(off);
    off += 2;
    if (pairwise > 20 || off + pairwise * 4u > len) return WifiPmf::Unknown;
    off += pairwise * 4u;
    if (off + 2 > len) return WifiPmf::Unknown;
    const unsigned akm = u16(off);
    off += 2;
    if (akm > 20 || off + akm * 4u > len) return WifiPmf::Unknown;
    off += akm * 4u;
    if (off + 2 > len) return WifiPmf::None; // capabilities omitted → both bits unset
    return wifi_pmf_from_caps(u16(off));
}

int parse_last_seen_ms(const std::string& trimmed) {
    const auto p = trimmed.find("last seen:");
    if (p == std::string::npos) return -1;
    const char* s = trimmed.c_str() + p + 10;
    while (*s == ' ' || *s == '\t') ++s;
    char* end = nullptr;
    const double v = std::strtod(s, &end);
    if (!end || end == s) return -1;
    while (*end == ' ') ++end;
    if (std::strncmp(end, "ms ago", 6) == 0) return static_cast<int>(v);
    if (std::strncmp(end, "s ago", 5) == 0) return static_cast<int>(v * 1000.0);
    return -1; // boottime stamps are not an age
}

void append_tok(std::string& dst, const std::string& tok) {
    if (tok.empty()) return;
    if (!dst.empty()) dst.push_back(' ');
    dst += tok;
}

void wifi_pmf_apply_iw_dump(std::vector<WifiAp>& aps, const std::string& dump) {
    struct Bss {
        WifiPmf pmf{WifiPmf::Unknown};
        bool saw_rsn{false};
        bool saw_caps{false};
        bool have_rssi{false};
        int rssi{-127};
        int last_seen_ms{-1};
        std::string auth_detail;
        std::string wps;
        std::string bss_load;
        std::string tsf;
        int beacon_interval{-1};
        std::string width;
        std::string generation;
        std::string country;
        std::string rates;
        std::string roam;
        std::string stanza;
        bool in_rsn{false};
        bool in_wpa{false};
        bool in_wps{false};
        bool in_load{false};
    };
    std::unordered_map<std::string, Bss> found;
    std::string cur;

    auto close_bss = [&]() {
        if (cur.empty()) return;
        Bss& b = found[cur];
        if (!b.saw_caps) b.pmf = b.saw_rsn ? WifiPmf::Unknown : WifiPmf::None;
    };

    std::istringstream iss(dump);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string trimmed = ltrim_copy(line);
        if (trimmed.rfind("BSS ", 0) == 0 && mac_at(trimmed, 4)) {
            close_bss();
            cur = norm_mac(trimmed.substr(4, 17));
            found[cur] = Bss{};
            found[cur].stanza = line;
            found[cur].stanza.push_back('\n');
            continue;
        }
        if (cur.empty()) continue;
        Bss& b = found[cur];
        b.stanza += line;
        b.stanza.push_back('\n');

        const int age = parse_last_seen_ms(trimmed);
        if (age >= 0) b.last_seen_ms = age;

        if (trimmed.rfind("signal:", 0) == 0) {
            char* end = nullptr;
            const double dbm = std::strtod(trimmed.c_str() + 7, &end);
            if (end && end != trimmed.c_str() + 7) {
                b.rssi = static_cast<int>(dbm);
                b.have_rssi = true;
            }
        }
        if (trimmed.rfind("TSF:", 0) == 0) b.tsf = trimmed.substr(4);
        if (trimmed.rfind("beacon interval:", 0) == 0) {
            try {
                b.beacon_interval = std::stoi(ltrim_copy(trimmed.substr(16)));
            } catch (...) {
            }
        }
        if (trimmed.rfind("Supported rates:", 0) == 0) b.rates = ltrim_copy(trimmed.substr(16));
        if (trimmed.rfind("Country:", 0) == 0) {
            b.country = ltrim_copy(trimmed.substr(8));
            const auto tab = b.country.find('\t');
            if (tab != std::string::npos) b.country.resize(tab);
        }
        if (trimmed.find("HT capabilities") != std::string::npos) append_tok(b.generation, "n");
        if (trimmed.find("VHT capabilities") != std::string::npos) append_tok(b.generation, "ac");
        if (trimmed.find("HE capabilities") != std::string::npos) append_tok(b.generation, "ax");
        if (trimmed.find("STA channel width:") != std::string::npos ||
            trimmed.find("* channel width:") != std::string::npos) {
            b.width = trimmed;
        }
        if (trimmed.find("RM enabled capabilities") != std::string::npos) append_tok(b.roam, "k");
        if (trimmed.find("Mobility Domain") != std::string::npos) append_tok(b.roam, "r");
        if (trimmed.find("BSS Transition") != std::string::npos) append_tok(b.roam, "v");

        if (trimmed.rfind("WPS:", 0) == 0) {
            b.in_wps = true;
            b.in_rsn = false;
            b.in_wpa = false;
            b.in_load = false;
        } else if (trimmed.rfind("BSS Load:", 0) == 0) {
            b.in_load = true;
            b.in_wps = false;
            b.in_rsn = false;
            b.in_wpa = false;
        } else if (trimmed.rfind("RSN:", 0) == 0) {
            b.in_rsn = true;
            b.saw_rsn = true;
            b.in_wpa = false;
            b.in_wps = false;
            b.in_load = false;
        } else if (trimmed.rfind("WPA:", 0) == 0) {
            b.in_wpa = true;
            b.in_rsn = false;
            b.in_wps = false;
            b.in_load = false;
        } else if (!trimmed.empty() && trimmed[0] != '*' && trimmed.rfind("RSN:", 0) != 0 &&
                   trimmed.rfind("WPA:", 0) != 0) {
            if (b.in_rsn || b.in_wpa || b.in_wps || b.in_load) {
                if (trimmed.find(':') != std::string::npos && trimmed[0] != '*') {
                    b.in_rsn = b.in_wpa = b.in_wps = b.in_load = false;
                }
            }
        }

        auto after_star = [&]() -> std::string {
            auto p = trimmed.find('*');
            if (p == std::string::npos) return {};
            return ltrim_copy(trimmed.substr(p + 1));
        };
        if ((b.in_rsn || b.in_wpa) && trimmed.find('*') != std::string::npos) {
            const std::string body = after_star();
            if (body.rfind("Group cipher:", 0) == 0 || body.rfind("Pairwise ciphers:", 0) == 0 ||
                body.rfind("Authentication suites:", 0) == 0) {
                append_tok(b.auth_detail, body);
            }
            const auto cap = trimmed.find("Capabilities:");
            const auto hex = trimmed.find("(0x");
            if (b.in_rsn && cap != std::string::npos && hex != std::string::npos && hex > cap) {
                char* end = nullptr;
                const unsigned long v = std::strtoul(trimmed.c_str() + hex + 3, &end, 16);
                if (end && *end == ')') {
                    b.pmf = wifi_pmf_from_caps(static_cast<uint16_t>(v & 0xffff));
                    b.saw_caps = true;
                }
            }
        }
        if (b.in_wps && trimmed.find('*') != std::string::npos) append_tok(b.wps, after_star());
        if (b.in_load && trimmed.find('*') != std::string::npos) append_tok(b.bss_load, after_star());
    }
    close_bss();

    for (auto& ap : aps) {
        const auto it = found.find(norm_mac(ap.bssid));
        if (it == found.end()) continue;
        const Bss& b = it->second;
        ap.pmf = b.pmf;
        if (b.have_rssi) ap.rssi = b.rssi;
        ap.last_seen_ms = b.last_seen_ms;
        ap.auth_detail = b.auth_detail;
        ap.wps = b.wps;
        ap.bss_load = b.bss_load;
        ap.tsf = b.tsf;
        ap.beacon_interval = b.beacon_interval;
        ap.width = b.width;
        ap.generation = b.generation;
        ap.country = b.country;
        ap.rates = b.rates;
        ap.roam = b.roam;
        ap.iw_stanza = b.stanza;
    }
}

void wifi_pmf_annotate(std::vector<WifiAp>& aps, const std::string& ifname) {
    if (aps.empty()) return;
    std::vector<std::string> ifs;
    if (!ifname.empty()) {
        if (!iface_name_ok(ifname)) return;
        ifs.push_back(ifname);
    } else {
        std::string err;
        ifs = wifi_scan_ifaces(err);
    }
    std::string dump;
    for (const auto& iface : ifs) {
        dump += run_capture(("iw dev " + shell_quote(iface) + " scan dump 2>/dev/null").c_str());
        dump.push_back('\n');
    }
    if (!dump.empty()) wifi_pmf_apply_iw_dump(aps, dump);
}

std::vector<WifiAp> wifi_scan(std::string& error, bool* cancel, const std::string& ifname) {
    error.clear();
    if (cancel && *cancel) {
        error = "cancelled";
        return {};
    }
    if (!ifname.empty() && !iface_name_ok(ifname)) {
        error = "invalid interface";
        return {};
    }
    // `list` alone returns NetworkManager's cache. While associated that cache is
    // often only the channel of the network we are joined to. --rescan yes asks
    // the radio to visit the other channels. Don't do it on every poll.
    using clock = std::chrono::steady_clock;
    static clock::time_point last_rescan{};
    const auto now = clock::now();
    const bool force = last_rescan.time_since_epoch().count() == 0 || now - last_rescan >= std::chrono::seconds(8);
    // CHAN and FREQ come before BSSID so a colon inside the MAC cannot shift the channel.
    const std::string fields =
        std::string("nmcli -w 10 -e yes -t -f CHAN,FREQ,SIGNAL,SSID,BSSID,SECURITY device wifi list") +
        (ifname.empty() ? "" : " ifname " + ifname) + " --rescan ";
    std::string text;
    if (force) {
        last_rescan = now;
        text = run_capture((std::string(fields) + "yes 2>&1").c_str());
        if (nmcli_error(text)) text.clear();
    }
    if (text.empty()) {
        text = run_capture((std::string(fields) + "no 2>&1").c_str());
    }
    if (text.empty() || nmcli_error(text)) {
        error = text.empty() ? "Wi-Fi scan unavailable (nmcli)" : text;
        while (!error.empty() && (error.back() == '\n' || error.back() == '\r')) error.pop_back();
        return {};
    }
    std::vector<WifiAp> out;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        if (cancel && *cancel) break;
        if (line.empty()) continue;
        if (line[0] != ':' && (line[0] < '0' || line[0] > '9')) continue;
        WifiAp ap;
        std::vector<std::string> parts;
        std::string cur;
        for (size_t i = 0; i < line.size(); ++i) {
            if (line[i] == '\\' && i + 1 < line.size() && line[i + 1] == ':') {
                cur.push_back(':');
                ++i;
            } else if (line[i] == ':') {
                parts.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(line[i]);
            }
        }
        parts.push_back(cur);
        if (parts.size() < 5) continue;
        ap.channel = channel_from_fields(parts[0], parts[1]);
        try {
            ap.frequency_mhz = std::stoi(parts[1]);
        } catch (...) {
            ap.frequency_mhz = -1;
        }
        try {
            // nmcli SIGNAL is 0-100; approximate RSSI
            const int pct = std::stoi(parts[2]);
            ap.rssi = -100 + pct / 2;
        } catch (...) {
            ap.rssi = -127;
        }
        ap.ssid = parts[3];
        ap.bssid = parts[4];
        std::string raw;
        for (size_t i = 5; i < parts.size(); ++i) {
            if (!raw.empty()) raw.push_back(':');
            raw += parts[i];
        }
        ap.security_raw = raw;
        ap.open = raw.empty() || raw == "--" || raw == " ";
        ap.security = ap.open ? "open" : "other";
        out.push_back(std::move(ap));
    }
    if (!out.empty()) wifi_pmf_annotate(out, ifname);
    return out;
}

bool wifi_connect_open(const std::string& ssid, std::string& error) {
    error.clear();
    if (ssid.empty()) {
        error = "empty SSID";
        return false;
    }
    const std::string cmd = "nmcli device wifi connect " + shell_quote(ssid) + " 2>&1";
    return nmcli_ok(cmd, error);
}

bool wifi_connect_psk(const std::string& ssid, const std::string& psk, std::string& error) {
    error.clear();
    if (ssid.empty()) {
        error = "empty SSID";
        return false;
    }
    if (psk.empty()) {
        error = "empty password";
        return false;
    }
    // Password stays on the nmcli argv; do not write it to a world-readable file.
    const std::string cmd = "nmcli device wifi connect " + shell_quote(ssid) + " password " +
                            shell_quote(psk) + " 2>&1";
    return nmcli_ok(cmd, error);
}

WifiSavedProfilesResult wifi_saved_profiles() {
    WifiSavedProfilesResult out;
    // Missing binary exits immediately (shell command-not-found). Empty stdout
    // here means nmcli is unavailable; an empty profile list still yields
    // version text from -v.
    const std::string ver = run_capture("nmcli -v 2>/dev/null");
    if (ver.empty()) return out;
    out.nmcli_ok = true;

    const std::string list =
        run_capture("nmcli -t -f NAME,TYPE connection show 2>/dev/null");
    std::istringstream iss(list);
    std::string line;
    auto trim_nl = [](std::string& s) {
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    };
    while (std::getline(iss, line)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string name = line.substr(0, colon);
        const std::string type = line.substr(colon + 1);
        if (name.empty()) continue;
        if (type.find("wireless") == std::string::npos && type.find("wifi") == std::string::npos) {
            continue;
        }
        std::string mode = run_capture(
            ("nmcli -g 802-11-wireless.mode connection show " + shell_quote(name) + " 2>/dev/null")
                .c_str());
        trim_nl(mode);
        if (mode == "ap") continue; // SoftAP / Hotspot profiles

        WifiSavedProfile p;
        p.name = name;
        p.ssid = run_capture(
            ("nmcli -g 802-11-wireless.ssid connection show " + shell_quote(name) + " 2>/dev/null")
                .c_str());
        trim_nl(p.ssid);
        if (p.ssid.empty()) continue;
        p.bssid = run_capture(
            ("nmcli -g 802-11-wireless.bssid connection show " + shell_quote(name) + " 2>/dev/null")
                .c_str());
        trim_nl(p.bssid);
        if (p.bssid == "--") p.bssid.clear();
        out.profiles.push_back(std::move(p));
    }
    return out;
}

std::string wifi_saved_connection_name(const std::string& ssid) {
    if (ssid.empty()) return {};
    for (const auto& p : wifi_saved_profiles().profiles) {
        if (p.ssid == ssid) return p.name;
    }
    return {};
}

bool wifi_connect_known(const std::string& ssid, std::string& error) {
    error.clear();
    if (ssid.empty()) {
        error = "empty SSID";
        return false;
    }
    const std::string name = wifi_saved_connection_name(ssid);
    if (!name.empty()) {
        if (nmcli_ok("nmcli -w 25 connection up " + shell_quote(name) + " 2>&1", error)) {
            return true;
        }
        // Fall through: profile may be stale; try a fresh wifi connect without a password.
        error.clear();
    }
    return wifi_connect_open(ssid, error);
}

bool wifi_disconnect(std::string& error) {
    error.clear();
    // Prefer the active Wi-Fi device; fall back to "wifi" device type.
    const std::string text = run_capture("nmcli -t -f DEVICE,TYPE,STATE device status 2>/dev/null");
    std::string wifi_dev;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        // DEVICE:TYPE:STATE
        std::string device, type, state;
        std::string cur;
        int field = 0;
        for (size_t i = 0; i < line.size(); ++i) {
            if (line[i] == ':') {
                if (field == 0) device = cur;
                else if (field == 1) type = cur;
                else if (field == 2) state = cur;
                cur.clear();
                ++field;
            } else {
                cur.push_back(line[i]);
            }
        }
        if (field == 2) state = cur;
        if (type == "wifi") {
            wifi_dev = device;
            if (state.find("connected") != std::string::npos) break;
        }
    }
    if (wifi_dev.empty()) {
        error = "no Wi-Fi device";
        return false;
    }
    return nmcli_ok("nmcli device disconnect " + shell_quote(wifi_dev) + " 2>&1", error);
}

bool wifi_radio_off(std::string& error) {
    error.clear();
    return nmcli_ok("nmcli radio wifi off 2>&1", error);
}

bool wifi_radio_on(std::string& error) {
    error.clear();
    return nmcli_ok("nmcli radio wifi on 2>&1", error);
}

bool wifi_radio_is_on() {
    std::string radio = run_capture("nmcli -t radio wifi 2>/dev/null");
    while (!radio.empty() && (radio.back() == '\n' || radio.back() == '\r')) radio.pop_back();
    return radio == "enabled" || radio == "on";
}

bool wifi_start_hotspot(const std::string& ssid, const std::string& psk, std::string& error) {
    error.clear();
    if (ssid.empty()) {
        error = "empty SSID";
        return false;
    }
    if (psk.size() < 8) {
        error = "password min 8 chars";
        return false;
    }

    // Radio must be on before hotspot create.
    std::string radio = run_capture("nmcli -t radio wifi 2>/dev/null");
    while (!radio.empty() && (radio.back() == '\n' || radio.back() == '\r')) radio.pop_back();
    if (radio == "disabled" || radio == "off") {
        std::string radio_err;
        if (!nmcli_ok("nmcli radio wifi on 2>&1", radio_err)) {
            error = radio_err.empty() ? "wifi radio off" : radio_err;
            return false;
        }
    }

    // Prefer an explicit wifi ifname so nmcli does not pick a busy device.
    const std::string status = run_capture("nmcli -t -f DEVICE,TYPE,STATE device status 2>/dev/null");
    std::string wifi_dev;
    std::string wifi_state;
    {
        std::istringstream iss(status);
        std::string line;
        while (std::getline(iss, line)) {
            std::string device, type, state;
            std::string cur;
            int field = 0;
            for (size_t i = 0; i < line.size(); ++i) {
                if (line[i] == ':') {
                    if (field == 0) device = cur;
                    else if (field == 1) type = cur;
                    else if (field == 2) state = cur;
                    cur.clear();
                    ++field;
                } else {
                    cur.push_back(line[i]);
                }
            }
            if (field == 2) state = cur;
            if (type != "wifi") continue;
            wifi_dev = device;
            wifi_state = state;
            if (state.find("connected") != std::string::npos) break;
        }
    }
    if (wifi_dev.empty()) {
        error = "no Wi-Fi device";
        return false;
    }

    // Soft-AP needs the radio; an active STA on the same iface blocks hotspot.
    if (wifi_state.find("connected") != std::string::npos) {
        std::string disc_err;
        (void)nmcli_ok("nmcli device disconnect " + shell_quote(wifi_dev) + " 2>&1", disc_err);
    }

    // Delete any leftover Hotspot profile — a stale shared subnet often causes
    // "IP configuration could not be reserved".
    {
        std::string ignore;
        (void)nmcli_ok("nmcli -w 8 connection down Hotspot 2>&1", ignore);
        ignore.clear();
        (void)nmcli_ok("nmcli connection delete Hotspot 2>&1", ignore);
    }

    // Build AP connection with an explicit shared subnet. NM's one-shot
    // `device wifi hotspot` often fails IP reservation when 10.42.0.0/24 is
    // already claimed; try that subnet first, then 10.43.0.0/24.
    const char* subnets[] = {"10.42.0.1/24", "10.43.0.1/24"};
    std::string last_err;
    for (const char* addr : subnets) {
        std::string ignore;
        (void)nmcli_ok("nmcli connection delete Hotspot 2>&1", ignore);

        const std::string add =
            "nmcli connection add type wifi ifname " + shell_quote(wifi_dev) +
            " con-name Hotspot autoconnect no ssid " + shell_quote(ssid) + " 2>&1";
        if (!nmcli_ok(add, last_err)) continue;

        const std::string mod =
            "nmcli connection modify Hotspot "
            "802-11-wireless.mode ap 802-11-wireless.band bg "
            "wifi-sec.key-mgmt wpa-psk wifi-sec.psk " +
            shell_quote(psk) + " ipv4.method shared ipv4.addresses " + addr +
            " ipv6.method ignore 2>&1";
        if (!nmcli_ok(mod, last_err)) {
            (void)nmcli_ok("nmcli connection delete Hotspot 2>&1", ignore);
            continue;
        }

        std::string up_err;
        if (nmcli_ok("nmcli -w 20 connection up Hotspot 2>&1", up_err)) {
            error.clear();
            return true;
        }
        last_err = up_err.empty() ? last_err : up_err;
        (void)nmcli_ok("nmcli connection delete Hotspot 2>&1", ignore);
    }

    // Last resort: NM's built-in hotspot helper (creates its own profile).
    {
        std::string ignore;
        (void)nmcli_ok("nmcli connection delete Hotspot 2>&1", ignore);
    }
    const std::string cmd = "nmcli device wifi hotspot ifname " + shell_quote(wifi_dev) + " ssid " +
                            shell_quote(ssid) + " password " + shell_quote(psk) + " 2>&1";
    if (nmcli_ok(cmd, error)) return true;
    if (error.empty()) error = last_err.empty() ? "hotspot failed" : last_err;
    return false;
}

WifiLinkInfo wifi_active_link() {
    WifiLinkInfo info;
    // ACTIVE:SSID:BSSID:CHAN:FREQ:SIGNAL:SECURITY:RATE:MODE:DEVICE
    const std::string text = run_capture(
        "nmcli -t -f ACTIVE,SSID,BSSID,CHAN,FREQ,SIGNAL,SECURITY,RATE,MODE,DEVICE device wifi list "
        "2>/dev/null");
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        if (line.rfind("yes:", 0) != 0) continue;
        std::vector<std::string> parts;
        std::string cur;
        for (size_t i = 0; i < line.size(); ++i) {
            if (line[i] == '\\' && i + 1 < line.size() && line[i + 1] == ':') {
                cur.push_back(':');
                ++i;
            } else if (line[i] == ':') {
                parts.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(line[i]);
            }
        }
        parts.push_back(cur);
        // ACTIVE SSID BSSID CHAN FREQ SIGNAL SECURITY RATE MODE DEVICE → 10 fields
        if (parts.size() < 10) continue;
        info.associated = true;
        info.ssid = parts[1];
        info.bssid = parts[2];
        try {
            info.channel = std::stoi(parts[3]);
        } catch (...) {
            info.channel = -1;
        }
        try {
            info.frequency_mhz = std::stoi(parts[4]);
        } catch (...) {
            info.frequency_mhz = -1;
        }
        try {
            info.signal = std::stoi(parts[5]);
        } catch (...) {
            info.signal = -1;
        }
        info.security = parts[6];
        info.bitrate = parts[7];
        info.mode = parts[8];
        info.device = parts[9];
        break;
    }
    if (!info.device.empty()) {
        const std::string show =
            run_capture(("nmcli -t -f GENERAL.CONNECTION device show " + shell_quote(info.device) +
                         " 2>/dev/null")
                            .c_str());
        // GENERAL.CONNECTION:Name
        const auto colon = show.find(':');
        if (colon != std::string::npos) {
            info.connection = show.substr(colon + 1);
            while (!info.connection.empty() &&
                   (info.connection.back() == '\n' || info.connection.back() == '\r'))
                info.connection.pop_back();
        }
    }
    return info;
}

std::string wifi_connection_psk(const std::string& connection_name) {
    if (connection_name.empty()) return {};
    const std::string text = run_capture(
        ("nmcli --show-secrets -g 802-11-wireless-security.psk connection show " +
         shell_quote(connection_name) + " 2>/dev/null")
            .c_str());
    std::string psk = text;
    while (!psk.empty() && (psk.back() == '\n' || psk.back() == '\r')) psk.pop_back();
    if (psk.empty() || psk == "--") return {};
    return psk;
}

bool wifi_stop_hotspot(std::string& error) {
    error.clear();
    // Prefer the connection nmcli names "Hotspot"; fall back to any wifi AP mode connection.
    if (nmcli_ok("nmcli -w 8 connection down Hotspot 2>&1", error)) return true;
    const std::string text =
        run_capture("nmcli -t -f NAME,TYPE,DEVICE connection show --active 2>/dev/null");
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        // NAME:TYPE:DEVICE — TYPE may be 802-11-wireless
        const auto c1 = line.find(':');
        if (c1 == std::string::npos) continue;
        const auto c2 = line.find(':', c1 + 1);
        if (c2 == std::string::npos) continue;
        const std::string name = line.substr(0, c1);
        const std::string type = line.substr(c1 + 1, c2 - c1 - 1);
        if (type.find("wireless") == std::string::npos && type.find("wifi") == std::string::npos) continue;
        if (name.empty()) continue;
        error.clear();
        if (nmcli_ok("nmcli -w 8 connection down " + shell_quote(name) + " 2>&1", error)) return true;
    }
    if (error.empty()) error = "no hotspot connection";
    return false;
}

} // namespace platform
