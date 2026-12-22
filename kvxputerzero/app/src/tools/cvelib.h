#pragma once

#include <string>
#include <utility>
#include <vector>

namespace tools {

// One CVE from the bundled pack (CISA KEV enriched with cve.org CVSS). Every entry
// in this tier is known-exploited. cvss < 0 means no published score.
struct CveEntry {
    double cvss{-1};
    std::string id;
    std::string severity;      // CRITICAL/HIGH/MEDIUM/LOW/NONE, or "KEV" when unscored
    std::string vector;        // CVSS vector string
    std::string cvss_version;  // "3.1", "4.0", ...
    std::string vendor, product, name, desc, date_added, ransomware, cwes;
};

struct CveData {
    std::string version;  // pack/catalog version
    std::string date;     // pack release date
    std::string source;
    std::vector<CveEntry> items;  // sorted by id
};

// Load and parse the bundled cve_kev.json. On error returns empty items and sets err.
CveData load_cve(const std::string& path, std::string& err);

// Process-wide cached pack, self-resolving (updater's data_dir copy wins, else bundled).
// Lets lower layers (network scans) match without threading AssetManager through.
const CveData& cve_shared();
void cve_shared_invalidate();

const CveEntry* cve_by_id(const CveData& d, const std::string& id);

// Filtered, score-sorted CSV for the generic sheet (quoted). query is a
// case-insensitive substring over id/vendor/product/name/desc; empty = all.
// Capped to max_rows; shown/total report the counts for the status line.
// Columns: CVE,Score,Severity,Product,Added.
std::string cve_search_csv(const CveData& d, const std::string& query, int max_rows, int& shown,
                           int& total);

// Count entries matching query (same substring predicate as cve_search_csv). Empty => all.
int cve_count(const CveData& d, const std::string& query);

// Normalized match token for an OUI/classifier vendor string (lowercased primary word;
// returns "" for generic/short/unknown vendors so they match nothing). Used by Recon to
// look up a device's vendor in the pack, consistently with cve_search_csv/cve_count.
std::string cve_vendor_token(const std::string& vendor);

// Build a pack from a live CISA KEV catalog JSON, carrying CVSS over from `existing`
// (matched by CVE id). KEV has no CVSS, so entries new since `existing` are left unscored
// (severity "KEV") until the next bundled regen. On error sets err and returns empty items.
CveData cve_merge_kev(const std::string& kev_json, const CveData& existing, std::string& err);

// Serialize a pack to the bundled cve_kev.json format (round-trips through load_cve).
bool cve_write_json(const CveData& d, const std::string& path);

// Parse a cve.org CVE Services v5 record (cveawg.mitre.org/api/cve/<id>) into an entry.
// Extracts CVSS (cna or adp metrics), description, first affected vendor/product. Returns
// false if the text is not a usable CVE record. Used for online "look up any CVE".
bool cve_parse_record(const std::string& v5_json, CveEntry& out);

// True if s looks like a CVE id (CVE-YYYY-NNNN...). For deciding when to try an online lookup.
bool cve_is_id(const std::string& s);

// Parse an NVD API 2.0 response (services.nvd.nist.gov/rest/json/cves/2.0) into entries.
// cve.org has no keyword-search API, so online keyword search uses NVD (same CVE ids + CVSS).
std::vector<CveEntry> cve_parse_nvd(const std::string& nvd_json);

// ---- SQLite CVE pack (Phase 2): big recent/full tiers queried on-disk, low RAM ----
// Path the downloaded cve.sqlite lives at (data_dir/cve/cve.sqlite).
std::string cve_db_path();
// True when a valid cve.sqlite is present (so the Tools library should use it, not the KEV JSON).
bool cve_db_available();
// "version  (N CVEs)" for the About screen; empty if no DB.
std::string cve_db_meta();
// Same filtered/score-sorted CSV as cve_search_csv, but queried from the DB (uncapped store).
std::string cve_db_search_csv(const std::string& query, int max_rows, int& shown, int& total);
// Detail lookup by id from the DB. False if not found.
bool cve_db_get(const std::string& id, CveEntry& out);

// Key/value rows for the detail card, in display order.
std::vector<std::pair<std::string, std::string>> cve_fields(const CveEntry& e);

} // namespace tools
