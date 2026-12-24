#include "cvelib.h"

#include "csv_util.h"
#include "db.h"
#include "i18n.h"
#include "user_paths.h"

#define JSMN_STATIC
#include "third_party/jsmn/jsmn.h"
#include "json_scan.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace tools {
namespace {

std::string raw_or_empty(const char* js, const jsmntok_t* t, int i) {
    if (i < 0) return {};
    if (t[i].type == JSMN_PRIMITIVE && js[t[i].start] == 'n') return {}; // null
    return std::string(js + t[i].start, static_cast<size_t>(t[i].end - t[i].start));
}

std::string join_str_array(const char* js, const jsmntok_t* t, int arr_i) {
    if (arr_i < 0 || t[arr_i].type != JSMN_ARRAY) return {};
    std::string out;
    int j = arr_i + 1;
    for (int m = 0; m < t[arr_i].size; ++m) {
        if (m) out += ", ";
        out += std::string(js + t[j].start, static_cast<size_t>(t[j].end - t[j].start));
        j = json::tok_end(t, j);
    }
    return out;
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string score_str(double cvss) {
    if (cvss < 0) return "";
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%.1f", cvss);
    return buf;
}

std::string disp(const std::string& s) { return s.empty() ? tr("unknown") : s; }

// Shared search predicate: case-insensitive substring over id/vendor/product/name/desc.
bool cve_matches(const CveEntry& c, const std::string& q) {
    if (q.empty()) return true;
    return lower(c.id).find(q) != std::string::npos || lower(c.vendor).find(q) != std::string::npos ||
           lower(c.product).find(q) != std::string::npos || lower(c.name).find(q) != std::string::npos ||
           lower(c.desc).find(q) != std::string::npos;
}

} // namespace

CveData load_cve(const std::string& path, std::string& err) {
    CveData d;
    std::ifstream in(path);
    if (!in) {
        err = "cannot open " + path;
        return d;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    if (text.empty()) {
        err = "empty " + path;
        return d;
    }

    const int tok_cap = static_cast<int>(text.size() / 2) + 64;
    std::vector<jsmntok_t> tokens(static_cast<size_t>(tok_cap));
    jsmn_parser parser;
    jsmn_init(&parser);
    const int n = jsmn_parse(&parser, text.c_str(), text.size(), tokens.data(),
                             static_cast<unsigned>(tokens.size()));
    if (n < 1 || tokens[0].type != JSMN_OBJECT) {
        err = "parse failed";
        return d;
    }

    const char* js = text.c_str();
    const jsmntok_t* t = tokens.data();

    d.version = json::tok_str(js, t, json::obj_get(js, t, 0, "version"));
    d.date = json::tok_str(js, t, json::obj_get(js, t, 0, "date"));
    d.source = json::tok_str(js, t, json::obj_get(js, t, 0, "source"));

    const int arr = json::obj_get(js, t, 0, "items");
    if (arr < 0 || t[arr].type != JSMN_ARRAY) {
        err = "no items array";
        return d;
    }

    d.items.reserve(static_cast<size_t>(t[arr].size));
    int e = arr + 1;
    for (int m = 0; m < t[arr].size; ++m) {
        CveEntry c;
        const int cs = json::obj_get(js, t, e, "cvss");
        c.cvss = (cs < 0 || raw_or_empty(js, t, cs).empty()) ? -1.0 : json::tok_num(js, t, cs);
        c.id = json::tok_str(js, t, json::obj_get(js, t, e, "id"));
        c.severity = json::tok_str(js, t, json::obj_get(js, t, e, "severity"));
        c.vector = json::tok_str(js, t, json::obj_get(js, t, e, "vector"));
        c.cvss_version = json::tok_str(js, t, json::obj_get(js, t, e, "cvss_version"));
        c.vendor = json::tok_str(js, t, json::obj_get(js, t, e, "vendor"));
        c.product = json::tok_str(js, t, json::obj_get(js, t, e, "product"));
        c.name = json::tok_str(js, t, json::obj_get(js, t, e, "name"));
        c.desc = json::tok_str(js, t, json::obj_get(js, t, e, "desc"));
        c.date_added = json::tok_str(js, t, json::obj_get(js, t, e, "date_added"));
        c.ransomware = json::tok_str(js, t, json::obj_get(js, t, e, "ransomware"));
        c.cwes = join_str_array(js, t, json::obj_get(js, t, e, "cwes"));
        d.items.push_back(std::move(c));
        e = json::tok_end(t, e);
    }
    return d;
}

namespace {
std::optional<CveData> g_shared;

std::string shared_pack_path() {
    std::vector<std::string> cands;
    cands.push_back(data_dir("cve") + "/cve_kev.json");  // updater's copy wins
#ifdef APP_SOURCE_ASSETS_ROOT
    cands.push_back(std::string(APP_SOURCE_ASSETS_ROOT) + "/files/cve_kev.json");
#endif
    cands.push_back("assets/files/cve_kev.json");
    cands.push_back("/usr/share/kvxputerzero/files/cve_kev.json");
    for (const auto& p : cands) {
        std::ifstream f(p);
        if (f.good()) return p;
    }
    return cands.back();
}
} // namespace

const CveData& cve_shared() {
    if (!g_shared) {
        std::string err;
        g_shared = load_cve(shared_pack_path(), err);
    }
    return *g_shared;
}

void cve_shared_invalidate() { g_shared.reset(); }

const CveEntry* cve_by_id(const CveData& d, const std::string& id) {
    for (const auto& c : d.items)
        if (c.id == id) return &c;
    return nullptr;
}

// The sheet shows these names translated.
static const std::vector<std::string> kColumns = {"CVE", N_("Score"), N_("Severity"), N_("Product"), N_("Added")};

std::string cve_search_csv(const CveData& d, const std::string& query, int max_rows, int& shown,
                           int& total) {
    const std::string q = lower(query);
    std::vector<const CveEntry*> hits;
    for (const auto& c : d.items)
        if (cve_matches(c, q)) hits.push_back(&c);
    total = static_cast<int>(hits.size());
    // Highest score first, then newest known-exploited.
    std::sort(hits.begin(), hits.end(), [](const CveEntry* a, const CveEntry* b) {
        if (a->cvss != b->cvss) return a->cvss > b->cvss;
        return a->date_added > b->date_added;
    });
    if (max_rows > 0 && static_cast<int>(hits.size()) > max_rows) hits.resize(static_cast<size_t>(max_rows));
    shown = static_cast<int>(hits.size());

    std::vector<std::vector<std::string>> rows;
    rows.reserve(hits.size());
    for (const CveEntry* c : hits)
        rows.push_back({c->id, score_str(c->cvss), c->severity, c->product, c->date_added});
    return write_csv_table(kColumns, rows);
}

int cve_count(const CveData& d, const std::string& query) {
    const std::string q = lower(query);
    int n = 0;
    for (const auto& c : d.items)
        if (cve_matches(c, q)) ++n;
    return n;
}

std::string cve_vendor_token(const std::string& vendor) {
    std::string v = lower(vendor);
    v = v.substr(0, v.find_first_of(",(/"));  // "apple, inc." -> "apple"
    const size_t start = v.find_first_not_of(" \t");
    if (start == std::string::npos) return {};
    const size_t end = v.find_first_of(" \t", start);
    std::string tok = v.substr(start, end == std::string::npos ? std::string::npos : end - start);
    while (!tok.empty() && !std::isalnum(static_cast<unsigned char>(tok.back()))) tok.pop_back();
    if (tok.size() < 3) return {};  // too short to match reliably
    static const char* kGeneric[] = {"the", "inc", "ltd", "llc", "corp", "gmbh",
                                     "unknown", "private", "company"};
    for (const char* g : kGeneric)
        if (tok == g) return {};
    return tok;
}

CveData cve_merge_kev(const std::string& text, const CveData& existing, std::string& err) {
    CveData d;
    if (text.empty()) {
        err = "empty";
        return d;
    }
    const int tok_cap = static_cast<int>(text.size() / 2) + 64;
    std::vector<jsmntok_t> tokens(static_cast<size_t>(tok_cap));
    jsmn_parser parser;
    jsmn_init(&parser);
    const int n = jsmn_parse(&parser, text.c_str(), text.size(), tokens.data(),
                             static_cast<unsigned>(tokens.size()));
    if (n < 1 || tokens[0].type != JSMN_OBJECT) {
        err = "parse failed";
        return d;
    }
    const char* js = text.c_str();
    const jsmntok_t* t = tokens.data();

    d.version = json::tok_str(js, t, json::obj_get(js, t, 0, "catalogVersion"));
    d.date = json::tok_str(js, t, json::obj_get(js, t, 0, "dateReleased"));
    d.source = "CISA KEV (live) + cve.org CVSS (bundled)";

    const int arr = json::obj_get(js, t, 0, "vulnerabilities");
    if (arr < 0 || t[arr].type != JSMN_ARRAY) {
        err = "no vulnerabilities array";
        return d;
    }

    std::unordered_map<std::string, const CveEntry*> by_id;
    for (const auto& c : existing.items) by_id[c.id] = &c;

    d.items.reserve(static_cast<size_t>(t[arr].size));
    int e = arr + 1;
    for (int m = 0; m < t[arr].size; ++m) {
        CveEntry c;
        c.id = json::tok_str(js, t, json::obj_get(js, t, e, "cveID"));
        c.vendor = json::tok_str(js, t, json::obj_get(js, t, e, "vendorProject"));
        c.product = json::tok_str(js, t, json::obj_get(js, t, e, "product"));
        c.name = json::tok_str(js, t, json::obj_get(js, t, e, "vulnerabilityName"));
        c.desc = json::tok_str(js, t, json::obj_get(js, t, e, "shortDescription"));
        c.date_added = json::tok_str(js, t, json::obj_get(js, t, e, "dateAdded"));
        c.ransomware = json::tok_str(js, t, json::obj_get(js, t, e, "knownRansomwareCampaignUse"));
        c.cwes = join_str_array(js, t, json::obj_get(js, t, e, "cwes"));
        const auto it = by_id.find(c.id);
        if (it != by_id.end()) {  // carry CVSS over from the bundled/previous pack
            c.cvss = it->second->cvss;
            c.severity = it->second->severity;
            c.vector = it->second->vector;
            c.cvss_version = it->second->cvss_version;
        } else {
            c.cvss = -1.0;
            c.severity = "KEV";  // new known-exploited entry, not yet scored
        }
        if (!c.id.empty()) d.items.push_back(std::move(c));
        e = json::tok_end(t, e);
    }
    std::sort(d.items.begin(), d.items.end(),
              [](const CveEntry& a, const CveEntry& b) { return a.id < b.id; });
    return d;
}

namespace {
std::string json_esc(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char b[8];
                std::snprintf(b, sizeof(b), "\\u%04x", static_cast<unsigned char>(c));
                o += b;
            } else {
                o += c;  // raw UTF-8 bytes are valid JSON
            }
        }
    }
    return o;
}
} // namespace

bool cve_write_json(const CveData& d, const std::string& path) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f << "{\"version\":\"" << json_esc(d.version) << "\",\"date\":\"" << json_esc(d.date)
      << "\",\"source\":\"" << json_esc(d.source) << "\",\"count\":" << d.items.size() << ",\"items\":[";
    for (size_t i = 0; i < d.items.size(); ++i) {
        const CveEntry& c = d.items[i];
        if (i) f << ",";
        f << "{\"id\":\"" << json_esc(c.id) << "\",\"cvss\":";
        if (c.cvss < 0) {
            f << "null";
        } else {
            char b[8];
            std::snprintf(b, sizeof(b), "%.1f", c.cvss);
            f << b;
        }
        f << ",\"severity\":\"" << json_esc(c.severity) << "\",\"vector\":\"" << json_esc(c.vector)
          << "\",\"cvss_version\":\"" << json_esc(c.cvss_version) << "\",\"vendor\":\"" << json_esc(c.vendor)
          << "\",\"product\":\"" << json_esc(c.product) << "\",\"name\":\"" << json_esc(c.name)
          << "\",\"desc\":\"" << json_esc(c.desc) << "\",\"date_added\":\"" << json_esc(c.date_added)
          << "\",\"ransomware\":\"" << json_esc(c.ransomware) << "\",\"cwes\":[";
        size_t start = 0;
        bool first = true;
        while (start < c.cwes.size()) {  // c.cwes is "CWE-20, CWE-400"
            const size_t comma = c.cwes.find(", ", start);
            const std::string item = c.cwes.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            if (!item.empty()) {
                if (!first) f << ",";
                f << "\"" << json_esc(item) << "\"";
                first = false;
            }
            if (comma == std::string::npos) break;
            start = comma + 2;
        }
        f << "]}";
    }
    f << "]}";
    return static_cast<bool>(f);
}

namespace {
// Pull the best CVSS (v4.0 > v3.1 > v3.0) out of a v5 "metrics" array token.
bool pick_cvss(const char* js, const jsmntok_t* t, int arr, CveEntry& out) {
    if (arr < 0 || t[arr].type != JSMN_ARRAY) return false;
    for (const char* key : {"cvssV4_0", "cvssV3_1", "cvssV3_0"}) {
        int e = arr + 1;
        for (int m = 0; m < t[arr].size; ++m) {
            const int cv = json::obj_get(js, t, e, key);
            if (cv >= 0) {
                const int bs = json::obj_get(js, t, cv, "baseScore");
                if (bs >= 0) {
                    out.cvss = json::tok_num(js, t, bs);
                    out.vector = json::tok_str(js, t, json::obj_get(js, t, cv, "vectorString"));
                    out.severity = json::tok_str(js, t, json::obj_get(js, t, cv, "baseSeverity"));
                    out.cvss_version = json::tok_str(js, t, json::obj_get(js, t, cv, "version"));
                    for (char& c : out.severity) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                    return true;
                }
            }
            e = json::tok_end(t, e);
        }
    }
    return false;
}

std::string first_en(const char* js, const jsmntok_t* t, int arr) {
    if (arr < 0 || t[arr].type != JSMN_ARRAY) return {};
    std::string fallback;
    int e = arr + 1;
    for (int m = 0; m < t[arr].size; ++m) {
        const std::string v = json::tok_str(js, t, json::obj_get(js, t, e, "value"));
        if (json::tok_str(js, t, json::obj_get(js, t, e, "lang")) == "en") return v;
        if (fallback.empty()) fallback = v;
        e = json::tok_end(t, e);
    }
    return fallback;
}
} // namespace

bool cve_is_id(const std::string& s) {
    // CVE-dddd-d+ (case-insensitive prefix)
    if (s.size() < 8) return false;
    std::string p = s.substr(0, 4);
    for (char& c : p) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (p != "CVE-") return false;
    size_t i = 4, y = 0;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) { ++i; ++y; }
    if (y != 4 || i >= s.size() || s[i] != '-') return false;
    ++i;
    size_t n = 0;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) { ++i; ++n; }
    return n >= 1 && i == s.size();
}

bool cve_parse_record(const std::string& text, CveEntry& out) {
    if (text.empty()) return false;
    const int tok_cap = static_cast<int>(text.size() / 2) + 64;
    std::vector<jsmntok_t> tokens(static_cast<size_t>(tok_cap));
    jsmn_parser parser;
    jsmn_init(&parser);
    const int n = jsmn_parse(&parser, text.c_str(), text.size(), tokens.data(),
                             static_cast<unsigned>(tokens.size()));
    if (n < 1 || tokens[0].type != JSMN_OBJECT) return false;
    const char* js = text.c_str();
    const jsmntok_t* t = tokens.data();

    const int meta = json::obj_get(js, t, 0, "cveMetadata");
    out = CveEntry{};
    out.cvss = -1.0;
    out.id = json::tok_str(js, t, json::obj_get(js, t, meta, "cveId"));
    if (!cve_is_id(out.id)) return false;
    out.date_added = json::tok_str(js, t, json::obj_get(js, t, meta, "datePublished")).substr(0, 10);

    const int containers = json::obj_get(js, t, 0, "containers");
    const int cna = json::obj_get(js, t, containers, "cna");
    bool got = pick_cvss(js, t, json::obj_get(js, t, cna, "metrics"), out);
    if (!got) {
        const int adp = json::obj_get(js, t, containers, "adp");
        if (adp >= 0 && t[adp].type == JSMN_ARRAY) {
            int e = adp + 1;
            for (int m = 0; m < t[adp].size && !got; ++m) {
                got = pick_cvss(js, t, json::obj_get(js, t, e, "metrics"), out);
                e = json::tok_end(t, e);
            }
        }
    }
    if (!got) {
        out.cvss = -1.0;
        out.severity = "unscored";
    }
    out.desc = first_en(js, t, json::obj_get(js, t, cna, "descriptions"));
    const int aff = json::obj_get(js, t, cna, "affected");
    if (aff >= 0 && t[aff].type == JSMN_ARRAY && t[aff].size > 0) {
        out.vendor = json::tok_str(js, t, json::obj_get(js, t, aff + 1, "vendor"));
        out.product = json::tok_str(js, t, json::obj_get(js, t, aff + 1, "product"));
    }
    return true;
}

std::vector<CveEntry> cve_parse_nvd(const std::string& text) {
    std::vector<CveEntry> out;
    if (text.empty()) return out;
    const int tok_cap = static_cast<int>(text.size() / 2) + 64;
    std::vector<jsmntok_t> tokens(static_cast<size_t>(tok_cap));
    jsmn_parser parser;
    jsmn_init(&parser);
    const int n = jsmn_parse(&parser, text.c_str(), text.size(), tokens.data(),
                             static_cast<unsigned>(tokens.size()));
    if (n < 1 || tokens[0].type != JSMN_OBJECT) return out;
    const char* js = text.c_str();
    const jsmntok_t* t = tokens.data();

    const int arr = json::obj_get(js, t, 0, "vulnerabilities");
    if (arr < 0 || t[arr].type != JSMN_ARRAY) return out;
    int e = arr + 1;
    for (int m = 0; m < t[arr].size; ++m) {
        const int cve = json::obj_get(js, t, e, "cve");
        if (cve >= 0) {
            CveEntry c;
            c.cvss = -1.0;
            c.id = json::tok_str(js, t, json::obj_get(js, t, cve, "id"));
            c.date_added = json::tok_str(js, t, json::obj_get(js, t, cve, "published")).substr(0, 10);
            c.desc = first_en(js, t, json::obj_get(js, t, cve, "descriptions"));
            // metrics is an object keyed by cvssMetricVxx -> array of {cvssData}
            const int metrics = json::obj_get(js, t, cve, "metrics");
            for (const char* key : {"cvssMetricV40", "cvssMetricV31", "cvssMetricV30"}) {
                const int ma = json::obj_get(js, t, metrics, key);
                if (ma >= 0 && t[ma].type == JSMN_ARRAY && t[ma].size > 0) {
                    const int cd = json::obj_get(js, t, ma + 1, "cvssData");
                    const int bs = json::obj_get(js, t, cd, "baseScore");
                    if (cd >= 0 && bs >= 0) {
                        c.cvss = json::tok_num(js, t, bs);
                        c.vector = json::tok_str(js, t, json::obj_get(js, t, cd, "vectorString"));
                        c.severity = json::tok_str(js, t, json::obj_get(js, t, cd, "baseSeverity"));
                        c.cvss_version = json::tok_str(js, t, json::obj_get(js, t, cd, "version"));
                        for (char& ch : c.severity) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                        break;
                    }
                }
            }
            if (!c.id.empty()) out.push_back(std::move(c));
        }
        e = json::tok_end(t, e);
    }
    return out;
}

// ---- SQLite CVE pack (Phase 2) ---------------------------------------------------------------
// cve table columns, in this order (matches scripts/build_cve_pack.py sqlite output).
namespace {
const char* kCveDbCols = "id,cvss,severity,vector,cvss_version,vendor,product,name,desc,date_added,"
                         "ransomware,cwes";

CveEntry cve_from_db(const tools::db::Db::Stmt& q) {
    CveEntry c;
    c.id = q.col_text(0);
    c.cvss = q.col_double(1);  // generator stores -1 for unscored
    c.severity = q.col_text(2);
    c.vector = q.col_text(3);
    c.cvss_version = q.col_text(4);
    c.vendor = q.col_text(5);
    c.product = q.col_text(6);
    c.name = q.col_text(7);
    c.desc = q.col_text(8);
    c.date_added = q.col_text(9);
    c.ransomware = q.col_text(10);
    c.cwes = q.col_text(11);
    return c;
}
} // namespace

std::string cve_db_path() { return data_dir("cve") + "/cve.sqlite"; }

bool cve_db_available() {
    std::ifstream f(cve_db_path());
    if (!f.good()) return false;  // don't let open() create an empty file
    tools::db::Db db;
    std::string err;
    if (!db.open(cve_db_path(), err)) return false;
    auto q = db.prepare("SELECT 1 FROM sqlite_master WHERE type='table' AND name='cve';", err);
    return q.valid() && q.step();
}

std::string cve_db_meta() {
    if (!cve_db_available()) return {};
    tools::db::Db db;
    std::string err;
    if (!db.open(cve_db_path(), err)) return {};
    std::string ver;
    {
        auto q = db.prepare("SELECT value FROM meta WHERE key='version';", err);
        if (q.valid() && q.step()) ver = q.col_text(0);
    }
    std::int64_t n = 0;
    {
        auto q = db.prepare("SELECT COUNT(*) FROM cve;", err);
        if (q.valid() && q.step()) n = q.col_int(0);
    }
    return i18n::ltr(ver + "  (" + std::to_string(n) + " CVEs)"); // i18n-ignore: name
}

std::string cve_db_search_csv(const std::string& query, int max_rows, int& shown, int& total) {
    shown = 0;
    total = 0;
    tools::db::Db db;
    std::string err;
    if (!db.open(cve_db_path(), err)) return write_csv_table(kColumns, {});
    const std::string q = lower(query);
    const std::string where =
        q.empty() ? std::string()
                  : " WHERE lower(id) LIKE ?1 OR lower(vendor) LIKE ?1 OR lower(product) LIKE ?1 OR "
                    "lower(name) LIKE ?1 OR lower(desc) LIKE ?1";
    const std::string like = "%" + q + "%";
    {
        auto c = db.prepare("SELECT COUNT(*) FROM cve" + where + ";", err);
        if (c.valid()) {
            if (!q.empty()) c.bind(1, like);
            if (c.step()) total = static_cast<int>(c.col_int(0));
        }
    }
    const std::string lim = q.empty() ? "?1" : "?2";
    auto s = db.prepare("SELECT " + std::string(kCveDbCols) + " FROM cve" + where +
                            " ORDER BY cvss DESC, date_added DESC LIMIT " + lim + ";",
                        err);
    std::vector<std::vector<std::string>> rows;
    if (s.valid()) {
        int next = 1;
        if (!q.empty()) s.bind(next++, like);
        s.bind(next, static_cast<std::int64_t>(max_rows));
        while (s.step()) {
            const CveEntry c = cve_from_db(s);
            rows.push_back({c.id, score_str(c.cvss), c.severity, c.product, c.date_added});
        }
    }
    shown = static_cast<int>(rows.size());
    return write_csv_table(kColumns, rows);
}

bool cve_db_get(const std::string& id, CveEntry& out) {
    tools::db::Db db;
    std::string err;
    if (!db.open(cve_db_path(), err)) return false;
    auto q = db.prepare("SELECT " + std::string(kCveDbCols) + " FROM cve WHERE id=?1 LIMIT 1;", err);
    if (!q.valid()) return false;
    q.bind(1, id);
    if (!q.step()) return false;
    out = cve_from_db(q);
    return true;
}

std::vector<std::pair<std::string, std::string>> cve_fields(const CveEntry& e) {
    std::string score = e.cvss < 0 ? std::string(tr("unscored"))
                                   : score_str(e.cvss) + "  " + disp(e.severity) +
                                         (e.cvss_version.empty() ? "" : "  (CVSS " + e.cvss_version + ")");
    return {
        {N_("Score"), score},
        {N_("Vector"), disp(e.vector)},
        {N_("Vendor"), disp(e.vendor)},
        {N_("Product"), disp(e.product)},
        {N_("Name"), disp(e.name)},
        {N_("Known ransomware"), disp(e.ransomware)},
        {N_("CWE"), disp(e.cwes)},
        {N_("Added (KEV)"), disp(e.date_added)},
        {N_("Description"), disp(e.desc)},
    };
}

} // namespace tools
