#include "network_library.h"

#include "csv_util.h"
#include "db.h"
#include "oui_lib.h"
#include "user_paths.h"
#include "wifi_scan.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unordered_map>
#include <unordered_set>

namespace app::netlib {
namespace {

namespace fs = std::filesystem;

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string only_hex_upper(const std::string& in) {
    std::string hex;
    for (unsigned char c : in) {
        if (std::isxdigit(c)) hex.push_back(static_cast<char>(std::toupper(c)));
    }
    return hex;
}

std::int64_t file_mtime_ns(const fs::path& path) {
    struct stat st {};
    if (stat(path.c_str(), &st) != 0) return 0;
    return static_cast<std::int64_t>(st.st_mtim.tv_sec) * 1000000000LL +
           static_cast<std::int64_t>(st.st_mtim.tv_nsec);
}

std::string format_mtime(std::int64_t ns) {
    if (ns <= 0) return {};
    const std::time_t t = static_cast<std::time_t>(ns / 1000000000LL);
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[32];
    if (std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm) == 0) return {};
    return buf;
}

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream oss;
    oss << in.rdbuf();
    return oss.str();
}

int parse_rssi(const std::string& text) {
    if (text.empty()) return -1000;
    // Accept "-63", "-63 dBm", "63" etc.
    std::string num;
    bool saw_digit = false;
    for (char c : text) {
        if (c == '-' && num.empty()) {
            num.push_back(c);
            continue;
        }
        if (std::isdigit(static_cast<unsigned char>(c))) {
            num.push_back(c);
            saw_digit = true;
            continue;
        }
        if (saw_digit) break;
    }
    if (!saw_digit) return -1000;
    try {
        return std::stoi(num);
    } catch (...) {
        return -1000;
    }
}

std::string col(const std::vector<std::string>& row, const std::unordered_map<std::string, size_t>& idx,
                const char* name) {
    const auto it = idx.find(lower(name));
    if (it == idx.end() || it->second >= row.size()) return {};
    return trim(row[it->second]);
}

std::unordered_map<std::string, size_t> header_index(const std::vector<std::string>& header) {
    std::unordered_map<std::string, size_t> idx;
    for (size_t i = 0; i < header.size(); ++i) idx[lower(trim(header[i]))] = i;
    return idx;
}

std::string slice_from_header(const std::string& data, const char* header_prefix) {
    const std::string needle = header_prefix;
    size_t pos = 0;
    while (pos < data.size()) {
        size_t line_end = data.find('\n', pos);
        if (line_end == std::string::npos) line_end = data.size();
        std::string line = data.substr(pos, line_end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind(needle, 0) == 0) return data.substr(pos);
        pos = line_end + (line_end < data.size() ? 1 : 0);
    }
    return {};
}

std::string vendor_for(const std::string& file_vendor, const std::string& bssid) {
    const std::string v = trim(file_vendor);
    if (!v.empty() && v != "—" && lower(v) != "unknown") return v;
    if (bssid.empty()) return {};
    const auto m = tools::oui::lookup(bssid);
    if (m.found) return m.vendor;
    return {};
}

std::string pmf_from_row(const std::vector<std::string>& row,
                       const std::unordered_map<std::string, size_t>& idx) {
    std::string v = col(row, idx, "pmf");
    if (v == "—" || v == "-") return {};
    return v;
}

std::string strip_auth_brackets(std::string s) {
    s = trim(s);
    if (s.size() >= 2 && s.front() == '[' && s.back() == ']') {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

bool seen_usable(const std::string& s) {
    const std::string t = trim(s);
    return !t.empty() && t != "—";
}

std::int64_t order_from_seen(const std::string& seen, std::int64_t mtime_ns) {
    // Prefer chronological strings that sort lexicographically (ISO-ish). Fall back to mtime.
    if (seen_usable(seen)) {
        // Stable-ish numeric key from string: use first digits / hash-like packing of chars.
        // Enough for newest-last Sources and 500 trim when mixed with mtime.
        std::int64_t key = 0;
        for (unsigned char c : seen) {
            if (c >= '0' && c <= '9') key = key * 10 + (c - '0');
            if (key > 1000000000000000LL) break;
        }
        if (key > 0) return key * 1000000000LL; // lift above raw mtime seconds scale roughly
        return mtime_ns;
    }
    return mtime_ns;
}

void push_sighting(std::vector<Sighting>& out, Sighting s, const fs::path& path, std::int64_t mtime_ns) {
    s.source = path.filename().string();
    if (!seen_usable(s.seen)) {
        s.seen = format_mtime(mtime_ns);
        s.seen_order = mtime_ns;
    } else {
        s.seen_order = order_from_seen(s.seen, mtime_ns);
    }
    if (s.rssi_num == -1000) s.rssi_num = parse_rssi(s.rssi);
    if (s.vendor.empty()) s.vendor = vendor_for({}, s.bssid);
    out.push_back(std::move(s));
}

void parse_analyzer_file(const fs::path& path, std::int64_t mtime, std::vector<Sighting>& out) {
    const std::string data = read_file(path);
    if (data.empty()) return;
    const std::string slice = slice_from_header(data, "section,ssid,bssid,ch,rssi,auth,hidden");
    if (slice.empty()) return;
    auto table = tools::parse_csv_table(slice, 64, 100000);
    const auto idx = header_index(table.header);
    for (const auto& row : table.rows) {
        if (row.empty() || lower(trim(row[0])) != "ap") continue;
        Sighting s;
        s.ssid = col(row, idx, "ssid");
        s.bssid = col(row, idx, "bssid");
        s.channel = col(row, idx, "ch");
        s.rssi = col(row, idx, "rssi");
        s.security = col(row, idx, "auth");
        s.pmf = pmf_from_row(row, idx);
        s.hidden = col(row, idx, "hidden");
        s.vendor = vendor_for({}, s.bssid);
        push_sighting(out, std::move(s), path, mtime);
    }
}

std::string captures_dir() {
    const std::string saved = trim([&]() {
        std::ifstream in(tools::config_file("captures_path.txt"));
        if (!in) return std::string{};
        std::string line;
        std::getline(in, line);
        return line;
    }());
    if (!saved.empty()) return saved;
    return (fs::path(tools::data_dir("gps")) / "captures").string();
}

void parse_wigle_file(const fs::path& path, std::int64_t mtime, std::vector<Sighting>& out) {
    const std::string data = read_file(path);
    if (data.empty()) return;
    const std::string slice = slice_from_header(data, "MAC,SSID");
    if (slice.empty()) return;
    auto table = tools::parse_csv_table(slice, 64, 100000);
    const auto idx = header_index(table.header);
    for (const auto& row : table.rows) {
        const std::string type = col(row, idx, "Type");
        if (!type.empty() && lower(type) != "wifi") continue;
        Sighting s;
        s.bssid = col(row, idx, "MAC");
        s.ssid = col(row, idx, "SSID");
        s.security = strip_auth_brackets(col(row, idx, "AuthMode"));
        s.pmf = pmf_from_row(row, idx);
        s.seen = col(row, idx, "FirstSeen");
        s.channel = col(row, idx, "Channel");
        s.frequency = col(row, idx, "Frequency");
        s.rssi = col(row, idx, "RSSI");
        s.latitude = col(row, idx, "CurrentLatitude");
        s.longitude = col(row, idx, "CurrentLongitude");
        // MfgrId is not a vendor name; fill from OUI when possible.
        s.vendor = vendor_for({}, s.bssid);
        push_sighting(out, std::move(s), path, mtime);
    }
}

void parse_recon_file(const fs::path& path, std::int64_t mtime, std::vector<Sighting>& out) {
    const std::string data = read_file(path);
    if (data.empty()) return;
    auto table = tools::parse_csv_table(data, 64, 100000);
    const auto idx = header_index(table.header);
    for (const auto& row : table.rows) {
        const std::string radio = col(row, idx, "Radio");
        if (lower(radio) != "wi-fi" && lower(radio) != "wifi") continue;
        Sighting s;
        s.ssid = col(row, idx, "SSID");
        if (s.ssid == "(hidden)") s.ssid.clear();
        s.bssid = col(row, idx, "BSSID");
        s.vendor = vendor_for(col(row, idx, "Vendor"), s.bssid);
        s.channel = col(row, idx, "Channel");
        if (s.channel == "-") s.channel.clear();
        s.rssi = col(row, idx, "RSSI");
        s.security = col(row, idx, "Security");
        s.pmf = pmf_from_row(row, idx);
        s.hidden = col(row, idx, "Hidden");
        s.latitude = col(row, idx, "Latitude");
        s.longitude = col(row, idx, "Longitude");
        // Seen in recon is a hit counter, not a timestamp — use mtime.
        push_sighting(out, std::move(s), path, mtime);
    }
}

// All Wi-Fi capture files across the three formats, for unified loading/ingest.
enum class Fmt { Analyzer, Wigle, Recon };
struct CapFile {
    fs::path path;
    Fmt fmt;
    std::int64_t mtime_ns;
};

bool ends_csv(const std::string& name) {
    return name.size() >= 4 && lower(name.substr(name.size() - 4)) == ".csv";
}

std::vector<CapFile> list_capture_files() {
    std::vector<CapFile> files;
    auto scan = [&](const fs::path& dir, Fmt fmt, const char* prefix, bool skip_stats) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) return;
        for (const auto& ent : fs::directory_iterator(dir, ec)) {
            if (ec) break;
            if (!ent.is_regular_file(ec)) continue;
            const auto name = ent.path().filename().string();
            if (name.rfind(prefix, 0) != 0 || !ends_csv(name)) continue;
            if (skip_stats && lower(name) == "stats.csv") continue;
            files.push_back({ent.path(), fmt, file_mtime_ns(ent.path())});
        }
    };
    scan(tools::data_dir("wifi-analyzer"), Fmt::Analyzer, "wifi.analyzer-", false);
    scan(captures_dir(), Fmt::Wigle, "wd_", true);
    scan(fs::path(tools::data_dir("recon")) / "scans", Fmt::Recon, "recon_", false);
    return files;
}

void parse_capture_file(const CapFile& f, std::vector<Sighting>& out) {
    switch (f.fmt) {
    case Fmt::Analyzer: parse_analyzer_file(f.path, f.mtime_ns, out); break;
    case Fmt::Wigle: parse_wigle_file(f.path, f.mtime_ns, out); break;
    case Fmt::Recon: parse_recon_file(f.path, f.mtime_ns, out); break;
    }
}

std::string pick_lat_lon(const std::vector<Sighting>& sightings, bool lat) {
    // Prefer a non-empty value from the newest sighting that has one.
    for (auto it = sightings.rbegin(); it != sightings.rend(); ++it) {
        const std::string& v = lat ? it->latitude : it->longitude;
        if (!v.empty()) return v;
    }
    return {};
}

NetworkRow row_from_sightings(const std::string& identity, std::vector<Sighting> sightings) {
    NetworkRow row;
    row.identity = identity;
    row.sightings = std::move(sightings);
    std::sort(row.sightings.begin(), row.sightings.end(),
              [](const Sighting& a, const Sighting& b) { return a.seen_order < b.seen_order; });
    row.times_seen = static_cast<int>(row.sightings.size());
    std::unordered_set<std::string> source_set;
    std::vector<std::string> source_order;
    for (const auto& s : row.sightings) {
        if (row.ssid.empty() && !s.ssid.empty()) row.ssid = s.ssid;
        if (row.bssid.empty() && !s.bssid.empty()) row.bssid = s.bssid;
        if (row.vendor.empty() && !s.vendor.empty()) row.vendor = s.vendor;
        if (row.channel.empty() && !s.channel.empty()) row.channel = s.channel;
        if (row.frequency.empty() && !s.frequency.empty()) row.frequency = s.frequency;
        if (row.security.empty() && !s.security.empty()) row.security = s.security;
        if (!s.pmf.empty()) row.pmf = s.pmf;
        if (row.hidden.empty() && !s.hidden.empty()) row.hidden = s.hidden;
        if (s.rssi_num != -1000 && (row.best_rssi_num == -1000 || s.rssi_num > row.best_rssi_num)) {
            row.best_rssi_num = s.rssi_num;
            row.best_rssi = s.rssi;
        }
        if (row.first_seen.empty() || s.seen_order < row.first_seen_order) {
            row.first_seen = s.seen;
            row.first_seen_order = s.seen_order;
        }
        if (row.last_seen.empty() || s.seen_order >= row.last_seen_order) {
            row.last_seen = s.seen;
            row.last_seen_order = s.seen_order;
        }
        if (!s.source.empty() && source_set.insert(s.source).second) {
            source_order.push_back(s.source);
        }
    }
    // Sources newest last: sightings are oldest→newest, so last unique occurrence order.
    // Rebuild from chronological sightings keeping last occurrence order.
    source_set.clear();
    source_order.clear();
    for (const auto& s : row.sightings) {
        if (s.source.empty()) continue;
        if (source_set.insert(s.source).second) source_order.push_back(s.source);
        else {
            source_order.erase(std::remove(source_order.begin(), source_order.end(), s.source),
                               source_order.end());
            source_order.push_back(s.source);
        }
    }
    for (size_t i = 0; i < source_order.size(); ++i) {
        if (i) row.sources += ',';
        row.sources += source_order[i];
    }
    row.latitude = pick_lat_lon(row.sightings, true);
    row.longitude = pick_lat_lon(row.sightings, false);
    if (row.vendor.empty()) row.vendor = vendor_for({}, row.bssid);
    return row;
}

void attach_profiles(std::vector<NetworkRow>& rows) {
    const auto profiles = platform::wifi_saved_profiles();
    const auto link = platform::wifi_active_link();
    const bool active_ok = link.associated && lower(link.mode) != "ap";
    std::unordered_map<std::string, const platform::WifiSavedProfile*> by_ssid;
    for (const auto& p : profiles.profiles) by_ssid[p.ssid] = &p;

    for (auto& row : rows) {
        if (const auto it = by_ssid.find(row.ssid); it != by_ssid.end()) {
            row.profile = it->second->name;
        }
        if (active_ok && !link.ssid.empty() && link.ssid == row.ssid) {
            row.connected = "yes";
            if (row.profile.empty() && !link.connection.empty()) row.profile = link.connection;
        }
    }
}

std::vector<std::string> discovered_header() {
    return {"SSID",     "BSSID",     "Vendor",    "Channel",   "Frequency", "Security", "PMF",
            "Hidden",   "Best RSSI", "First seen", "Last seen", "Times seen", "Latitude",
            "Longitude", "Profile",  "Connected", "Sources"};
}

std::vector<std::string> to_cells(const NetworkRow& row) {
    return {row.ssid,     row.bssid,     row.vendor,    row.channel,   row.frequency, row.security,
            row.pmf.empty() ? "—" : row.pmf,
            row.hidden,   row.best_rssi, row.first_seen, row.last_seen, std::to_string(row.times_seen),
            row.latitude, row.longitude, row.profile,  row.connected, row.sources};
}

void trim_newest(std::vector<NetworkRow>& rows, size_t cap, SheetBuild& build) {
    build.total_rows = rows.size();
    if (rows.size() <= cap) {
        build.shown_rows = rows.size();
        return;
    }
    std::stable_sort(rows.begin(), rows.end(), [](const NetworkRow& a, const NetworkRow& b) {
        return a.last_seen_order > b.last_seen_order;
    });
    rows.resize(cap);
    build.shown_rows = cap;
    build.status_note = "showing " + std::to_string(cap) + " of " + std::to_string(build.total_rows);
}

bool bssid_compatible(const std::string& profile_bssid, const std::string& active_bssid,
                      const std::string& sighting_bssid) {
    const std::string want = !profile_bssid.empty() ? profile_bssid : active_bssid;
    if (want.empty() || sighting_bssid.empty()) return true;
    return only_hex_upper(want) == only_hex_upper(sighting_bssid);
}

std::vector<std::string> past_scans_header() {
    return {"Source", "Seen", "SSID", "BSSID", "Vendor", "Channel", "Frequency",
            "Security", "PMF", "RSSI", "Latitude", "Longitude"};
}

// ---- SQLite-backed capture store: uncapped history + search, low RAM ------------------------
// sightings = append-only raw rows; networks = materialized merge per identity; imported_files
// tracks what's ingested (by mtime) so re-opening only processes new/changed captures.
const char* kNetCols =
    "identity,ssid,bssid,vendor,channel,frequency,security,pmf,hidden,best_rssi,best_rssi_num,"
    "first_seen,first_order,last_seen,last_order,times_seen,lat,lon,sources";

tools::db::Db& captures_db() {
    static tools::db::Db db = [] {
        tools::db::Db d;
        std::string err;
        if (d.open(tools::data_dir("db") + "/captures.sqlite", err)) {
            d.exec(
                "CREATE TABLE IF NOT EXISTS sightings(file TEXT,identity TEXT,ssid TEXT,bssid TEXT,"
                "vendor TEXT,channel TEXT,frequency TEXT,security TEXT,pmf TEXT,hidden TEXT,rssi TEXT,"
                "rssi_num INT,seen TEXT,seen_order INT,lat TEXT,lon TEXT,source TEXT);"
                "CREATE INDEX IF NOT EXISTS ix_s_identity ON sightings(identity);"
                "CREATE INDEX IF NOT EXISTS ix_s_file ON sightings(file);"
                "CREATE TABLE IF NOT EXISTS networks(identity TEXT PRIMARY KEY,ssid TEXT,bssid TEXT,"
                "vendor TEXT,channel TEXT,frequency TEXT,security TEXT,pmf TEXT,hidden TEXT,best_rssi TEXT,"
                "best_rssi_num INT,first_seen TEXT,first_order INT,last_seen TEXT,last_order INT,"
                "times_seen INT,lat TEXT,lon TEXT,sources TEXT);"
                "CREATE INDEX IF NOT EXISTS ix_n_last ON networks(last_order);"
                "CREATE INDEX IF NOT EXISTS ix_n_ssid ON networks(ssid);"
                "CREATE TABLE IF NOT EXISTS imported_files(file TEXT PRIMARY KEY,mtime_ns INT);"
                // BLE devices (same two-table shape, separate import tracking).
                "CREATE TABLE IF NOT EXISTS device_sightings(file TEXT,identity TEXT,name TEXT,"
                "address TEXT,vendor TEXT,type TEXT,rssi TEXT,rssi_num INT,seen TEXT,seen_order INT,"
                "services TEXT,mfg TEXT,distance TEXT,confidence TEXT,match TEXT,state TEXT,battery TEXT,"
                "devkey TEXT,lat TEXT,lon TEXT,source TEXT);"
                "CREATE INDEX IF NOT EXISTS ix_ds_identity ON device_sightings(identity);"
                "CREATE INDEX IF NOT EXISTS ix_ds_file ON device_sightings(file);"
                "CREATE TABLE IF NOT EXISTS devices(identity TEXT PRIMARY KEY,name TEXT,address TEXT,"
                "vendor TEXT,type TEXT,best_rssi TEXT,best_rssi_num INT,first_seen TEXT,first_order INT,"
                "last_seen TEXT,last_order INT,times_seen INT,services TEXT,mfg TEXT,distance TEXT,"
                "confidence TEXT,match TEXT,state TEXT,battery TEXT,devkey TEXT,lat TEXT,lon TEXT,"
                "sources TEXT);"
                "CREATE INDEX IF NOT EXISTS ix_d_last ON devices(last_order);"
                "CREATE TABLE IF NOT EXISTS imported_dev(file TEXT PRIMARY KEY,mtime_ns INT);",
                err);
        }
        return d;
    }();
    return db;
}

Sighting sighting_from_db(const tools::db::Db::Stmt& q) {
    Sighting s;
    s.ssid = q.col_text(2);
    s.bssid = q.col_text(3);
    s.vendor = q.col_text(4);
    s.channel = q.col_text(5);
    s.frequency = q.col_text(6);
    s.security = q.col_text(7);
    s.pmf = q.col_text(8);
    s.hidden = q.col_text(9);
    s.rssi = q.col_text(10);
    s.rssi_num = static_cast<int>(q.col_int(11));
    s.seen = q.col_text(12);
    s.seen_order = q.col_int(13);
    s.latitude = q.col_text(14);
    s.longitude = q.col_text(15);
    s.source = q.col_text(16);
    return s;
}

NetworkRow network_from_db(const tools::db::Db::Stmt& q) {
    NetworkRow r;
    r.identity = q.col_text(0);
    r.ssid = q.col_text(1);
    r.bssid = q.col_text(2);
    r.vendor = q.col_text(3);
    r.channel = q.col_text(4);
    r.frequency = q.col_text(5);
    r.security = q.col_text(6);
    r.pmf = q.col_text(7);
    r.hidden = q.col_text(8);
    r.best_rssi = q.col_text(9);
    r.best_rssi_num = static_cast<int>(q.col_int(10));
    r.first_seen = q.col_text(11);
    r.first_seen_order = q.col_int(12);
    r.last_seen = q.col_text(13);
    r.last_seen_order = q.col_int(14);
    r.times_seen = static_cast<int>(q.col_int(15));
    r.latitude = q.col_text(16);
    r.longitude = q.col_text(17);
    r.sources = q.col_text(18);
    return r;
}

void upsert_network(tools::db::Db& db, const NetworkRow& r) {
    std::string err;
    auto st = db.prepare(
        "INSERT INTO networks(identity,ssid,bssid,vendor,channel,frequency,security,pmf,hidden,"
        "best_rssi,best_rssi_num,first_seen,first_order,last_seen,last_order,times_seen,lat,lon,sources)"
        " VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,?18,?19)"
        " ON CONFLICT(identity) DO UPDATE SET ssid=excluded.ssid,bssid=excluded.bssid,vendor=excluded.vendor,"
        "channel=excluded.channel,frequency=excluded.frequency,security=excluded.security,pmf=excluded.pmf,"
        "hidden=excluded.hidden,best_rssi=excluded.best_rssi,best_rssi_num=excluded.best_rssi_num,"
        "first_seen=excluded.first_seen,first_order=excluded.first_order,last_seen=excluded.last_seen,"
        "last_order=excluded.last_order,times_seen=excluded.times_seen,lat=excluded.lat,lon=excluded.lon,"
        "sources=excluded.sources;",
        err);
    if (!st.valid()) return;
    st.bind(1, r.identity);
    st.bind(2, r.ssid);
    st.bind(3, r.bssid);
    st.bind(4, r.vendor);
    st.bind(5, r.channel);
    st.bind(6, r.frequency);
    st.bind(7, r.security);
    st.bind(8, r.pmf);
    st.bind(9, r.hidden);
    st.bind(10, r.best_rssi);
    st.bind(11, static_cast<std::int64_t>(r.best_rssi_num));
    st.bind(12, r.first_seen);
    st.bind(13, r.first_seen_order);
    st.bind(14, r.last_seen);
    st.bind(15, r.last_seen_order);
    st.bind(16, static_cast<std::int64_t>(r.times_seen));
    st.bind(17, r.latitude);
    st.bind(18, r.longitude);
    st.bind(19, r.sources);
    st.step();
}

void recompute_network(tools::db::Db& db, const std::string& identity) {
    std::string err;
    auto q = db.prepare("SELECT * FROM sightings WHERE identity=?1;", err);
    if (!q.valid()) return;
    q.bind(1, identity);
    std::vector<Sighting> sl;
    while (q.step()) sl.push_back(sighting_from_db(q));
    if (sl.empty()) return;
    upsert_network(db, row_from_sightings(identity, std::move(sl)));
}

// Parse any new/changed capture files into the DB; unchanged files are skipped (low RAM).
void ingest_captures() {
    tools::db::Db& db = captures_db();
    if (!db.is_open()) return;
    tools::oui::ensure_loaded();
    std::string err;
    std::unordered_map<std::string, std::int64_t> done;
    {
        auto q = db.prepare("SELECT file,mtime_ns FROM imported_files;", err);
        while (q.valid() && q.step()) done[q.col_text(0)] = q.col_int(1);
    }
    for (const auto& f : list_capture_files()) {
        const std::string key = f.path.string();
        const auto it = done.find(key);
        if (it != done.end() && it->second >= f.mtime_ns) continue;
        std::vector<Sighting> sl;
        parse_capture_file(f, sl);
        db.exec("BEGIN;", err);
        {
            auto del = db.prepare("DELETE FROM sightings WHERE file=?1;", err);
            if (del.valid()) {
                del.bind(1, key);
                del.step();
            }
        }
        std::unordered_set<std::string> ids;
        {
            auto ins = db.prepare(
                "INSERT INTO sightings(file,identity,ssid,bssid,vendor,channel,frequency,security,pmf,"
                "hidden,rssi,rssi_num,seen,seen_order,lat,lon,source) "
                "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17);",
                err);
            if (ins.valid()) {
                for (const auto& s : sl) {
                    const std::string id = network_identity(s.bssid, s.ssid);
                    if (id.empty()) continue;
                    ids.insert(id);
                    ins.reset();
                    ins.bind(1, key);
                    ins.bind(2, id);
                    ins.bind(3, s.ssid);
                    ins.bind(4, s.bssid);
                    ins.bind(5, s.vendor);
                    ins.bind(6, s.channel);
                    ins.bind(7, s.frequency);
                    ins.bind(8, s.security);
                    ins.bind(9, s.pmf);
                    ins.bind(10, s.hidden);
                    ins.bind(11, s.rssi);
                    ins.bind(12, static_cast<std::int64_t>(s.rssi_num));
                    ins.bind(13, s.seen);
                    ins.bind(14, s.seen_order);
                    ins.bind(15, s.latitude);
                    ins.bind(16, s.longitude);
                    ins.bind(17, s.source);
                    ins.step();
                }
            }
        }
        {
            auto up = db.prepare("INSERT INTO imported_files(file,mtime_ns) VALUES(?1,?2) "
                                 "ON CONFLICT(file) DO UPDATE SET mtime_ns=excluded.mtime_ns;",
                                 err);
            if (up.valid()) {
                up.bind(1, key);
                up.bind(2, f.mtime_ns);
                up.step();
            }
        }
        db.exec("COMMIT;", err);
        for (const auto& id : ids) recompute_network(db, id);
    }
}

SheetBuild sheet_from_network_query(const std::string& where, const std::string& like, size_t total) {
    SheetBuild build;
    build.total_rows = total;
    tools::db::Db& db = captures_db();
    std::string err;
    std::vector<NetworkRow> rows;
    // The WHERE (when searching) uses ?1 for the LIKE; give LIMIT its own next param.
    const std::string limit_param = like.empty() ? "?1" : "?2";
    auto q = db.prepare("SELECT " + std::string(kNetCols) + " FROM networks " + where +
                            " ORDER BY last_order DESC LIMIT " + limit_param + ";",
                        err);
    if (q.valid()) {
        int next = 1;
        if (!like.empty()) q.bind(next++, like);
        q.bind(next, static_cast<std::int64_t>(kMaxSheetRows));
        while (q.step()) rows.push_back(network_from_db(q));
    }
    attach_profiles(rows);
    build.shown_rows = rows.size();
    if (build.total_rows > build.shown_rows) {
        build.status_note = "showing " + std::to_string(build.shown_rows) + " of " +
                            std::to_string(build.total_rows);
    }
    std::vector<std::vector<std::string>> data;
    data.reserve(rows.size());
    for (const auto& r : rows) data.push_back(to_cells(r));
    build.bytes = tools::write_csv_table(discovered_header(), data);
    return build;
}

std::int64_t count_networks(const std::string& where, const std::string& like) {
    tools::db::Db& db = captures_db();
    std::string err;
    auto c = db.prepare("SELECT COUNT(*) FROM networks " + where + ";", err);
    if (!c.valid()) return 0;
    if (!like.empty()) c.bind(1, like);
    return c.step() ? c.col_int(0) : 0;
}

// Raw sightings for one SSID (for Past scans / My Networks), from the DB.
std::vector<Sighting> sightings_for_ssid(const std::string& ssid) {
    std::vector<Sighting> out;
    tools::db::Db& db = captures_db();
    std::string err;
    auto q = db.prepare("SELECT * FROM sightings WHERE ssid=?1;", err);
    if (q.valid()) {
        q.bind(1, ssid);
        while (q.step()) out.push_back(sighting_from_db(q));
    }
    return out;
}

std::vector<std::string> distinct_ssids() {
    std::vector<std::string> out;
    tools::db::Db& db = captures_db();
    std::string err;
    auto q = db.prepare("SELECT DISTINCT ssid FROM networks WHERE ssid<>'';", err);
    if (q.valid())
        while (q.step()) out.push_back(q.col_text(0));
    return out;
}

} // namespace

std::string network_identity(const std::string& bssid, const std::string& ssid) {
    const std::string hex = only_hex_upper(bssid);
    if (!hex.empty()) return hex;
    return ssid;
}

std::vector<Sighting> load_all_sightings() {
    tools::oui::ensure_loaded();
    std::vector<Sighting> out;
    for (const auto& f : list_capture_files()) parse_capture_file(f, out);
    return out;
}

std::vector<NetworkRow> merge_by_identity(const std::vector<Sighting>& sightings) {
    std::unordered_map<std::string, std::vector<Sighting>> buckets;
    std::vector<std::string> order;
    for (const auto& s : sightings) {
        const std::string id = network_identity(s.bssid, s.ssid);
        if (id.empty()) continue;
        if (buckets.find(id) == buckets.end()) order.push_back(id);
        buckets[id].push_back(s);
    }
    std::vector<NetworkRow> rows;
    rows.reserve(order.size());
    for (const auto& id : order) rows.push_back(row_from_sightings(id, std::move(buckets[id])));
    return rows;
}

SheetBuild build_discovered_sheet() {
    ingest_captures();
    return sheet_from_network_query("", "", static_cast<size_t>(count_networks("", "")));
}

SheetBuild search_discovered_sheet(const std::string& query) {
    ingest_captures();
    if (query.empty()) return build_discovered_sheet();
    const std::string like = "%" + query + "%";
    const std::string where = "WHERE ssid LIKE ?1 OR bssid LIKE ?1 OR vendor LIKE ?1";
    return sheet_from_network_query(where, like, static_cast<size_t>(count_networks(where, like)));
}

std::vector<NetworkRow> load_my_network_rows(bool& nmcli_ok) {
    const auto profiles = platform::wifi_saved_profiles();
    nmcli_ok = profiles.nmcli_ok;
    const auto link = platform::wifi_active_link();
    const bool active_ok = link.associated && lower(link.mode) != "ap" && !link.ssid.empty();

    ingest_captures();

    std::vector<NetworkRow> rows;
    std::unordered_set<std::string> seen_ssid;

    auto add_ssid = [&](const std::string& ssid, const std::string& profile_name,
                        const std::string& profile_bssid) {
        if (ssid.empty() || !seen_ssid.insert(ssid).second) return;
        std::vector<Sighting> attached;
        const std::string active_bssid =
            (active_ok && link.ssid == ssid) ? link.bssid : std::string{};
        for (auto& s : sightings_for_ssid(ssid)) {
            if (!bssid_compatible(profile_bssid, active_bssid, s.bssid)) continue;
            attached.push_back(std::move(s));
        }
        NetworkRow row = row_from_sightings(network_identity(profile_bssid, ssid), std::move(attached));
        row.ssid = ssid;
        if (row.bssid.empty()) row.bssid = profile_bssid;
        if (row.bssid.empty() && active_ok && link.ssid == ssid) row.bssid = link.bssid;
        if (row.vendor.empty()) row.vendor = vendor_for({}, row.bssid);
        row.profile = profile_name;
        if (active_ok && link.ssid == ssid) {
            row.connected = "yes";
            if (row.profile.empty()) row.profile = link.connection;
        }
        rows.push_back(std::move(row));
    };

    if (profiles.nmcli_ok) {
        for (const auto& p : profiles.profiles) add_ssid(p.ssid, p.name, p.bssid);
        if (active_ok) {
            std::string pname = link.connection;
            std::string pbssid = link.bssid;
            for (const auto& p : profiles.profiles) {
                if (p.ssid == link.ssid) {
                    pname = p.name;
                    pbssid = p.bssid.empty() ? link.bssid : p.bssid;
                    break;
                }
            }
            add_ssid(link.ssid, pname, pbssid);
        }
    } else {
        for (const auto& ssid : distinct_ssids()) add_ssid(ssid, {}, {});
    }
    return rows;
}

SheetBuild build_my_networks_sheet() {
    SheetBuild build;
    auto rows = load_my_network_rows(build.nmcli_ok);
    if (!build.nmcli_ok) build.status_note = "no saved networks";

    trim_newest(rows, kMaxSheetRows, build);
    if (!build.nmcli_ok) {
        // Prefer the missing-nmcli note; append truncate note if needed.
        if (build.total_rows > build.shown_rows && build.shown_rows > 0) {
            build.status_note = "no saved networks; showing " + std::to_string(build.shown_rows) + " of " +
                                std::to_string(build.total_rows);
        } else {
            build.status_note = "no saved networks";
        }
    }
    std::vector<std::vector<std::string>> data;
    data.reserve(rows.size());
    for (const auto& r : rows) data.push_back(to_cells(r));
    build.bytes = tools::write_csv_table(discovered_header(), data);
    return build;
}

SheetBuild build_past_scans_sheet(const std::string& ssid) {
    SheetBuild build;
    if (ssid.empty()) {
        build.bytes = tools::write_csv_table(past_scans_header(), {});
        return build;
    }
    const auto profiles = platform::wifi_saved_profiles();
    const auto link = platform::wifi_active_link();
    const bool active_ok = link.associated && lower(link.mode) != "ap" && link.ssid == ssid;
    std::string profile_bssid;
    for (const auto& p : profiles.profiles) {
        if (p.ssid == ssid) {
            profile_bssid = p.bssid;
            break;
        }
    }
    const std::string active_bssid = active_ok ? link.bssid : std::string{};

    ingest_captures();
    std::vector<Sighting> attached;
    for (auto& s : sightings_for_ssid(ssid)) {
        if (!bssid_compatible(profile_bssid, active_bssid, s.bssid)) continue;
        attached.push_back(std::move(s));
    }
    std::sort(attached.begin(), attached.end(),
              [](const Sighting& a, const Sighting& b) { return a.seen_order > b.seen_order; });
    build.total_rows = attached.size();
    if (attached.size() > kMaxSheetRows) {
        attached.resize(kMaxSheetRows);
        build.status_note =
            "showing " + std::to_string(kMaxSheetRows) + " of " + std::to_string(build.total_rows);
    }
    build.shown_rows = attached.size();
    std::vector<std::vector<std::string>> data;
    data.reserve(attached.size());
    for (const auto& s : attached) {
        data.push_back({s.source, s.seen, s.ssid, s.bssid, s.vendor, s.channel, s.frequency, s.security,
                        s.pmf.empty() ? "—" : s.pmf, s.rssi, s.latitude, s.longitude});
    }
    build.bytes = tools::write_csv_table(past_scans_header(), data);
    return build;
}

namespace {

struct DeviceSighting {
    std::string name;
    std::string address;
    std::string vendor;
    std::string type;
    std::string rssi;
    int rssi_num{-1000};
    std::string seen;
    std::int64_t seen_order{0};
    std::string services;
    std::string mfg;
    std::string distance;
    std::string confidence;
    std::string match;
    std::string state;
    std::string battery;
    std::string key;
    std::string latitude;
    std::string longitude;
    std::string source;
};

struct DeviceAgg {
    std::string identity;
    std::string name;
    std::string address;
    std::string vendor;
    std::string type;
    std::string best_rssi;
    int best_rssi_num{-1000};
    std::string first_seen;
    std::string last_seen;
    std::int64_t first_seen_order{0};
    std::int64_t last_seen_order{0};
    int times_seen{0};
    std::string services;
    std::string mfg;
    std::string distance;
    std::string confidence;
    std::string match;
    std::string state;
    std::string battery;
    std::string key;
    std::string latitude;
    std::string longitude;
    std::string sources;
    std::vector<DeviceSighting> sightings;
};

std::string clean_ble_name(std::string name) {
    name = trim(name);
    if (name == "(unknown)" || name == "(no name)") return {};
    return name;
}

void push_device(std::vector<DeviceSighting>& out, DeviceSighting s, const fs::path& path,
                std::int64_t mtime_ns) {
    s.source = path.filename().string();
    if (!seen_usable(s.seen)) {
        s.seen = format_mtime(mtime_ns);
        s.seen_order = mtime_ns;
    } else {
        s.seen_order = order_from_seen(s.seen, mtime_ns);
    }
    if (s.rssi_num == -1000) s.rssi_num = parse_rssi(s.rssi);
    if (s.vendor.empty()) s.vendor = vendor_for({}, s.address);
    out.push_back(std::move(s));
}

void parse_wigle_ble_file(const fs::path& path, std::int64_t mtime, std::vector<DeviceSighting>& out) {
    const std::string data = read_file(path);
    if (data.empty()) return;
    const std::string slice = slice_from_header(data, "MAC,SSID");
    if (slice.empty()) return;
    auto table = tools::parse_csv_table(slice, 64, 100000);
    const auto idx = header_index(table.header);
    for (const auto& row : table.rows) {
        if (lower(col(row, idx, "Type")) != "ble") continue;
        DeviceSighting s;
        s.address = col(row, idx, "MAC");
        s.name = clean_ble_name(col(row, idx, "SSID"));
        s.type = "BLE";
        // Wardrive logs drones as "[BLE DRONE]" / "[BLE DRONE?]".
        const std::string auth = col(row, idx, "AuthMode");
        if (auth.rfind("[BLE DRONE", 0) == 0 && auth.back() == ']') s.type = auth.substr(5, auth.size() - 6);
        s.seen = col(row, idx, "FirstSeen");
        s.rssi = col(row, idx, "RSSI");
        s.mfg = col(row, idx, "MfgrId");
        s.latitude = col(row, idx, "CurrentLatitude");
        s.longitude = col(row, idx, "CurrentLongitude");
        s.vendor = vendor_for({}, s.address);
        push_device(out, std::move(s), path, mtime);
    }
}

void parse_recon_ble_file(const fs::path& path, std::int64_t mtime, std::vector<DeviceSighting>& out) {
    const std::string data = read_file(path);
    if (data.empty()) return;
    auto table = tools::parse_csv_table(data, 64, 100000);
    const auto idx = header_index(table.header);
    for (const auto& row : table.rows) {
        if (lower(col(row, idx, "Radio")) != "ble") continue;
        DeviceSighting s;
        s.name = clean_ble_name(col(row, idx, "Name"));
        s.address = col(row, idx, "Address");
        s.vendor = vendor_for(col(row, idx, "Vendor"), s.address);
        s.type = col(row, idx, "Device");
        if (s.type.empty()) s.type = col(row, idx, "Type");
        if (s.type.empty()) s.type = "BLE";
        s.rssi = col(row, idx, "RSSI");
        s.services = col(row, idx, "Services");
        s.mfg = col(row, idx, "Mfg");
        s.confidence = col(row, idx, "Confidence");
        s.latitude = col(row, idx, "Latitude");
        s.longitude = col(row, idx, "Longitude");
        push_device(out, std::move(s), path, mtime);
    }
}

void parse_ble_tool_file(const fs::path& path, std::int64_t mtime, std::vector<DeviceSighting>& out) {
    const std::string data = read_file(path);
    if (data.empty()) return;
    auto table = tools::parse_csv_table(data, 64, 100000);
    const auto idx = header_index(table.header);
    for (const auto& row : table.rows) {
        DeviceSighting s;
        s.address = col(row, idx, "Address");
        if (s.address.empty()) s.address = col(row, idx, "MAC");
        s.name = clean_ble_name(col(row, idx, "Name"));
        if (s.name.empty()) s.name = clean_ble_name(col(row, idx, "SSID"));
        if (s.address.empty() && s.name.empty()) continue;
        const std::string radio = col(row, idx, "Radio");
        if (!radio.empty() && lower(radio) != "ble") continue;
        s.vendor = vendor_for(col(row, idx, "Vendor"), s.address);
        s.type = col(row, idx, "Device");
        if (s.type.empty()) s.type = col(row, idx, "Type");
        if (s.type.empty()) s.type = "BLE";
        s.rssi = col(row, idx, "RSSI");
        s.services = col(row, idx, "Services");
        s.mfg = col(row, idx, "Mfg");
        if (s.mfg.empty()) s.mfg = col(row, idx, "MfgrId");
        s.distance = col(row, idx, "Est. distance");
        s.confidence = col(row, idx, "Confidence");
        s.match = col(row, idx, "Match");
        s.state = col(row, idx, "State");
        s.battery = col(row, idx, "Battery");
        s.key = col(row, idx, "Key");
        s.latitude = col(row, idx, "Latitude");
        s.longitude = col(row, idx, "Longitude");
        push_device(out, std::move(s), path, mtime);
    }
}

enum class DevFmt { Wigle, Recon, BleTool };
struct DevFile {
    fs::path path;
    DevFmt fmt;
    std::int64_t mtime_ns;
};

std::vector<DevFile> list_device_files() {
    std::vector<DevFile> files;
    auto scan = [&](const fs::path& dir, DevFmt fmt, const std::string& prefix, bool skip_stats) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) return;
        for (const auto& ent : fs::directory_iterator(dir, ec)) {
            if (ec) break;
            if (!ent.is_regular_file(ec)) continue;
            const auto name = ent.path().filename().string();
            if (name.rfind(prefix, 0) != 0 || !ends_csv(name)) continue;
            if (skip_stats && lower(name) == "stats.csv") continue;
            files.push_back({ent.path(), fmt, file_mtime_ns(ent.path())});
        }
    };
    scan(captures_dir(), DevFmt::Wigle, "wd_", true);
    scan(fs::path(tools::data_dir("recon")) / "scans", DevFmt::Recon, "recon_", false);
    for (const char* slug : {"ble-scan", "ble-hunter", "ble-sniffer", "ble-flipper", "ble-airtag",
                             "ble-skimmer", "ble-drone"}) {
        scan(fs::path(tools::data_dir(slug)) / "scans", DevFmt::BleTool, std::string(slug) + "_", false);
    }
    return files;
}

void parse_device_file(const DevFile& f, std::vector<DeviceSighting>& out) {
    switch (f.fmt) {
    case DevFmt::Wigle: parse_wigle_ble_file(f.path, f.mtime_ns, out); break;
    case DevFmt::Recon: parse_recon_ble_file(f.path, f.mtime_ns, out); break;
    case DevFmt::BleTool: parse_ble_tool_file(f.path, f.mtime_ns, out); break;
    }
}

std::string pick_device_field(const std::vector<DeviceSighting>& sightings,
                              std::string DeviceSighting::*field) {
    for (auto it = sightings.rbegin(); it != sightings.rend(); ++it) {
        const std::string& v = (*it).*field;
        if (!v.empty()) return v;
    }
    return {};
}

DeviceAgg device_row_from_sightings(const std::string& identity, std::vector<DeviceSighting> sightings) {
    DeviceAgg row;
    row.identity = identity;
    row.sightings = std::move(sightings);
    std::sort(row.sightings.begin(), row.sightings.end(),
              [](const DeviceSighting& a, const DeviceSighting& b) { return a.seen_order < b.seen_order; });
    row.times_seen = static_cast<int>(row.sightings.size());
    for (const auto& s : row.sightings) {
        if (row.name.empty() && !s.name.empty()) row.name = s.name;
        if (row.address.empty() && !s.address.empty()) row.address = s.address;
        if (row.vendor.empty() && !s.vendor.empty()) row.vendor = s.vendor;
        if (row.type.empty() && !s.type.empty()) row.type = s.type;
        if (s.rssi_num != -1000 && (row.best_rssi_num == -1000 || s.rssi_num > row.best_rssi_num)) {
            row.best_rssi_num = s.rssi_num;
            row.best_rssi = s.rssi;
        }
        if (row.first_seen.empty() || s.seen_order < row.first_seen_order) {
            row.first_seen = s.seen;
            row.first_seen_order = s.seen_order;
        }
        if (row.last_seen.empty() || s.seen_order >= row.last_seen_order) {
            row.last_seen = s.seen;
            row.last_seen_order = s.seen_order;
        }
    }
    row.services = pick_device_field(row.sightings, &DeviceSighting::services);
    row.mfg = pick_device_field(row.sightings, &DeviceSighting::mfg);
    row.distance = pick_device_field(row.sightings, &DeviceSighting::distance);
    row.confidence = pick_device_field(row.sightings, &DeviceSighting::confidence);
    row.match = pick_device_field(row.sightings, &DeviceSighting::match);
    row.state = pick_device_field(row.sightings, &DeviceSighting::state);
    row.battery = pick_device_field(row.sightings, &DeviceSighting::battery);
    row.key = pick_device_field(row.sightings, &DeviceSighting::key);
    row.latitude = pick_device_field(row.sightings, &DeviceSighting::latitude);
    row.longitude = pick_device_field(row.sightings, &DeviceSighting::longitude);

    std::unordered_set<std::string> source_set;
    std::vector<std::string> source_order;
    for (const auto& s : row.sightings) {
        if (s.source.empty()) continue;
        if (source_set.insert(s.source).second) source_order.push_back(s.source);
        else {
            source_order.erase(std::remove(source_order.begin(), source_order.end(), s.source),
                               source_order.end());
            source_order.push_back(s.source);
        }
    }
    for (size_t i = 0; i < source_order.size(); ++i) {
        if (i) row.sources += ',';
        row.sources += source_order[i];
    }
    if (row.vendor.empty()) row.vendor = vendor_for({}, row.address);
    if (row.type.empty()) row.type = "BLE";
    return row;
}

std::vector<std::string> devices_header() {
    return {"Name",       "Address",   "Vendor",     "Type",        "Best RSSI", "First seen",
            "Last seen",  "Times seen", "Services",  "Mfg",         "Est. distance", "Confidence",
            "Match",      "State",     "Battery",    "Key",         "Latitude",  "Longitude",
            "Sources"};
}

std::vector<std::string> device_to_cells(const DeviceAgg& row) {
    return {row.name,       row.address,  row.vendor,    row.type,        row.best_rssi,
            row.first_seen, row.last_seen, std::to_string(row.times_seen), row.services, row.mfg,
            row.distance,   row.confidence, row.match,   row.state,        row.battery,
            row.key,        row.latitude, row.longitude, row.sources};
}

// ---- SQLite device layer (mirrors the networks layer) ---------------------------------------
const char* kDevCols =
    "identity,name,address,vendor,type,best_rssi,best_rssi_num,first_seen,first_order,last_seen,"
    "last_order,times_seen,services,mfg,distance,confidence,match,state,battery,devkey,lat,lon,sources";

DeviceSighting device_sighting_from_db(const tools::db::Db::Stmt& q) {
    DeviceSighting s;
    s.name = q.col_text(2);
    s.address = q.col_text(3);
    s.vendor = q.col_text(4);
    s.type = q.col_text(5);
    s.rssi = q.col_text(6);
    s.rssi_num = static_cast<int>(q.col_int(7));
    s.seen = q.col_text(8);
    s.seen_order = q.col_int(9);
    s.services = q.col_text(10);
    s.mfg = q.col_text(11);
    s.distance = q.col_text(12);
    s.confidence = q.col_text(13);
    s.match = q.col_text(14);
    s.state = q.col_text(15);
    s.battery = q.col_text(16);
    s.key = q.col_text(17);
    s.latitude = q.col_text(18);
    s.longitude = q.col_text(19);
    s.source = q.col_text(20);
    return s;
}

DeviceAgg device_from_db(const tools::db::Db::Stmt& q) {
    DeviceAgg r;
    r.identity = q.col_text(0);
    r.name = q.col_text(1);
    r.address = q.col_text(2);
    r.vendor = q.col_text(3);
    r.type = q.col_text(4);
    r.best_rssi = q.col_text(5);
    r.best_rssi_num = static_cast<int>(q.col_int(6));
    r.first_seen = q.col_text(7);
    r.first_seen_order = q.col_int(8);
    r.last_seen = q.col_text(9);
    r.last_seen_order = q.col_int(10);
    r.times_seen = static_cast<int>(q.col_int(11));
    r.services = q.col_text(12);
    r.mfg = q.col_text(13);
    r.distance = q.col_text(14);
    r.confidence = q.col_text(15);
    r.match = q.col_text(16);
    r.state = q.col_text(17);
    r.battery = q.col_text(18);
    r.key = q.col_text(19);
    r.latitude = q.col_text(20);
    r.longitude = q.col_text(21);
    r.sources = q.col_text(22);
    return r;
}

void upsert_device(tools::db::Db& db, const DeviceAgg& r) {
    std::string err;
    auto st = db.prepare(
        "INSERT INTO devices(identity,name,address,vendor,type,best_rssi,best_rssi_num,first_seen,"
        "first_order,last_seen,last_order,times_seen,services,mfg,distance,confidence,match,state,battery,"
        "devkey,lat,lon,sources) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,?18,?19,"
        "?20,?21,?22,?23) ON CONFLICT(identity) DO UPDATE SET name=excluded.name,address=excluded.address,"
        "vendor=excluded.vendor,type=excluded.type,best_rssi=excluded.best_rssi,"
        "best_rssi_num=excluded.best_rssi_num,first_seen=excluded.first_seen,first_order=excluded.first_order,"
        "last_seen=excluded.last_seen,last_order=excluded.last_order,times_seen=excluded.times_seen,"
        "services=excluded.services,mfg=excluded.mfg,distance=excluded.distance,confidence=excluded.confidence,"
        "match=excluded.match,state=excluded.state,battery=excluded.battery,devkey=excluded.devkey,"
        "lat=excluded.lat,lon=excluded.lon,sources=excluded.sources;",
        err);
    if (!st.valid()) return;
    st.bind(1, r.identity);
    st.bind(2, r.name);
    st.bind(3, r.address);
    st.bind(4, r.vendor);
    st.bind(5, r.type);
    st.bind(6, r.best_rssi);
    st.bind(7, static_cast<std::int64_t>(r.best_rssi_num));
    st.bind(8, r.first_seen);
    st.bind(9, r.first_seen_order);
    st.bind(10, r.last_seen);
    st.bind(11, r.last_seen_order);
    st.bind(12, static_cast<std::int64_t>(r.times_seen));
    st.bind(13, r.services);
    st.bind(14, r.mfg);
    st.bind(15, r.distance);
    st.bind(16, r.confidence);
    st.bind(17, r.match);
    st.bind(18, r.state);
    st.bind(19, r.battery);
    st.bind(20, r.key);
    st.bind(21, r.latitude);
    st.bind(22, r.longitude);
    st.bind(23, r.sources);
    st.step();
}

void recompute_device(tools::db::Db& db, const std::string& identity) {
    std::string err;
    auto q = db.prepare("SELECT * FROM device_sightings WHERE identity=?1;", err);
    if (!q.valid()) return;
    q.bind(1, identity);
    std::vector<DeviceSighting> sl;
    while (q.step()) sl.push_back(device_sighting_from_db(q));
    if (sl.empty()) return;
    upsert_device(db, device_row_from_sightings(identity, std::move(sl)));
}

void ingest_devices() {
    tools::db::Db& db = captures_db();
    if (!db.is_open()) return;
    tools::oui::ensure_loaded();
    std::string err;
    std::unordered_map<std::string, std::int64_t> done;
    {
        auto q = db.prepare("SELECT file,mtime_ns FROM imported_dev;", err);
        while (q.valid() && q.step()) done[q.col_text(0)] = q.col_int(1);
    }
    for (const auto& f : list_device_files()) {
        const std::string key = f.path.string();
        const auto it = done.find(key);
        if (it != done.end() && it->second >= f.mtime_ns) continue;
        std::vector<DeviceSighting> sl;
        parse_device_file(f, sl);
        db.exec("BEGIN;", err);
        {
            auto del = db.prepare("DELETE FROM device_sightings WHERE file=?1;", err);
            if (del.valid()) {
                del.bind(1, key);
                del.step();
            }
        }
        std::unordered_set<std::string> ids;
        {
            auto ins = db.prepare(
                "INSERT INTO device_sightings(file,identity,name,address,vendor,type,rssi,rssi_num,seen,"
                "seen_order,services,mfg,distance,confidence,match,state,battery,devkey,lat,lon,source) "
                "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,?18,?19,?20,?21);",
                err);
            if (ins.valid()) {
                for (const auto& s : sl) {
                    const std::string id = network_identity(s.address, s.name);
                    if (id.empty()) continue;
                    ids.insert(id);
                    ins.reset();
                    ins.bind(1, key);
                    ins.bind(2, id);
                    ins.bind(3, s.name);
                    ins.bind(4, s.address);
                    ins.bind(5, s.vendor);
                    ins.bind(6, s.type);
                    ins.bind(7, s.rssi);
                    ins.bind(8, static_cast<std::int64_t>(s.rssi_num));
                    ins.bind(9, s.seen);
                    ins.bind(10, s.seen_order);
                    ins.bind(11, s.services);
                    ins.bind(12, s.mfg);
                    ins.bind(13, s.distance);
                    ins.bind(14, s.confidence);
                    ins.bind(15, s.match);
                    ins.bind(16, s.state);
                    ins.bind(17, s.battery);
                    ins.bind(18, s.key);
                    ins.bind(19, s.latitude);
                    ins.bind(20, s.longitude);
                    ins.bind(21, s.source);
                    ins.step();
                }
            }
        }
        {
            auto up = db.prepare("INSERT INTO imported_dev(file,mtime_ns) VALUES(?1,?2) "
                                 "ON CONFLICT(file) DO UPDATE SET mtime_ns=excluded.mtime_ns;",
                                 err);
            if (up.valid()) {
                up.bind(1, key);
                up.bind(2, f.mtime_ns);
                up.step();
            }
        }
        db.exec("COMMIT;", err);
        for (const auto& id : ids) recompute_device(db, id);
    }
}

std::int64_t count_devices() {
    tools::db::Db& db = captures_db();
    std::string err;
    auto c = db.prepare("SELECT COUNT(*) FROM devices;", err);
    return (c.valid() && c.step()) ? c.col_int(0) : 0;
}

} // namespace

SheetBuild build_discovered_devices_sheet() {
    ingest_devices();
    SheetBuild build;
    build.total_rows = static_cast<size_t>(count_devices());
    tools::db::Db& db = captures_db();
    std::string err;
    std::vector<DeviceAgg> rows;
    auto q = db.prepare("SELECT " + std::string(kDevCols) + " FROM devices ORDER BY last_order DESC LIMIT ?1;",
                        err);
    if (q.valid()) {
        q.bind(1, static_cast<std::int64_t>(kMaxSheetRows));
        while (q.step()) rows.push_back(device_from_db(q));
    }
    build.shown_rows = rows.size();
    if (build.total_rows > build.shown_rows) {
        build.status_note = "showing " + std::to_string(build.shown_rows) + " of " +
                            std::to_string(build.total_rows);
    }
    std::vector<std::vector<std::string>> data;
    data.reserve(rows.size());
    for (const auto& r : rows) data.push_back(device_to_cells(r));
    build.bytes = tools::write_csv_table(devices_header(), data);
    return build;
}

std::vector<DeviceRow> load_discovered_device_rows() {
    ingest_devices();
    tools::db::Db& db = captures_db();
    std::string err;
    std::vector<DeviceAgg> aggs;
    auto q = db.prepare("SELECT " + std::string(kDevCols) + " FROM devices;", err);
    if (q.valid())
        while (q.step()) aggs.push_back(device_from_db(q));
    std::vector<DeviceRow> out;
    out.reserve(aggs.size());
    for (const auto& a : aggs) {
        DeviceRow r;
        r.identity = a.identity;
        r.name = a.name;
        r.address = a.address;
        r.vendor = a.vendor;
        r.type = a.type;
        r.best_rssi = a.best_rssi;
        r.services = a.services;
        r.mfg = a.mfg;
        r.latitude = a.latitude;
        r.longitude = a.longitude;
        out.push_back(std::move(r));
    }
    return out;
}

std::pair<std::string, int> oui_vendor_guess(const std::string& mac) {
    tools::oui::ensure_loaded();
    const auto m = tools::oui::lookup(mac);
    if (!m.found) return {{}, 0};
    int conf = 40;
    if (m.bit_length >= 36) conf = 95;
    else if (m.bit_length >= 28) conf = 85;
    else if (m.bit_length >= 24) conf = 70;
    else if (m.bit_length >= 12) conf = 50;
    return {m.vendor, conf};
}

namespace {

void append_shown(DetailFields& out, const char* label, const std::string& value) {
    out.push_back({label, value.empty() ? std::string("—") : value});
}

void append_sources(DetailFields& out, const std::string& sources_csv,
                    const std::vector<std::string>& source_list) {
    std::vector<std::string> files = source_list;
    if (files.empty() && !sources_csv.empty()) {
        std::string cur;
        for (char c : sources_csv) {
            if (c == ',') {
                if (!cur.empty()) files.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
        if (!cur.empty()) files.push_back(cur);
    }
    append_shown(out, "Files", std::to_string(files.size()));
    for (size_t i = 0; i < files.size(); ++i) {
        out.push_back({"File " + std::to_string(i + 1), files[i].empty() ? std::string("—") : files[i]});
    }
}

DetailFields fields_from_network(const NetworkRow& row) {
    DetailFields out;
    append_shown(out, "SSID", row.ssid);
    append_shown(out, "BSSID", row.bssid);
    auto oui = oui_vendor_guess(row.bssid);
    const std::string vendor = !row.vendor.empty() ? row.vendor : oui.first;
    append_shown(out, "Vendor", vendor);
    if (oui.second > 0 || !vendor.empty()) {
        append_shown(out, "Vendor confidence",
                     oui.second > 0 ? (std::to_string(oui.second) + "%") : "—");
    }
    append_shown(out, "Channel", row.channel);
    append_shown(out, "Frequency", row.frequency);
    append_shown(out, "Security", row.security);
    append_shown(out, "PMF", row.pmf);
    append_shown(out, "Hidden", row.hidden);
    append_shown(out, "Best RSSI", row.best_rssi);
    append_shown(out, "First seen", row.first_seen);
    append_shown(out, "Last seen", row.last_seen);
    append_shown(out, "Times seen", std::to_string(row.times_seen));
    append_shown(out, "Latitude", row.latitude);
    append_shown(out, "Longitude", row.longitude);
    append_shown(out, "Profile", row.profile);
    append_shown(out, "Connected", row.connected);
    std::vector<std::string> files;
    for (const auto& s : row.sightings) {
        if (s.source.empty()) continue;
        if (std::find(files.begin(), files.end(), s.source) == files.end()) files.push_back(s.source);
    }
    append_sources(out, row.sources, files);
    return out;
}

DetailFields fields_from_device(const DeviceAgg& row) {
    DetailFields out;
    append_shown(out, "Name", row.name);
    append_shown(out, "Address", row.address);
    auto oui = oui_vendor_guess(row.address);
    const std::string vendor = !row.vendor.empty() ? row.vendor : oui.first;
    append_shown(out, "Vendor", vendor);
    const std::string conf =
        !row.confidence.empty() ? row.confidence
                                : (oui.second > 0 ? (std::to_string(oui.second) + "%") : std::string());
    append_shown(out, "Vendor confidence", conf);
    append_shown(out, "Type", row.type);
    append_shown(out, "Best RSSI", row.best_rssi);
    append_shown(out, "First seen", row.first_seen);
    append_shown(out, "Last seen", row.last_seen);
    append_shown(out, "Times seen", std::to_string(row.times_seen));
    append_shown(out, "Services", row.services);
    append_shown(out, "Mfg", row.mfg);
    append_shown(out, "Est. distance", row.distance);
    append_shown(out, "Match", row.match);
    append_shown(out, "State", row.state);
    append_shown(out, "Battery", row.battery);
    append_shown(out, "Key", row.key);
    append_shown(out, "Latitude", row.latitude);
    append_shown(out, "Longitude", row.longitude);
    std::vector<std::string> files;
    for (const auto& s : row.sightings) {
        if (s.source.empty()) continue;
        if (std::find(files.begin(), files.end(), s.source) == files.end()) files.push_back(s.source);
    }
    append_sources(out, row.sources, files);
    return out;
}

} // namespace

DetailFields network_detail_fields(const std::string& identity) {
    if (identity.empty()) return {{"Status", "not found"}};
    ingest_captures();
    tools::db::Db& db = captures_db();
    std::string err;
    // Arg may be the stored identity, a colon-BSSID (normalize to hex), or an SSID.
    const std::string hex = only_hex_upper(identity);
    auto q = db.prepare("SELECT " + std::string(kNetCols) +
                            " FROM networks WHERE identity=?1 OR identity=?2 OR ssid=?1 LIMIT 1;",
                        err);
    if (q.valid()) {
        q.bind(1, identity);
        q.bind(2, hex.empty() ? identity : hex);
        if (q.step()) {
            std::vector<NetworkRow> row{network_from_db(q)};
            attach_profiles(row);
            return fields_from_network(row.front());
        }
    }
    return {{"Status", "not found"}, {"Identity", identity}};
}

DetailFields device_detail_fields(const std::string& identity) {
    if (identity.empty()) return {{"Status", "not found"}};
    ingest_devices();
    tools::db::Db& db = captures_db();
    std::string err;
    const std::string hex = only_hex_upper(identity);
    auto q = db.prepare("SELECT " + std::string(kDevCols) +
                            " FROM devices WHERE identity=?1 OR identity=?2 OR name=?1 LIMIT 1;",
                        err);
    if (q.valid()) {
        q.bind(1, identity);
        q.bind(2, hex.empty() ? identity : hex);
        if (q.step()) return fields_from_device(device_from_db(q));
    }
    return {{"Status", "not found"}, {"Identity", identity}};
}

DetailFields my_network_detail_fields(const std::string& ssid_or_identity) {
    if (ssid_or_identity.empty()) return {{"Status", "not found"}};
    bool nmcli_ok = true;
    const auto rows = load_my_network_rows(nmcli_ok);
    (void)nmcli_ok;
    const std::string hex = only_hex_upper(ssid_or_identity);
    for (const auto& row : rows) {
        if (row.ssid == ssid_or_identity || row.identity == ssid_or_identity ||
            (!hex.empty() && only_hex_upper(row.bssid) == hex)) {
            return fields_from_network(row);
        }
    }
    return network_detail_fields(ssid_or_identity);
}

} // namespace app::netlib
