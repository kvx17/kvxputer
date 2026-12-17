#include "uhf_store.h"

#define JSMN_STATIC
#include "third_party/jsmn/jsmn.h"

#include "json_scan.h"
#include "user_paths.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace tools {
namespace uhf {
namespace {

namespace fs = std::filesystem;

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && s[i] == ' ') ++i;
    return s.substr(i);
}

std::string csv_escape(const std::string& s) {
    bool need = s.find_first_of(",\"\n") != std::string::npos;
    if (!need) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\"\"";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}

} // namespace

std::string config_dir_uhf() {
    const fs::path p = fs::path(tools::config_dir()) / "uhf";
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.string();
}

std::string data_dir_uhf() {
    return tools::data_dir("uhf");
}

Settings load_settings() {
    Settings s;
    const fs::path path = fs::path(config_dir_uhf()) / "settings.txt";
    std::ifstream in(path);
    if (!in) return s;
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = trim(line.substr(0, eq));
        const std::string v = trim(line.substr(eq + 1));
        if (k == "region") s.region = static_cast<uint8_t>(std::stoi(v));
        else if (k == "power_dbm") s.power_dbm = std::stoi(v);
        else if (k == "beep") s.beep = (v != "0");
        else if (k == "scan_timeout_s") s.scan_timeout_s = std::stoi(v);
        else if (k == "low_bat_pct") s.low_bat_pct = std::stoi(v);
        else if (k == "advanced") s.advanced = (v != "0");
        else if (k == "idle_min") s.idle_min = std::stoi(v);
        else if (k == "uart") s.uart = v;
        else if (k == "last_epc") s.last_epc = v;
        else if (k == "locate_power_step") s.locate_power_step = (v != "0");
        else if (k == "session") s.session = static_cast<uint8_t>(std::stoi(v));
        else if (k == "target") s.target = static_cast<uint8_t>(std::stoi(v));
        else if (k == "q") s.q = static_cast<uint8_t>(std::stoi(v));
        else if (k == "hopping") s.hopping = (v != "0");
    }
    return s;
}

void save_settings(const Settings& s) {
    const fs::path path = fs::path(config_dir_uhf()) / "settings.txt";
    std::ofstream out(path, std::ios::trunc);
    if (!out) return;
    out << "region=" << static_cast<int>(s.region) << "\n";
    out << "power_dbm=" << s.power_dbm << "\n";
    out << "beep=" << (s.beep ? 1 : 0) << "\n";
    out << "scan_timeout_s=" << s.scan_timeout_s << "\n";
    out << "low_bat_pct=" << s.low_bat_pct << "\n";
    out << "advanced=" << (s.advanced ? 1 : 0) << "\n";
    out << "idle_min=" << s.idle_min << "\n";
    out << "uart=" << s.uart << "\n";
    out << "last_epc=" << s.last_epc << "\n";
    out << "locate_power_step=" << (s.locate_power_step ? 1 : 0) << "\n";
    out << "session=" << static_cast<int>(s.session) << "\n";
    out << "target=" << static_cast<int>(s.target) << "\n";
    out << "q=" << static_cast<int>(s.q) << "\n";
    out << "hopping=" << (s.hopping ? 1 : 0) << "\n";
}

static std::string library_path() {
    return (fs::path(data_dir_uhf()) / "library.json").string();
}

std::vector<LibraryTag> load_library() {
    std::vector<LibraryTag> tags;
    std::ifstream in(library_path());
    if (!in) return tags;
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string js = ss.str();
    if (js.empty()) return tags;

    jsmn_parser p;
    jsmn_init(&p);
    std::vector<jsmntok_t> tok(256);
    int n = jsmn_parse(&p, js.c_str(), js.size(), tok.data(), static_cast<unsigned>(tok.size()));
    if (n == JSMN_ERROR_NOMEM) {
        tok.resize(2048);
        jsmn_init(&p);
        n = jsmn_parse(&p, js.c_str(), js.size(), tok.data(), static_cast<unsigned>(tok.size()));
    }
    if (n < 1 || tok[0].type != JSMN_ARRAY) return tags;

    int i = 1;
    for (int m = 0; m < tok[0].size && i < n; ++m) {
        if (tok[i].type != JSMN_OBJECT) {
            i = json::tok_end(tok.data(), i);
            continue;
        }
        LibraryTag t;
        const int epc = json::obj_get(js.c_str(), tok.data(), i, "epc");
        const int name = json::obj_get(js.c_str(), tok.data(), i, "name");
        const int notes = json::obj_get(js.c_str(), tok.data(), i, "notes");
        const int cat = json::obj_get(js.c_str(), tok.data(), i, "category");
        const int tid = json::obj_get(js.c_str(), tok.data(), i, "tid");
        const int watch = json::obj_get(js.c_str(), tok.data(), i, "watch");
        const int seen = json::obj_get(js.c_str(), tok.data(), i, "last_seen_unix");
        const int lat = json::obj_get(js.c_str(), tok.data(), i, "lat");
        const int lon = json::obj_get(js.c_str(), tok.data(), i, "lon");
        t.epc = json::tok_str(js.c_str(), tok.data(), epc);
        t.name = json::tok_str(js.c_str(), tok.data(), name);
        t.notes = json::tok_str(js.c_str(), tok.data(), notes);
        t.category = json::tok_str(js.c_str(), tok.data(), cat);
        t.tid = json::tok_str(js.c_str(), tok.data(), tid);
        if (watch >= 0 && tok[watch].type == JSMN_PRIMITIVE)
            t.watch = (js[tok[watch].start] == 't' || js[tok[watch].start] == '1');
        if (seen >= 0) t.last_seen_unix = static_cast<int64_t>(json::tok_num(js.c_str(), tok.data(), seen));
        if (lat >= 0 && lon >= 0) {
            t.lat = json::tok_num(js.c_str(), tok.data(), lat);
            t.lon = json::tok_num(js.c_str(), tok.data(), lon);
            t.has_fix = true;
        }
        if (!t.epc.empty()) tags.push_back(std::move(t));
        i = json::tok_end(tok.data(), i);
    }
    return tags;
}

bool save_library(const std::vector<LibraryTag>& tags) {
    std::ofstream out(library_path(), std::ios::trunc);
    if (!out) return false;
    out << "[\n";
    for (size_t i = 0; i < tags.size(); ++i) {
        const auto& t = tags[i];
        out << "  {\"epc\":\"" << json::escape(t.epc) << "\"";
        out << ",\"name\":\"" << json::escape(t.name) << "\"";
        out << ",\"notes\":\"" << json::escape(t.notes) << "\"";
        out << ",\"category\":\"" << json::escape(t.category) << "\"";
        out << ",\"tid\":\"" << json::escape(t.tid) << "\"";
        out << ",\"watch\":" << (t.watch ? "true" : "false");
        out << ",\"last_seen_unix\":" << t.last_seen_unix;
        if (t.has_fix) {
            out << ",\"lat\":" << t.lat << ",\"lon\":" << t.lon;
        }
        out << "}" << (i + 1 < tags.size() ? "," : "") << "\n";
    }
    out << "]\n";
    return true;
}

LibraryTag* find_library(std::vector<LibraryTag>& tags, const std::string& epc_hex) {
    for (auto& t : tags) {
        if (t.epc == epc_hex) return &t;
    }
    return nullptr;
}

const LibraryTag* find_library(const std::vector<LibraryTag>& tags, const std::string& epc_hex) {
    for (const auto& t : tags) {
        if (t.epc == epc_hex) return &t;
    }
    return nullptr;
}

void upsert_library(std::vector<LibraryTag>& tags, LibraryTag row) {
    if (auto* p = find_library(tags, row.epc)) {
        if (!row.name.empty()) p->name = row.name;
        if (!row.notes.empty()) p->notes = row.notes;
        if (!row.category.empty()) p->category = row.category;
        if (!row.tid.empty()) p->tid = row.tid;
        p->watch = row.watch;
        if (row.last_seen_unix) p->last_seen_unix = row.last_seen_unix;
        if (row.has_fix) {
            p->lat = row.lat;
            p->lon = row.lon;
            p->has_fix = true;
        }
        return;
    }
    tags.push_back(std::move(row));
}

bool export_library_json(const std::vector<LibraryTag>& tags, const std::string& path, std::string& error) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        error = "write failed";
        return false;
    }
    // Reuse save format
    out << "[\n";
    for (size_t i = 0; i < tags.size(); ++i) {
        const auto& t = tags[i];
        out << "  {\"epc\":\"" << json::escape(t.epc) << "\",\"name\":\"" << json::escape(t.name)
            << "\",\"notes\":\"" << json::escape(t.notes) << "\",\"category\":\"" << json::escape(t.category)
            << "\",\"tid\":\"" << json::escape(t.tid) << "\",\"watch\":" << (t.watch ? "true" : "false")
            << ",\"last_seen_unix\":" << t.last_seen_unix;
        if (t.has_fix) out << ",\"lat\":" << t.lat << ",\"lon\":" << t.lon;
        out << "}" << (i + 1 < tags.size() ? "," : "") << "\n";
    }
    out << "]\n";
    return true;
}

bool export_library_csv(const std::vector<LibraryTag>& tags, const std::string& path, std::string& error) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        error = "write failed";
        return false;
    }
    out << "epc,name,notes,category,tid,watch,last_seen_unix,lat,lon\n";
    for (const auto& t : tags) {
        out << csv_escape(t.epc) << "," << csv_escape(t.name) << "," << csv_escape(t.notes) << ","
            << csv_escape(t.category) << "," << csv_escape(t.tid) << "," << (t.watch ? 1 : 0) << ","
            << t.last_seen_unix << "," << (t.has_fix ? std::to_string(t.lat) : "") << ","
            << (t.has_fix ? std::to_string(t.lon) : "") << "\n";
    }
    return true;
}

bool import_library_json(std::vector<LibraryTag>& tags, const std::string& path, std::string& error) {
    std::ifstream in(path);
    if (!in) {
        error = "open failed";
        return false;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string js = ss.str();
    jsmn_parser p;
    jsmn_init(&p);
    std::vector<jsmntok_t> tok(512);
    int n = jsmn_parse(&p, js.c_str(), js.size(), tok.data(), static_cast<unsigned>(tok.size()));
    if (n == JSMN_ERROR_NOMEM) {
        tok.resize(4096);
        jsmn_init(&p);
        n = jsmn_parse(&p, js.c_str(), js.size(), tok.data(), static_cast<unsigned>(tok.size()));
    }
    if (n < 1 || tok[0].type != JSMN_ARRAY) {
        error = "bad json";
        return false;
    }
    int i = 1;
    for (int m = 0; m < tok[0].size && i < n; ++m) {
        if (tok[i].type != JSMN_OBJECT) {
            i = json::tok_end(tok.data(), i);
            continue;
        }
        LibraryTag t;
        t.epc = json::tok_str(js.c_str(), tok.data(), json::obj_get(js.c_str(), tok.data(), i, "epc"));
        t.name = json::tok_str(js.c_str(), tok.data(), json::obj_get(js.c_str(), tok.data(), i, "name"));
        t.notes = json::tok_str(js.c_str(), tok.data(), json::obj_get(js.c_str(), tok.data(), i, "notes"));
        t.category = json::tok_str(js.c_str(), tok.data(), json::obj_get(js.c_str(), tok.data(), i, "category"));
        t.tid = json::tok_str(js.c_str(), tok.data(), json::obj_get(js.c_str(), tok.data(), i, "tid"));
        const int watch = json::obj_get(js.c_str(), tok.data(), i, "watch");
        if (watch >= 0 && tok[watch].type == JSMN_PRIMITIVE)
            t.watch = (js[tok[watch].start] == 't' || js[tok[watch].start] == '1');
        if (!t.epc.empty()) upsert_library(tags, std::move(t));
        i = json::tok_end(tok.data(), i);
    }
    save_library(tags);
    return true;
}

bool import_library_csv(std::vector<LibraryTag>& tags, const std::string& path, std::string& error) {
    std::ifstream in(path);
    if (!in) {
        error = "open failed";
        return false;
    }
    std::string line;
    if (!std::getline(in, line)) {
        error = "empty";
        return false;
    }
    while (std::getline(in, line)) {
        // Simple CSV: no nested quotes for MVP — epc,name,notes,category,tid,watch,...
        std::vector<std::string> cols;
        std::string cur;
        bool in_q = false;
        for (size_t i = 0; i < line.size(); ++i) {
            char c = line[i];
            if (in_q) {
                if (c == '"' && i + 1 < line.size() && line[i + 1] == '"') {
                    cur.push_back('"');
                    ++i;
                } else if (c == '"') {
                    in_q = false;
                } else {
                    cur.push_back(c);
                }
            } else if (c == '"') {
                in_q = true;
            } else if (c == ',') {
                cols.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
        cols.push_back(cur);
        if (cols.empty() || cols[0].empty()) continue;
        LibraryTag t;
        t.epc = cols[0];
        if (cols.size() > 1) t.name = cols[1];
        if (cols.size() > 2) t.notes = cols[2];
        if (cols.size() > 3) t.category = cols[3];
        if (cols.size() > 4) t.tid = cols[4];
        if (cols.size() > 5) t.watch = (cols[5] == "1" || cols[5] == "true");
        if (cols.size() > 6 && !cols[6].empty()) t.last_seen_unix = std::stoll(cols[6]);
        if (cols.size() > 8 && !cols[7].empty() && !cols[8].empty()) {
            t.lat = std::stod(cols[7]);
            t.lon = std::stod(cols[8]);
            t.has_fix = true;
        }
        upsert_library(tags, std::move(t));
    }
    save_library(tags);
    return true;
}

std::string save_session_csv(const std::vector<SessionRow>& rows, std::string& error) {
    const fs::path dir = fs::path(data_dir_uhf()) / "sessions";
    std::error_code ec;
    fs::create_directories(dir, ec);
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_r(&tt, &tm);
    char name[64];
    std::snprintf(name, sizeof(name), "%04d%02d%02d-%02d%02d%02d.csv", tm.tm_year + 1900, tm.tm_mon + 1,
                  tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    const fs::path path = dir / name;
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        error = "write failed";
        return {};
    }
    out << "epc,pc,rssi,count,first_unix,last_unix,lat,lon\n";
    for (const auto& r : rows) {
        out << r.epc << "," << std::hex << r.pc << std::dec << "," << r.rssi << "," << r.count << ","
            << r.first_unix << "," << r.last_unix << ",";
        if (r.has_fix) out << r.lat << "," << r.lon;
        else out << ",";
        out << "\n";
    }
    return path.string();
}

void append_lockkill_log(const std::string& action, const std::string& epc_hex, const std::string& result) {
    const fs::path dir = fs::path(data_dir_uhf()) / "logs";
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::ofstream out(dir / "lockkill.log", std::ios::app);
    if (!out) return;
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    out << tt << " " << action << " " << epc_hex << " " << result << "\n";
}

bool read_last_fix(double& lat, double& lon, int64_t& unix_ts, int max_age_s) {
    const fs::path path = fs::path(tools::config_dir()) / "map" / "last_fix.txt";
    std::ifstream in(path);
    if (!in) return false;
    if (!(in >> lat >> lon >> unix_ts)) return false;
    const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    if (max_age_s > 0 && (now - unix_ts) > max_age_s) return false;
    return true;
}

} // namespace uhf
} // namespace tools
