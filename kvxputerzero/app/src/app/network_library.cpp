#include "network_library.h"

#include "csv_util.h"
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

void load_analyzer(std::vector<Sighting>& out) {
    const fs::path dir = tools::data_dir("wifi-analyzer");
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    for (const auto& ent : fs::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!ent.is_regular_file(ec)) continue;
        const auto name = ent.path().filename().string();
        if (name.rfind("wifi.analyzer-", 0) != 0) continue;
        if (name.size() < 4 || lower(name.substr(name.size() - 4)) != ".csv") continue;
        const std::string data = read_file(ent.path());
        if (data.empty()) continue;
        const std::string slice = slice_from_header(data, "section,ssid,bssid,ch,rssi,auth,hidden");
        if (slice.empty()) continue;
        auto table = tools::parse_csv_table(slice, 64, 100000);
        const auto idx = header_index(table.header);
        const std::int64_t mtime = file_mtime_ns(ent.path());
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
            push_sighting(out, std::move(s), ent.path(), mtime);
        }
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

void load_wigle(std::vector<Sighting>& out) {
    const fs::path dir = captures_dir();
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    for (const auto& ent : fs::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!ent.is_regular_file(ec)) continue;
        const auto name = ent.path().filename().string();
        if (name.rfind("wd_", 0) != 0) continue;
        if (name.size() < 4 || lower(name.substr(name.size() - 4)) != ".csv") continue;
        if (lower(name) == "stats.csv") continue;
        const std::string data = read_file(ent.path());
        if (data.empty()) continue;
        const std::string slice = slice_from_header(data, "MAC,SSID");
        if (slice.empty()) continue;
        auto table = tools::parse_csv_table(slice, 64, 100000);
        const auto idx = header_index(table.header);
        const std::int64_t mtime = file_mtime_ns(ent.path());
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
            push_sighting(out, std::move(s), ent.path(), mtime);
        }
    }
}

void load_recon(std::vector<Sighting>& out) {
    const fs::path dir = fs::path(tools::data_dir("recon")) / "scans";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    for (const auto& ent : fs::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!ent.is_regular_file(ec)) continue;
        const auto name = ent.path().filename().string();
        if (name.rfind("recon_", 0) != 0) continue;
        if (name.size() < 4 || lower(name.substr(name.size() - 4)) != ".csv") continue;
        const std::string data = read_file(ent.path());
        if (data.empty()) continue;
        auto table = tools::parse_csv_table(data, 64, 100000);
        const auto idx = header_index(table.header);
        const std::int64_t mtime = file_mtime_ns(ent.path());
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
            push_sighting(out, std::move(s), ent.path(), mtime);
        }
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

SheetBuild sheet_from_rows(std::vector<NetworkRow> rows, bool attach_nm) {
    SheetBuild build;
    if (attach_nm) attach_profiles(rows);
    trim_newest(rows, kMaxSheetRows, build);
    std::vector<std::vector<std::string>> data;
    data.reserve(rows.size());
    for (const auto& r : rows) data.push_back(to_cells(r));
    build.bytes = tools::write_csv_table(discovered_header(), data);
    return build;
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

} // namespace

std::string network_identity(const std::string& bssid, const std::string& ssid) {
    const std::string hex = only_hex_upper(bssid);
    if (!hex.empty()) return hex;
    return ssid;
}

std::vector<Sighting> load_all_sightings() {
    tools::oui::ensure_loaded();
    std::vector<Sighting> out;
    load_analyzer(out);
    load_wigle(out);
    load_recon(out);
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
    return sheet_from_rows(merge_by_identity(load_all_sightings()), true);
}

std::vector<NetworkRow> load_my_network_rows(bool& nmcli_ok) {
    const auto profiles = platform::wifi_saved_profiles();
    nmcli_ok = profiles.nmcli_ok;
    const auto link = platform::wifi_active_link();
    const bool active_ok = link.associated && lower(link.mode) != "ap" && !link.ssid.empty();

    auto all = load_all_sightings();
    std::unordered_map<std::string, std::vector<Sighting>> by_ssid;
    for (const auto& s : all) {
        if (s.ssid.empty()) continue;
        by_ssid[s.ssid].push_back(s);
    }

    std::vector<NetworkRow> rows;
    std::unordered_set<std::string> seen_ssid;

    auto add_ssid = [&](const std::string& ssid, const std::string& profile_name,
                        const std::string& profile_bssid) {
        if (ssid.empty() || !seen_ssid.insert(ssid).second) return;
        std::vector<Sighting> attached;
        const std::string active_bssid =
            (active_ok && link.ssid == ssid) ? link.bssid : std::string{};
        if (const auto it = by_ssid.find(ssid); it != by_ssid.end()) {
            for (const auto& s : it->second) {
                if (!bssid_compatible(profile_bssid, active_bssid, s.bssid)) continue;
                attached.push_back(s);
            }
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
        for (const auto& kv : by_ssid) add_ssid(kv.first, {}, {});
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

    std::vector<Sighting> attached;
    for (const auto& s : load_all_sightings()) {
        if (s.ssid != ssid) continue;
        if (!bssid_compatible(profile_bssid, active_bssid, s.bssid)) continue;
        attached.push_back(s);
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

void load_wigle_ble(std::vector<DeviceSighting>& out) {
    const fs::path dir = captures_dir();
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    for (const auto& ent : fs::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!ent.is_regular_file(ec)) continue;
        const auto name = ent.path().filename().string();
        if (name.rfind("wd_", 0) != 0) continue;
        if (name.size() < 4 || lower(name.substr(name.size() - 4)) != ".csv") continue;
        if (lower(name) == "stats.csv") continue;
        const std::string data = read_file(ent.path());
        if (data.empty()) continue;
        const std::string slice = slice_from_header(data, "MAC,SSID");
        if (slice.empty()) continue;
        auto table = tools::parse_csv_table(slice, 64, 100000);
        const auto idx = header_index(table.header);
        const std::int64_t mtime = file_mtime_ns(ent.path());
        for (const auto& row : table.rows) {
            const std::string type = col(row, idx, "Type");
            if (lower(type) != "ble") continue;
            DeviceSighting s;
            s.address = col(row, idx, "MAC");
            s.name = clean_ble_name(col(row, idx, "SSID"));
            s.type = "BLE";
            s.seen = col(row, idx, "FirstSeen");
            s.rssi = col(row, idx, "RSSI");
            s.mfg = col(row, idx, "MfgrId");
            s.latitude = col(row, idx, "CurrentLatitude");
            s.longitude = col(row, idx, "CurrentLongitude");
            s.vendor = vendor_for({}, s.address);
            push_device(out, std::move(s), ent.path(), mtime);
        }
    }
}

void load_recon_ble(std::vector<DeviceSighting>& out) {
    const fs::path dir = fs::path(tools::data_dir("recon")) / "scans";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    for (const auto& ent : fs::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!ent.is_regular_file(ec)) continue;
        const auto name = ent.path().filename().string();
        if (name.rfind("recon_", 0) != 0) continue;
        if (name.size() < 4 || lower(name.substr(name.size() - 4)) != ".csv") continue;
        const std::string data = read_file(ent.path());
        if (data.empty()) continue;
        auto table = tools::parse_csv_table(data, 64, 100000);
        const auto idx = header_index(table.header);
        const std::int64_t mtime = file_mtime_ns(ent.path());
        for (const auto& row : table.rows) {
            const std::string radio = col(row, idx, "Radio");
            if (lower(radio) != "ble") continue;
            DeviceSighting s;
            s.name = clean_ble_name(col(row, idx, "Name"));
            s.address = col(row, idx, "Address");
            s.vendor = vendor_for(col(row, idx, "Vendor"), s.address);
            // Prefer Device badge (AIRTAG) over Type label ("Apple Find My / AirTag").
            s.type = col(row, idx, "Device");
            if (s.type.empty()) s.type = col(row, idx, "Type");
            if (s.type.empty()) s.type = "BLE";
            s.rssi = col(row, idx, "RSSI");
            s.services = col(row, idx, "Services");
            s.mfg = col(row, idx, "Mfg");
            s.confidence = col(row, idx, "Confidence");
            s.latitude = col(row, idx, "Latitude");
            s.longitude = col(row, idx, "Longitude");
            push_device(out, std::move(s), ent.path(), mtime);
        }
    }
}

void load_ble_tool_scans(std::vector<DeviceSighting>& out) {
    static const char* kSlugs[] = {"ble-scan", "ble-hunter", "ble-sniffer", "ble-flipper",
                                   "ble-airtag", "ble-skimmer", "ble-drone"};
    for (const char* slug : kSlugs) {
        const fs::path dir = fs::path(tools::data_dir(slug)) / "scans";
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) continue;
        const std::string prefix = std::string(slug) + "_";
        for (const auto& ent : fs::directory_iterator(dir, ec)) {
            if (ec) break;
            if (!ent.is_regular_file(ec)) continue;
            const auto name = ent.path().filename().string();
            if (name.rfind(prefix, 0) != 0) continue;
            if (name.size() < 4 || lower(name.substr(name.size() - 4)) != ".csv") continue;
            const std::string data = read_file(ent.path());
            if (data.empty()) continue;
            auto table = tools::parse_csv_table(data, 64, 100000);
            const auto idx = header_index(table.header);
            const std::int64_t mtime = file_mtime_ns(ent.path());
            for (const auto& row : table.rows) {
                DeviceSighting s;
                s.address = col(row, idx, "Address");
                if (s.address.empty()) s.address = col(row, idx, "MAC");
                s.name = clean_ble_name(col(row, idx, "Name"));
                if (s.name.empty()) s.name = clean_ble_name(col(row, idx, "SSID"));
                // Skip empty rows / Wi-Fi leftovers if a mixed file somehow lands here.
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
                push_device(out, std::move(s), ent.path(), mtime);
            }
        }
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

void trim_newest_devices(std::vector<DeviceAgg>& rows, size_t cap, SheetBuild& build) {
    build.total_rows = rows.size();
    if (rows.size() <= cap) {
        build.shown_rows = rows.size();
        return;
    }
    std::stable_sort(rows.begin(), rows.end(), [](const DeviceAgg& a, const DeviceAgg& b) {
        return a.last_seen_order > b.last_seen_order;
    });
    rows.resize(cap);
    build.shown_rows = cap;
    build.status_note = "showing " + std::to_string(cap) + " of " + std::to_string(build.total_rows);
}

std::vector<DeviceSighting> load_all_device_sightings() {
    tools::oui::ensure_loaded();
    std::vector<DeviceSighting> out;
    load_wigle_ble(out);
    load_recon_ble(out);
    load_ble_tool_scans(out);
    return out;
}

std::vector<DeviceAgg> merge_devices_by_address(const std::vector<DeviceSighting>& sightings) {
    std::unordered_map<std::string, std::vector<DeviceSighting>> buckets;
    std::vector<std::string> order;
    for (const auto& s : sightings) {
        const std::string id = network_identity(s.address, s.name);
        if (id.empty()) continue;
        if (buckets.find(id) == buckets.end()) order.push_back(id);
        buckets[id].push_back(s);
    }
    std::vector<DeviceAgg> rows;
    rows.reserve(order.size());
    for (const auto& id : order) rows.push_back(device_row_from_sightings(id, std::move(buckets[id])));
    return rows;
}

} // namespace

SheetBuild build_discovered_devices_sheet() {
    auto rows = merge_devices_by_address(load_all_device_sightings());
    SheetBuild build;
    trim_newest_devices(rows, kMaxSheetRows, build);
    std::vector<std::vector<std::string>> data;
    data.reserve(rows.size());
    for (const auto& r : rows) data.push_back(device_to_cells(r));
    build.bytes = tools::write_csv_table(devices_header(), data);
    return build;
}

std::vector<DeviceRow> load_discovered_device_rows() {
    const auto aggs = merge_devices_by_address(load_all_device_sightings());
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
    auto rows = merge_by_identity(load_all_sightings());
    attach_profiles(rows);
    const std::string hex = only_hex_upper(identity);
    for (const auto& row : rows) {
        if (row.identity == identity || (!hex.empty() && only_hex_upper(row.bssid) == hex) ||
            row.ssid == identity) {
            return fields_from_network(row);
        }
    }
    return {{"Status", "not found"}, {"Identity", identity}};
}

DetailFields device_detail_fields(const std::string& identity) {
    if (identity.empty()) return {{"Status", "not found"}};
    const auto rows = merge_devices_by_address(load_all_device_sightings());
    const std::string hex = only_hex_upper(identity);
    for (const auto& row : rows) {
        if (row.identity == identity || (!hex.empty() && only_hex_upper(row.address) == hex) ||
            row.name == identity) {
            return fields_from_device(row);
        }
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
