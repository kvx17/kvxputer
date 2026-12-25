#include "capture_fmt.h"

#include "csv_util.h"

#include <cctype>
#include <cstdio>
#include <ctime>
#include <sstream>

namespace tools {
namespace {

std::string trim_copy(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return s.substr(i);
}

bool digits_hms(const std::string& t, int& h, int& m, int& s) {
    std::string d;
    for (unsigned char c : t) {
        if (c >= '0' && c <= '9') d.push_back(static_cast<char>(c));
    }
    if (d.size() < 6) return false;
    try {
        h = std::stoi(d.substr(0, 2));
        m = std::stoi(d.substr(2, 2));
        s = std::stoi(d.substr(4, 2));
    } catch (...) {
        return false;
    }
    return h >= 0 && h <= 23 && m >= 0 && m <= 59 && s >= 0 && s <= 60;
}

bool parse_ymd(const std::string& d, int& y, int& mo, int& day) {
    if (d.size() < 10 || d[4] != '-' || d[7] != '-') return false;
    try {
        y = std::stoi(d.substr(0, 4));
        mo = std::stoi(d.substr(5, 2));
        day = std::stoi(d.substr(8, 2));
    } catch (...) {
        return false;
    }
    return y >= 2020 && mo >= 1 && mo <= 12 && day >= 1 && day <= 31;
}

std::string system_utc_stamp() {
    const std::time_t t = std::time(nullptr);
    std::tm tmv{};
    gmtime_r(&t, &tmv);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tmv);
    return buf;
}

bool parse_iso_utc(const std::string& seen, std::time_t& out) {
    const std::string s = trim_copy(seen);
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
    if (std::sscanf(s.c_str(), "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &se) != 6 &&
        std::sscanf(s.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) != 6) {
        return false;
    }
    std::tm tm{};
    tm.tm_year = y - 1900;
    tm.tm_mon = mo - 1;
    tm.tm_mday = d;
    tm.tm_hour = h;
    tm.tm_min = mi;
    tm.tm_sec = se;
    const std::time_t t = timegm(&tm);
    if (t == static_cast<std::time_t>(-1)) return false;
    out = t;
    return true;
}

} // namespace

std::string wigle_first_seen(const std::string& date_utc, const std::string& time_utc) {
    const std::string t = trim_copy(time_utc);
    // gpsd TPV time is already ISO-8601.
    if (t.size() >= 19 && t[4] == '-' && t[7] == '-' && (t[10] == 'T' || t[10] == ' ')) {
        return t.substr(0, 10) + " " + t.substr(11, 8);
    }
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
    if (parse_ymd(date_utc, y, mo, d) && digits_hms(t, h, mi, se)) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d", y, mo, d, h, mi, se);
        return buf;
    }
    return system_utc_stamp();
}

std::string gpx_time_utc(const std::string& date_utc, const std::string& time_utc) {
    std::string s = wigle_first_seen(date_utc, time_utc);
    if (s.size() >= 19 && s[10] == ' ') s[10] = 'T';
    s.push_back('Z');
    return s;
}

std::string fmt_coord(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.7f", v);
    return buf;
}

std::string fmt_alt(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f", v);
    return buf;
}

std::string wigle_csv_row(const std::string& mac, const std::string& ssid, const std::string& auth,
                          const std::string& when, int ch, int freq, int rssi, double lat, double lon,
                          double alt, float accuracy_m, const std::string& mfg, const std::string& type,
                          const std::string& pmf) {
    std::ostringstream o;
    o << mac << ',' << csv_quote_field(ssid) << ",[" << auth << "]," << csv_quote_field(when) << ',' << ch << ','
      << freq << ',' << rssi << ',' << fmt_coord(lat) << ',' << fmt_coord(lon) << ',' << fmt_alt(alt) << ','
      << accuracy_m << ",," << csv_quote_field(mfg) << ',' << type << ',' << pmf << '\n';
    return o.str();
}

std::int64_t order_from_seen(const std::string& seen, std::int64_t mtime_ns) {
    const std::string t = trim_copy(seen);
    if (t.empty() || t == "—") return mtime_ns;
    std::time_t epoch = 0;
    if (parse_iso_utc(t, epoch) && epoch > 0) return static_cast<std::int64_t>(epoch) * 1000000000LL;
    std::int64_t key = 0;
    int digits = 0;
    for (unsigned char c : t) {
        if (c >= '0' && c <= '9') {
            key = key * 10 + (c - '0');
            ++digits;
            if (digits > 8) return mtime_ns;
        }
    }
    if (key > 0) return key * 1000000000LL;
    return mtime_ns;
}

std::string ble_company_id(const std::string& mfg_hex) {
    std::string hex;
    for (unsigned char c : mfg_hex) {
        if (c == ';') break;
        if (std::isxdigit(c)) hex.push_back(static_cast<char>(c));
    }
    if (hex.size() < 4) return {};
    unsigned b0 = 0, b1 = 0;
    try {
        b0 = static_cast<unsigned>(std::stoul(hex.substr(0, 2), nullptr, 16));
        b1 = static_cast<unsigned>(std::stoul(hex.substr(2, 2), nullptr, 16));
    } catch (...) {
        return {};
    }
    return std::to_string(b0 | (b1 << 8));
}

std::string bytes_to_hex(const uint8_t* p, size_t n) {
    if (!p || n == 0) return {};
    std::string out;
    out.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        char hx[3];
        std::snprintf(hx, sizeof(hx), "%02x", p[i]);
        out += hx;
    }
    return out;
}

} // namespace tools
