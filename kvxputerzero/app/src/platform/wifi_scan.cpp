#include "wifi_scan.h"

#include <cctype>
#include <chrono>
#include <cstdio>
#include <sstream>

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
    return -1;
}

int channel_from_fields(const std::string& chan, const std::string& freq) {
    try {
        const int ch = std::stoi(chan);
        if (ch >= 1 && ch <= 196) return ch;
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
