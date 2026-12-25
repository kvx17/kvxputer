#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tools {
namespace uhf {

struct Settings {
    uint8_t region{0}; // 0 = unset (first-run)
    int power_dbm{20};
    bool beep{true};
    int scan_timeout_s{60};
    int low_bat_pct{15};
    bool advanced{false};
    int idle_min{2};
    std::string uart; // empty: platform::default_serial_tty()
    std::string last_epc;
    bool locate_power_step{false};
    uint8_t session{0};
    uint8_t target{0};
    uint8_t q{4};
    bool hopping{true};
};

struct LibraryTag {
    std::string epc;
    std::string name;
    std::string notes;
    std::string category;
    std::string tid;
    bool watch{false};
    int64_t last_seen_unix{0};
    double lat{0};
    double lon{0};
    bool has_fix{false};
};

struct SessionRow {
    std::string epc;
    uint16_t pc{0};
    int rssi{0};
    uint32_t count{0};
    int64_t first_unix{0};
    int64_t last_unix{0};
    double lat{0};
    double lon{0};
    bool has_fix{false};
};

std::string config_dir_uhf();
std::string data_dir_uhf();
Settings load_settings();
void save_settings(const Settings& s);

std::vector<LibraryTag> load_library();
bool save_library(const std::vector<LibraryTag>& tags);
LibraryTag* find_library(std::vector<LibraryTag>& tags, const std::string& epc_hex);
const LibraryTag* find_library(const std::vector<LibraryTag>& tags, const std::string& epc_hex);
void upsert_library(std::vector<LibraryTag>& tags, LibraryTag row);

bool export_library_json(const std::vector<LibraryTag>& tags, const std::string& path, std::string& error);
bool export_library_csv(const std::vector<LibraryTag>& tags, const std::string& path, std::string& error);
bool import_library_json(std::vector<LibraryTag>& tags, const std::string& path, std::string& error);
bool import_library_csv(std::vector<LibraryTag>& tags, const std::string& path, std::string& error);

std::string save_session_csv(const std::vector<SessionRow>& rows, std::string& error);
void append_lockkill_log(const std::string& action, const std::string& epc_hex, const std::string& result);

// Stale GPS from map last_fix.txt (valid if younger than max_age_s).
bool read_last_fix(double& lat, double& lon, int64_t& unix_ts, int max_age_s = 300);

} // namespace uhf
} // namespace tools
