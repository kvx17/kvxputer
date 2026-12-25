#include "gps_screens.h"
#include "gps_source_menu.h"

#include "capture_fmt.h"
#include "capture_pcap.h"
#include "capture_store.h"
#include "map_screen.h"

#include "audio.h"
#include "backlight.h"
#include "ble_scan.h"
#include "device_classify.h"
#include "device_status.h"
#include "doc_screen.h"
#include "gps_fix.h"
#include "gps_wd_config.h"
#include "i18n.h"
#include "info_screen.h"
#include "options_list_screen.h"
#include "prompt_screen.h"
#include "result_list_screen.h"
#include "run_screen.h"
#include "csv_util.h"
#include "cvelib.h"
#include "shell_util.h"
#include "tool_screens.h"
#include "user_paths.h"
#include "ui_const.h"
#include "wardrive_screen.h"
#include "wifi_monitor.h"
#include "wifi_scan.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <sys/stat.h>
#include <sys/types.h>
#include <thread>
#include <unordered_set>
#include <vector>

namespace app {
namespace {

namespace fs = std::filesystem;
using model::ToolId;
using screen::MenuEntry;
using VM = viewmodel::BaseViewModel;
using Screen = std::unique_ptr<screen::KvxScreen>;
using Cancel = std::atomic<bool>;
using Log = std::function<void(const std::string&)>;
using Status = std::function<void(const std::string&)>;
using Worker = screen::RunScreen::WorkerFn;

struct Stage {
    std::string name;
    std::string arg;
};

Stage parse_stage(const std::string& p) {
    const auto c = p.find(':');
    if (c == std::string::npos) return {p, {}};
    return {p.substr(0, c), p.substr(c + 1)};
}

std::string trim(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return s.substr(i);
}

std::string read_text_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool write_text_file(const std::string& path, const std::string& text, mode_t mode = 0644) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << text;
    out.close();
#if !defined(_WIN32)
    ::chmod(path.c_str(), mode);
#else
    (void)mode;
#endif
    return true;
}

void nav(VM& vm, ToolId id, const std::string& stage = {}, const std::string& arg = {}) {
    const auto prev = vm.current_page();
    std::string param = stage;
    if (!arg.empty()) {
        if (!param.empty()) param += ":";
        param += arg;
    }
    vm.open_tool(id, param);
    if (prev == model::AppPage::ToolRun) vm.show_page(model::AppPage::ToolPrompt);
}

Screen make_options(VM& vm, AssetManager& assets, const std::string& title, std::vector<MenuEntry> entries) {
    if (entries.empty()) entries.push_back({tr("(empty)"), [&vm]() { vm.go_back(); }});
    return std::make_unique<screen::OptionsListScreen>(vm, assets, title, std::move(entries));
}

Screen make_info(VM& vm, AssetManager& assets, const std::string& title, const std::string& text) {
    return std::make_unique<screen::DocScreen>(vm, assets, title, text);
}

Screen make_prompt(VM& vm, AssetManager& assets, const std::string& title, const std::string& hint,
                   const std::string& initial, screen::PromptScreen::ConfirmFn fn) {
    return std::make_unique<screen::PromptScreen>(vm, assets, title, hint, initial, std::move(fn));
}

Screen make_run(VM& vm, AssetManager& assets, const std::string& title, Worker worker) {
    return std::make_unique<screen::RunScreen>(vm, assets, title, std::move(worker));
}

Screen make_results(VM& vm, AssetManager& assets, const std::string& title, std::vector<std::string> lines) {
    return std::make_unique<screen::ResultListScreen>(vm, assets, title, std::move(lines));
}

bool* cancel_ptr(Cancel& c) { return reinterpret_cast<bool*>(&c); }

bool sleep_cancel(Cancel& cancel, int ms) {
    int left = ms;
    while (left > 0 && !cancel) {
        const int step = std::min(left, 50);
        std::this_thread::sleep_for(std::chrono::milliseconds(step));
        left -= step;
    }
    return !cancel;
}

std::string gps_dir() {
    const fs::path p = fs::path(tools::config_dir()) / "gps";
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.string();
}

std::string gps_file(const char* name) { return (fs::path(gps_dir()) / name).string(); }

std::string captures_dir() {
    const std::string saved = trim(read_text_file(tools::config_file("captures_path.txt")));
    if (!saved.empty()) return saved;
    // Wardrive/GPS captures are user artifacts -> ~/kvxputer/gps/captures. Settings
    // (source/baud/nmea) stay in the config-based gps_dir() above.
    const fs::path p = fs::path(tools::data_dir("gps")) / "captures";
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.string();
}

std::string tracks_dir() {
    const fs::path p = fs::path(tools::data_dir("gps")) / "tracks";
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.string();
}

std::string load_source() {
    const std::string v = trim(read_text_file(gps_file("source.txt")));
    return v.empty() ? "auto" : v;
}

std::string load_nmea_tty() {
    std::string v = trim(read_text_file(gps_file("nmea_tty.txt")));
    if (!v.empty()) return v;
    v = trim(read_text_file(tools::config_file("gps_nmea_tty.txt")));
    return v.empty() ? platform::default_serial_tty() : v;
}

int load_baud() {
    const std::string v = trim(read_text_file(gps_file("baud.txt")));
    if (v.empty()) return 115200;
    try {
        const int b = std::stoi(v);
        return b > 0 ? b : 115200;
    } catch (...) {
        return 115200;
    }
}

std::string load_hardware_raw() {
    const std::string v = trim(read_text_file(gps_file("hardware.txt")));
    return v.empty() ? "unit_v11" : v;
}

platform::GpsHardware load_hardware() { return platform::gps_hardware_from_string(load_hardware_raw()); }

platform::WdConfig load_wd_cfg() {
    platform::WdConfig c;
    platform::wd_config_load(gps_file("wardriverconfig.txt"), c);
    return c;
}

bool save_wd_cfg(const platform::WdConfig& c) { return platform::wd_config_save(gps_file("wardriverconfig.txt"), c); }

std::string wigle_token() { return trim(read_text_file(gps_file("wigle_token.txt"))); }

bool start_gps_session(platform::GpsSession& session, std::string& err) {
    return session.start(platform::gps_source_from_string(load_source()), load_nmea_tty(), load_baud(), err,
                         load_hardware());
}

double haversine_m(double lat1, double lon1, double lat2, double lon2) {
    constexpr double R = 6371000.0;
    const double p1 = lat1 * M_PI / 180.0;
    const double p2 = lat2 * M_PI / 180.0;
    const double dphi = (lat2 - lat1) * M_PI / 180.0;
    const double dl = (lon2 - lon1) * M_PI / 180.0;
    const double a = std::sin(dphi / 2) * std::sin(dphi / 2) +
                     std::cos(p1) * std::cos(p2) * std::sin(dl / 2) * std::sin(dl / 2);
    return 2 * R * std::atan2(std::sqrt(a), std::sqrt(1 - a));
}

std::string ghz_label(int mhz, int channel) {
    if (mhz >= 2400 && mhz < 2500) return "2.4";
    if (mhz >= 4900 && mhz < 5925) return "5";
    if (mhz >= 5925 && mhz < 7125) return "6";
    if (channel >= 1 && channel <= 14) return "2.4";
    if (channel >= 32 && channel <= 196) return "5";
    return {};
}

std::string load_wifi_iface() { return trim(read_text_file(gps_file("wifi_iface.txt"))); }

int channel_freq(int ch) {
    if (ch >= 1 && ch <= 13) return 2407 + ch * 5;
    if (ch == 14) return 2484;
    if (ch >= 36 && ch <= 165) return 5000 + ch * 5;
    return 0;
}

std::string next_wd_filename(const std::string& dir) {
    int max_n = 0;
    std::error_code ec;
    for (const auto& de : fs::directory_iterator(dir, ec)) {
        std::error_code ec2;
        if (!de.is_regular_file(ec2)) continue;
        const std::string n = de.path().filename().string();
        if (n.size() < 8 || n.substr(0, 3) != "wd_" || de.path().extension() != ".csv") continue;
        try {
            max_n = std::max(max_n, std::stoi(n.substr(3)));
        } catch (...) {
        }
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "wd_%03d.csv", max_n + 1);
    return buf;
}

std::string auth_from_ap(const platform::WifiAp& ap) {
    if (ap.open) return "Open"; // i18n-ignore: CSV value
    const std::string& raw = ap.security_raw.empty() ? ap.security : ap.security_raw;
    if (raw.find("WPA3") != std::string::npos) return "WPA3";
    if (raw.find("WPA2") != std::string::npos) return "WPA2";
    if (raw.find("WPA") != std::string::npos) return "WPA";
    if (raw.find("WEP") != std::string::npos) return "WEP";
    return raw.empty() ? "Unknown" : raw; // i18n-ignore: CSV value
}

std::string sec_mark(const platform::WifiAp& ap) {
    if (ap.open) return "OPN"; // i18n-ignore: CSV value
    const std::string a = auth_from_ap(ap);
    if (a.size() <= 4) return a;
    return a.substr(0, 4);
}

std::string pmf_text(platform::WifiPmf p) {
    const char* s = platform::wifi_pmf_label(p);
    return (s && *s) ? std::string(s) : std::string("—");
}

std::string app_version() {
#ifdef KVX_APP_VERSION
    return KVX_APP_VERSION;
#else
    return "kvxputerzero";
#endif
}

bool wifi_bss_stale(const platform::WifiAp& ap) { return ap.last_seen_ms > 8000; }

struct LogFix {
    bool can_log{false};
    double lat{0};
    double lon{0};
    double alt{0};
    float accuracy_m{999};
    int sats{0};
    bool accuracy_ok{false};
    bool has_fix{false};
    std::string datetime;
    std::string status_note;
};

LogFix resolve_log_fix(const platform::GpsSessionState& st, const platform::WdConfig& cfg, bool& ever_fix,
                        double& last_lat, double& last_lon) {
    LogFix out;
    out.sats = st.sats;
    out.accuracy_m = st.hdop > 0 ? static_cast<float>(st.hdop * 2.5) : 999.f;
    out.accuracy_ok = out.accuracy_m <= cfg.accuracy_threshold_m && st.sats >= cfg.min_sats;
    out.has_fix = st.valid && st.age_ms < 15000;
    const std::string now = tools::wigle_first_seen(st.date_utc, st.time_utc);

    if (!st.open && st.bytes == 0) {
        out.status_note = "no GPS"; // i18n-ignore: the list screen translates it
    } else if (!out.has_fix) {
        out.status_note = "no fix"; // i18n-ignore: the list screen translates it
    } else if (out.accuracy_ok) {
        out.status_note = "fix";
    } else {
        out.status_note = "weak";
    }

    if (cfg.gps_log_mode == "fix_only") {
        if (out.has_fix && out.accuracy_ok && st.sats >= cfg.min_sats) {
            out.can_log = true;
            out.lat = st.lat;
            out.lon = st.lon;
            out.alt = st.alt_m;
            ever_fix = true;
            last_lat = st.lat;
            last_lon = st.lon;
        }
    } else if (cfg.gps_log_mode == "last_known") {
        if (out.has_fix && out.accuracy_ok) {
            out.can_log = true;
            out.lat = st.lat;
            out.lon = st.lon;
            out.alt = st.alt_m;
            ever_fix = true;
            last_lat = st.lat;
            last_lon = st.lon;
        } else if (ever_fix) {
            out.can_log = true;
            out.lat = last_lat;
            out.lon = last_lon;
        }
    } else { // zero_gps
        out.can_log = true;
        if (out.has_fix) {
            out.lat = st.lat;
            out.lon = st.lon;
            out.alt = st.alt_m;
            ever_fix = true;
            last_lat = st.lat;
            last_lon = st.lon;
        } else {
            out.status_note = "no fix"; // i18n-ignore: the list screen translates it
        }
    }
    out.datetime = now;
    return out;
}

// --- WiGLE upload via curl ---------------------------------------------------

int count_distinct_first_seen(const std::string& path) {
    std::ifstream in(path);
    if (!in) return 0;
    std::string line;
    std::set<std::string> seen;
    bool header = true;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (header) {
            header = false;
            if (line.find("WigleWifi") != std::string::npos) continue; // i18n-ignore: CSV header
            if (line.find("MAC,SSID") != std::string::npos) continue; // i18n-ignore: CSV header
        }
        // FirstSeen is column 4 (0-based 3) in WiGLE CSV
        int col = 0;
        size_t start = 0;
        bool in_q = false;
        for (size_t i = 0; i <= line.size(); ++i) {
            const bool end = i == line.size();
            const char c = end ? ',' : line[i];
            if (!end && c == '"') {
                in_q = !in_q;
                continue;
            }
            if (end || (c == ',' && !in_q)) {
                if (col == 3) {
                    seen.insert(line.substr(start, i - start));
                    break;
                }
                ++col;
                start = i + 1;
            }
        }
    }
    return static_cast<int>(seen.size());
}

bool is_wigle_csv(const std::string& path) {
    std::ifstream in(path);
    std::string line;
    if (!std::getline(in, line)) return false;
    return line.find("WigleWifi") != std::string::npos; // i18n-ignore: CSV header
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

struct UploadResult {
    int uploaded{0};
    int thin{0};
    int failed{0};
    std::string message;
};

UploadResult wigle_upload_folder(const std::string& folder, const platform::WdConfig& cfg, Cancel* cancel) {
    UploadResult r;
    const std::string token = wigle_token();
    if (token.empty()) {
        r.message = "Wigle token not found\nSet in WD Config > WiGLE token"; // i18n-ignore: log line
        return r;
    }
    std::string which;
    if (platform::run_shell("command -v curl", which) != 0 || trim(which).empty()) { // i18n-ignore: command
        r.message = "curl not found"; // i18n-ignore: log line
        return r;
    }
    const fs::path uploaded = fs::path(folder) / "uploaded";
    const fs::path thin = uploaded / "thin";
    std::error_code ec;
    fs::create_directories(thin, ec);

    const std::string auth_cfg = gps_file("wigle_curl_auth.tmp");
    write_text_file(auth_cfg, "header = \"Authorization: Basic " + token + "\"\n", 0600); // i18n-ignore: command

    std::vector<fs::path> files;
    for (const auto& de : fs::directory_iterator(folder, ec)) {
        std::error_code ec2;
        if (!de.is_regular_file(ec2)) continue;
        const std::string n = de.path().filename().string();
        if (n == "stats.csv") continue;
        if (de.path().extension() != ".csv" && de.path().extension() != ".CSV") continue;
        if (!is_wigle_csv(de.path().string())) continue;
        files.push_back(de.path());
    }
    std::sort(files.begin(), files.end());

    for (const auto& path : files) {
        if (cancel && *cancel) break;
        const std::string name = path.filename().string();
        if (cfg.min_sweeps > 0) {
            const int sweeps = count_distinct_first_seen(path.string());
            if (sweeps < cfg.min_sweeps) {
                fs::rename(path, thin / name, ec);
                r.thin++;
                continue;
            }
        }
        std::string upload_path = path.string();
        std::string upload_name = name;
        bool used_gz = false;
        fs::path gz_tmp;
        if (cfg.compress) {
            gz_tmp = fs::path(gps_dir()) / (name + ".gz.tmp");
            std::string gout;
            const int gre =
                platform::run_shell("gzip -c " + shell_quote(path.string()) + " > " + shell_quote(gz_tmp.string()), // i18n-ignore: command
                                    gout);
            if (gre == 0 && fs::exists(gz_tmp)) {
                upload_path = gz_tmp.string();
                upload_name = name + ".gz";
                used_gz = true;
            }
        }
        const std::string out_body = (fs::path(gps_dir()) / "wigle_resp.tmp").string();
        const std::string cmd = "curl -sS -K " + shell_quote(auth_cfg) + " -F " + // i18n-ignore: command
                                shell_quote("file=@" + upload_path + ";filename=" + upload_name) + " -o " + // i18n-ignore: command
                                shell_quote(out_body) + " " + shell_quote("https://api.wigle.net/api/v2/file/upload");
        std::string cout;
        const int crc = platform::run_shell(cmd, cout);
        const std::string body = read_text_file(out_body);
        const bool ok = crc == 0 && body.find("\"success\":true") != std::string::npos; // i18n-ignore: command
        if (used_gz) fs::remove(gz_tmp, ec);
        if (ok) {
            r.uploaded++;
            if (cfg.delete_after_upload) fs::remove(path, ec);
            else fs::rename(path, uploaded / name, ec);
        } else {
            r.failed++;
        }
    }
    fs::remove(auth_cfg, ec);
    fs::remove(fs::path(gps_dir()) / "wigle_resp.tmp", ec);
    r.message = sfmt("%d up, %d thin, %d fail", r.uploaded, r.thin, r.failed); // i18n-ignore: log line
    if (!cfg.compress) {
        // nothing
    }
    return r;
}

void maybe_auto_upload(const platform::WdConfig& cfg, const Status& status, Cancel& cancel) {
    if (!cfg.auto_upload_on_launch || cfg.upload_ssid.empty() || wigle_token().empty()) return;
    status(N_("Auto-upload check..."));
    std::string err;
    const auto aps = platform::wifi_scan(err, cancel_ptr(cancel));
    bool found = false;
    for (const auto& ap : aps) {
        if (ap.ssid == cfg.upload_ssid) {
            found = true;
            break;
        }
    }
    if (!found) {
        status(N_("Upload SSID not seen"));
        sleep_cancel(cancel, 800);
        return;
    }
    if (!platform::wifi_connect_psk(cfg.upload_ssid, cfg.upload_password, err)) {
        status("Upload WiFi failed");  // i18n-ignore: error
        sleep_cancel(cancel, 800);
        return;
    }
    const auto r = wigle_upload_folder(captures_dir(), cfg, &cancel);
    status(r.message);
    sleep_cancel(cancel, 1000);
}

// --- Menus -------------------------------------------------------------------

Screen make_wardriving_menu(VM& vm, AssetManager& assets) {
    std::vector<MenuEntry> e;
    e.push_back({tr("Scan WiFi Networks"), [&vm]() { vm.open_tool(ToolId::GpsScanWifi); }});
    e.push_back({tr("Scan BLE Devices"), [&vm]() { vm.open_tool(ToolId::GpsScanBle); }});
    e.push_back({tr("Scan Both"), [&vm]() { vm.open_tool(ToolId::GpsScanBoth); }});
    e.push_back({tr("View Captures"), [&vm]() { vm.open_tool(ToolId::GpsCaptures); }});
    e.push_back({tr("Show in Map"), [&vm]() { vm.open_tool(ToolId::GpsMap, "wardrive"); }});
    e.push_back({tr("WD Config"), [&vm]() { vm.open_tool(ToolId::GpsWdConfig); }});
    if (platform::kDevice.has_caps_bus)
        e.push_back({tr("Wardriving Master"), [&vm]() { vm.open_tool(ToolId::GpsWdMaster); }});
    return make_options(vm, assets, tr("Wardriving"), std::move(e));
}

Screen make_config_menu(VM& vm, AssetManager& assets) {
    std::vector<MenuEntry> e;
    e.push_back({tr("GPS Hardware"), [&vm]() { vm.open_tool(ToolId::GpsHardware); }});
    e.push_back({tr("GPS Source"), [&vm]() { vm.open_tool(ToolId::GpsSource); }});
    e.push_back({tr("NMEA device path"), [&vm]() { vm.open_tool(ToolId::GpsNmeaPath); }});
    e.push_back({tr("Baudrate"), [&vm]() { vm.open_tool(ToolId::GpsBaud); }});
    e.push_back({tr("GPS Status"), [&vm]() { vm.open_tool(ToolId::GpsStatus); }});
    e.push_back({tr("Captures folder"), [&vm]() { vm.open_tool(ToolId::GpsFolder); }});
    return make_options(vm, assets, tr("GPS Config"), std::move(e));
}

Screen make_hardware(VM& vm, AssetManager& assets) {
    auto set = [&vm](const char* v) {
        write_text_file(gps_file("hardware.txt"), std::string(v) + "\n");
        vm.go_back();
    };
    const auto hw = load_hardware();
    std::vector<MenuEntry> e;
    if (!platform::kDevice.has_cap_power_rails) {
        // No Cardputer modules to power: report the USB serial port that will be used.
        e.push_back({sfmt(tr("USB GPS (auto: %s)"), platform::default_serial_tty().c_str()), [&vm]() { vm.go_back(); }});
        e.back().active = true;
        return make_options(vm, assets, sfmt(tr("Hardware (%s)"), platform::gps_hardware_label(hw)), std::move(e));
    }
    e.push_back({"Unit GPS v1.1 / GPS SMA", [set]() { set("unit_v11"); }}); // i18n-ignore: product name
    e.back().active = hw == platform::GpsHardware::UnitGpsV11;
    e.push_back({"LoRa Cap GNSS", [set]() { set("cap_lora"); }}); // i18n-ignore: product name
    e.back().active = hw == platform::GpsHardware::CapLoRa;
    return make_options(vm, assets,
                        sfmt(tr("Hardware (%s)"), platform::gps_hardware_label(load_hardware())),
                        std::move(e));
}

Screen make_source(VM& vm, AssetManager& assets) {
    auto set = [&vm](const char* v) {
        write_text_file(gps_file("source.txt"), std::string(v) + "\n");
        vm.go_back();
    };
    std::vector<MenuEntry> e;
    e.push_back({tr("Auto (gpsd then NMEA)"), [set]() { set("auto"); }});
    e.push_back({tr("gpsd (127.0.0.1:2947)"), [set]() { set("gpsd"); }});
    e.push_back({"NMEA tty", [set]() { set("nmea"); }}); // i18n-ignore: protocol name
    return make_options(vm, assets, sfmt(tr("GPS Source (%s)"), load_source().c_str()), std::move(e));
}

Screen make_nmea_path(VM& vm, AssetManager& assets) {
    return make_prompt(vm, assets, tr("NMEA device path"), platform::default_serial_tty(), load_nmea_tty(),
                       [&vm](const std::string& v) {
                           const std::string p = trim(v);
                           if (!p.empty()) write_text_file(gps_file("nmea_tty.txt"), p + "\n");
                           vm.go_back();
                       });
}

Screen make_baud(VM& vm, AssetManager& assets, const Stage& st) {
    if (st.name == "custom") {
        return make_prompt(vm, assets, tr("Baudrate"), tr("bits/s"), std::to_string(load_baud()),
                           [&vm](const std::string& v) {
                               const std::string t = trim(v);
                               if (!t.empty()) write_text_file(gps_file("baud.txt"), t + "\n");
                               vm.go_back();
                           });
    }
    auto set = [&vm](int b) {
        write_text_file(gps_file("baud.txt"), std::to_string(b) + "\n");
        vm.go_back();
    };
    std::vector<MenuEntry> e;
    e.push_back({"9600", [set]() { set(9600); }});
    e.push_back({"115200", [set]() { set(115200); }});
    e.push_back({tr("Custom..."), [&vm]() { nav(vm, ToolId::GpsBaud, "custom"); }});
    return make_options(vm, assets, sfmt(tr("Baud (%d)"), load_baud()), std::move(e));
}

Screen make_folder(VM& vm, AssetManager& assets) {
    return make_prompt(vm, assets, tr("Captures folder"), tr("directory containing .csv captures"), captures_dir(),
                       [&vm](const std::string& v) {
                           const std::string p = trim(v);
                           if (!p.empty()) write_text_file(tools::config_file("captures_path.txt"), p + "\n");
                           vm.go_back();
                       });
}

Screen make_status(VM& vm, AssetManager& assets) {
    return std::make_unique<screen::InfoScreen>(
        vm, assets, tr("GPS Status"),
        [](Cancel& cancel, const screen::InfoScreen::PublishFn& publish) {
            platform::GpsSession session;
            std::string err;
            const bool ok = start_gps_session(session, err);
            auto idle = std::chrono::steady_clock::now();
            while (!cancel) {
                const auto st = session.state();
                screen::InfoScreen::Fields fields;
                fields.push_back({N_("Hardware"), st.hardware_label.empty()
                                                     ? platform::gps_hardware_label(load_hardware())
                                                     : st.hardware_label});
                fields.push_back({N_("Source"), st.source_label.empty() ? load_source() : st.source_label});
                fields.push_back({N_("Path"), st.path.empty() ? load_nmea_tty() : st.path});
                fields.push_back({N_("Baud"), std::to_string(st.baud ? st.baud : load_baud())});
                fields.push_back({N_("Port"), st.open_result.empty() ? (ok ? tr("starting...") : err) : st.open_result});
                fields.push_back({N_("Bytes"), std::to_string(st.bytes)});
                fields.push_back({N_("Sentences"), std::to_string(st.sentences)});
                fields.push_back({N_("Talker"), st.last_talker.empty() ? "—" : st.last_talker});
                fields.push_back({N_("Quality"), std::to_string(st.quality)});
                fields.push_back({N_("Sats used/view"), sfmt("%d / %d", st.sats, st.sats_in_view)});
                fields.push_back({"HDOP", st.hdop < 0 ? "—" : sfmt("%.1f", st.hdop)});
                fields.push_back({N_("Altitude"), sfmt("%.1f m", st.alt_m)});
                if (st.valid) {
                    fields.push_back({N_("Latitude"), sfmt("%.6f", st.lat)});
                    fields.push_back({N_("Longitude"), sfmt("%.6f", st.lon)});
                } else {
                    fields.push_back({N_("Fix"), tr("No fix yet")});
                }
                fields.push_back({"UTC", st.time_utc.empty() ? "—" : st.time_utc});
                fields.push_back({N_("NMEA ok/bad"), sfmt("%llu / %llu", (unsigned long long)st.checksum_ok,
                                                     (unsigned long long)st.checksum_bad)});
                fields.push_back({N_("Error"), st.last_error.empty() ? "—" : st.last_error});
                if (st.bytes == 0 &&
                    std::chrono::steady_clock::now() - idle > std::chrono::seconds(5)) {
                    fields.push_back({N_("Hint"), tr("Check Source, path, baud")});
                    fields.push_back({N_("Typical"), platform::kDevice.has_cap_power_rails
                                                         ? "/dev/serial0 @ 115200"
                                                         : "USB: /dev/ttyACM0 or /dev/ttyUSB0"}); // i18n-ignore: path
                }
                std::string pill = N_("NOFIX");
                view::StatusPillKind kind = view::StatusPillKind::Missing;
                if (!ok && !session.running()) {
                    pill = st.last_error.empty() ? N_("offline") : "error";
                    kind = view::StatusPillKind::Error;
                } else if (st.valid) {
                    pill = N_("FIX");
                    kind = view::StatusPillKind::Ok;
                } else if (st.bytes > 0 || st.sats > 0) {
                    pill = N_("ACQ");
                    kind = view::StatusPillKind::Busy;
                }
                publish(std::move(fields), pill, kind);
                if (!ok && !session.running()) {
                    sleep_cancel(cancel, 500);
                    continue;
                }
                sleep_cancel(cancel, 400);
            }
            session.stop();
        });
}

// --- WD Config ---------------------------------------------------------------

Screen make_wd_config(VM& vm, AssetManager& assets, const Stage& st) {
    platform::WdConfig cfg = load_wd_cfg();
    auto reload_nav = [&vm]() { nav(vm, ToolId::GpsWdConfig); };

    if (st.name == "set_mode") {
        cfg.gps_log_mode = st.arg;
        save_wd_cfg(cfg);
        return make_info(vm, assets, tr("WD Config"), "gps_log_mode = " + st.arg);  // i18n-ignore: config line
    }
    if (st.name == "set_scan") {
        cfg.scan_mode = st.arg;
        save_wd_cfg(cfg);
        return make_info(vm, assets, tr("WD Config"), "scan_mode = " + st.arg);  // i18n-ignore: config line
    }
    if (st.name == "num") {
        // arg = field|current
        const auto bar = st.arg.find('|');
        const std::string field = bar == std::string::npos ? st.arg : st.arg.substr(0, bar);
        const std::string cur = bar == std::string::npos ? "" : st.arg.substr(bar + 1);
        return make_prompt(vm, assets, field, tr("number"), cur, [&vm, field](const std::string& v) {
            platform::WdConfig c = load_wd_cfg();
            const std::string t = trim(v);
            if (!t.empty()) {
                try {
                    const int n = std::stoi(t);
                    if (field == "min_sats") c.min_sats = std::clamp(n, 1, 20);
                    else if (field == "accuracy_m") c.accuracy_threshold_m = static_cast<float>(n);
                    else if (field == "gmt") c.gmt_offset_hours = std::clamp(n, -12, 14);
                    else if (field == "active_dwell") c.active_dwell_ms = std::clamp(n, 10, 2000);
                    else if (field == "passive_dwell") c.passive_dwell_ms = std::clamp(n, 10, 2000);
                    else if (field == "scan_delay") c.scan_delay_ms = std::clamp(n, 50, 5000);
                    else if (field == "tx_power") c.wifi_tx_power = std::clamp(n, 8, 84);
                    else if (field == "mac_rotate") c.mac_randomize_interval = std::clamp(n, 0, 100);
                    else if (field == "low_bat") c.low_battery_pct = std::clamp(n, 0, 50);
                    else if (field == "stats_iv") c.stats_interval_s = std::max(10, n);
                    else if (field == "min_sweeps") c.min_sweeps = std::clamp(n, 0, 9999);
                } catch (...) {
                }
                save_wd_cfg(c);
            }
            nav(vm, ToolId::GpsWdConfig);
        });
    }
    if (st.name == "str") {
        const auto bar = st.arg.find('|');
        const std::string field = bar == std::string::npos ? st.arg : st.arg.substr(0, bar);
        const std::string cur = bar == std::string::npos ? "" : st.arg.substr(bar + 1);
        return make_prompt(vm, assets, field, field, cur, [&vm, field](const std::string& v) {
            platform::WdConfig c = load_wd_cfg();
            if (field == "country") {
                c.wifi_country_code = trim(v);
                for (char& ch : c.wifi_country_code) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            } else if (field == "upload_ssid") c.upload_ssid = trim(v);
            else if (field == "upload_pass") c.upload_password = v;
            else if (field == "wigle_token") {
                write_text_file(gps_file("wigle_token.txt"), trim(v) + "\n", 0600);
            }
            save_wd_cfg(c);
            nav(vm, ToolId::GpsWdConfig);
        });
    }
    if (st.name == "toggle") {
        if (st.arg == "mac_oui") cfg.mac_spoof_oui = !cfg.mac_spoof_oui;
        else if (st.arg == "beep_new") cfg.beep_on_new = !cfg.beep_on_new;
        else if (st.arg == "beep_blocked") cfg.beep_on_blocked = !cfg.beep_on_blocked;
        else if (st.arg == "beep_geo") cfg.beep_on_geofence = !cfg.beep_on_geofence;
        else if (st.arg == "stats") cfg.stats_enabled = !cfg.stats_enabled;
        else if (st.arg == "pcap") cfg.pcap_enabled = !cfg.pcap_enabled;
        else if (st.arg == "probes") cfg.log_probes = !cfg.log_probes;
        else if (st.arg == "clients") cfg.log_clients = !cfg.log_clients;
        else if (st.arg == "auto_up") cfg.auto_upload_on_launch = !cfg.auto_upload_on_launch;
        else if (st.arg == "gzip") cfg.compress = !cfg.compress;
        else if (st.arg == "del_after") cfg.delete_after_upload = !cfg.delete_after_upload;
        save_wd_cfg(cfg);
        return make_wd_config(vm, assets, {});
    }
    if (st.name == "clear") {
        cfg.excluded_ssids.clear();
        cfg.excluded_bssids.clear();
        cfg.geofence_boxes.clear();
        save_wd_cfg(cfg);
        return make_info(vm, assets, tr("WD Config"), tr("Exclude lists cleared"));
    }
    if (st.name == "save") {
        save_wd_cfg(cfg);
        return make_info(vm, assets, tr("WD Config"), sfmt(tr("Saved\n%s"), i18n::ltr(gps_file("wardriverconfig.txt")).c_str()));
    }
    if (st.name == "upload") {
        return make_run(vm, assets, tr("WiGLE Upload"), [](Cancel& cancel, const Log& log, const Status& status) {
            status(N_("Uploading..."));
            const auto r = wigle_upload_folder(captures_dir(), load_wd_cfg(), &cancel);
            log(r.message);
        });
    }
    if (st.name == "modes") {
        std::vector<MenuEntry> e;
        e.push_back({"fix_only", [&vm]() { nav(vm, ToolId::GpsWdConfig, "set_mode", "fix_only"); }});
        e.push_back({"zero_gps", [&vm]() { nav(vm, ToolId::GpsWdConfig, "set_mode", "zero_gps"); }});
        e.push_back({"last_known", [&vm]() { nav(vm, ToolId::GpsWdConfig, "set_mode", "last_known"); }});
        return make_options(vm, assets, tr("GPS Log mode"), std::move(e));
    }
    if (st.name == "scans") {
        std::vector<MenuEntry> e;
        for (const char* m : {"active_all", "active_hop", "passive_all", "passive_hop"}) {
            e.push_back({m, [&vm, m]() { nav(vm, ToolId::GpsWdConfig, "set_scan", m); }});
        }
        return make_options(vm, assets, tr("Scan mode"), std::move(e));
    }

    auto num = [&vm](const char* label, const char* field, int cur) {
        return MenuEntry{sfmt(tr(label), cur),
                         [&vm, field, cur]() {
                             nav(vm, ToolId::GpsWdConfig, "num", std::string(field) + "|" + std::to_string(cur));
                         }};
    };
    auto str = [&vm](const char* label, const char* field, const std::string& cur) {
        return MenuEntry{sfmt(tr(label), cur.empty() ? tr("(empty)") : cur.c_str()),
                         [&vm, field, cur]() { nav(vm, ToolId::GpsWdConfig, "str", std::string(field) + "|" + cur); }};
    };
    auto tog = [&vm](const char* label, const char* field, bool on) {
        return MenuEntry{sfmt(tr(label), on ? tr("ON") : tr("OFF")),
                         [&vm, field]() { nav(vm, ToolId::GpsWdConfig, "toggle", field); }};
    };

    std::vector<MenuEntry> e;
    e.push_back({sfmt(tr("GPS mode: %s"), cfg.gps_log_mode.c_str()), [&vm]() { nav(vm, ToolId::GpsWdConfig, "modes"); }});
    e.push_back(num(N_("Min sats: %d"), "min_sats", cfg.min_sats));
    e.push_back(num(N_("Acc m: %d"), "accuracy_m", static_cast<int>(cfg.accuracy_threshold_m)));
    e.push_back(num(N_("GMT offset (not applied): %d"), "gmt", cfg.gmt_offset_hours));
    e.push_back({sfmt(tr("Scan (not applied): %s"), cfg.scan_mode.c_str()),
                 [&vm]() { nav(vm, ToolId::GpsWdConfig, "scans"); }});
    e.push_back(num(N_("Active dwell (not applied): %d"), "active_dwell", cfg.active_dwell_ms));
    e.push_back(num(N_("Passive dwell (not applied): %d"), "passive_dwell", cfg.passive_dwell_ms));
    e.push_back(num(N_("Scan delay: %d"), "scan_delay", cfg.scan_delay_ms));
    e.push_back(str(N_("Country (not applied): %s"), "country", cfg.wifi_country_code));
    e.push_back(num(N_("TX power (not applied): %d"), "tx_power", cfg.wifi_tx_power));
    e.push_back(num(N_("MAC rotate (not applied): %d"), "mac_rotate", cfg.mac_randomize_interval));
    e.push_back(tog(N_("MAC OUI spoof (not applied): %s"), "mac_oui", cfg.mac_spoof_oui));
    e.push_back(tog(N_("Beep new AP: %s"), "beep_new", cfg.beep_on_new));
    e.push_back(tog(N_("Beep blocked: %s"), "beep_blocked", cfg.beep_on_blocked));
    e.push_back(tog(N_("Beep geofence: %s"), "beep_geo", cfg.beep_on_geofence));
    e.push_back(num(N_("Low bat %%: %d"), "low_bat", cfg.low_battery_pct));
    e.push_back(tog(N_("Stats CSV: %s"), "stats", cfg.stats_enabled));
    e.push_back(num(N_("Stats interval s: %d"), "stats_iv", cfg.stats_interval_s));
    e.push_back(tog(N_("USB PCAPNG: %s"), "pcap", cfg.pcap_enabled));
    e.push_back(tog(N_("Log probe requests: %s"), "probes", cfg.log_probes));
    e.push_back(tog(N_("Log client MACs: %s"), "clients", cfg.log_clients));
    e.push_back(tog(N_("Auto upload: %s"), "auto_up", cfg.auto_upload_on_launch));
    e.push_back(str(N_("Upload SSID: %s"), "upload_ssid", cfg.upload_ssid));
    e.push_back(str(N_("Upload pass: %s"), "upload_pass", cfg.upload_password.empty() ? "" : "********"));
    e.push_back(str(N_("WiGLE token: %s"), "wigle_token", wigle_token().empty() ? "" : "********"));
    e.push_back(tog(N_("Gzip upload: %s"), "gzip", cfg.compress));
    e.push_back(tog(N_("Delete after: %s"), "del_after", cfg.delete_after_upload));
    e.push_back(num(N_("Min sweeps: %d"), "min_sweeps", cfg.min_sweeps));
    e.push_back({tr("Clear exclude lists"), [&vm]() { nav(vm, ToolId::GpsWdConfig, "clear"); }});
    e.push_back({tr("Upload now"), [&vm]() { nav(vm, ToolId::GpsWdConfig, "upload"); }});
    e.push_back({tr("Save"), [&vm]() { nav(vm, ToolId::GpsWdConfig, "save"); }});
    (void)reload_nav;
    return make_options(vm, assets, tr("WD Config"), std::move(e));
}

void apply_wifi_row_meta(screen::WardriveRow& row, const platform::WifiAp& ap) {
    const auto tag = platform::classify_wifi(ap);
    row.mac = ap.bssid;
    row.vendor = tag.vendor;
    row.confidence = std::to_string(tag.confidence) + "%";
    row.mark = tag.tag;
    row.radio = "wifi";
}

void apply_ble_row_meta(screen::WardriveRow& row, const platform::BleDevice& d) {
    const auto tag = platform::classify_ble(d);
    row.mac = d.address;
    row.vendor = tag.vendor;
    row.confidence = std::to_string(tag.confidence) + "%";
    row.mark = tag.tag;
    row.radio = "ble";
}

// --- View Captures -----------------------------------------------------------

Screen make_captures(VM& vm, AssetManager& assets, const Stage& st) {
    const std::string dir = captures_dir();
    if (st.name == "detail") {
        // arg = file|key
        const auto bar = st.arg.find('|');
        const std::string file = bar == std::string::npos ? st.arg : st.arg.substr(0, bar);
        const std::string key = bar == std::string::npos ? "" : st.arg.substr(bar + 1);
        const std::string path = (fs::path(dir) / file).string();
        std::ifstream in(path);
        std::string line;
        std::vector<std::string> lines;
        bool skip_meta = true;
        int pmf_col = -1;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (skip_meta) {
                if (line.find("WigleWifi") != std::string::npos) continue; // i18n-ignore: CSV header
                if (line.find("MAC,SSID") != std::string::npos) { // i18n-ignore: CSV header
                    const auto hdr = tools::split_csv_line(line);
                    for (size_t i = 0; i < hdr.size(); ++i) {
                        if (hdr[i] == "PMF") pmf_col = static_cast<int>(i);
                    }
                    skip_meta = false;
                    continue;
                }
            }
            auto cols = tools::split_csv_line(line);
            if (cols.size() < 4) continue;
            if (cols[0] == key) {
                lines.push_back("SSID: " + (cols.size() > 1 ? cols[1] : "")); // i18n-ignore: this stage is never opened
                lines.push_back("BSSID: " + cols[0]); // i18n-ignore: this stage is never opened
                lines.push_back("Auth: " + (cols.size() > 2 ? cols[2] : "")); // i18n-ignore: this stage is never opened
                if (pmf_col >= 0 && static_cast<size_t>(pmf_col) < cols.size() && !cols[static_cast<size_t>(pmf_col)].empty()) {
                    lines.push_back("PMF: " + cols[static_cast<size_t>(pmf_col)]); // i18n-ignore: this stage is never opened
                }
                lines.push_back("FirstSeen: " + (cols.size() > 3 ? cols[3] : "")); // i18n-ignore: this stage is never opened
                lines.push_back("Channel: " + (cols.size() > 4 ? cols[4] : "")); // i18n-ignore: this stage is never opened
                lines.push_back("RSSI: " + (cols.size() > 6 ? cols[6] : "")); // i18n-ignore: this stage is never opened
                lines.push_back("Lat: " + (cols.size() > 7 ? cols[7] : "")); // i18n-ignore: this stage is never opened
                lines.push_back("Lon: " + (cols.size() > 8 ? cols[8] : "")); // i18n-ignore: this stage is never opened
                lines.push_back("Type: " + (cols.size() > 13 ? cols[13] : "")); // i18n-ignore: this stage is never opened
                break;
            }
        }
        if (lines.empty()) lines.push_back("Not found"); // i18n-ignore: this stage is never opened
        return make_results(vm, assets, key.empty() ? file : key, std::move(lines));
    }
    if (st.name == "view") {
        if (st.arg.find('/') != std::string::npos || st.arg.find("..") != std::string::npos) {
            return make_info(vm, assets, tr("Capture"), "Bad file name");  // i18n-ignore: error
        }
        const std::string path = (fs::path(dir) / st.arg).string();
        if (is_wigle_csv(path)) {
            const std::string title = st.arg;
            auto scr = std::make_unique<screen::WardriveScreen>(
                vm, assets, title, "SSID",
                [path](Cancel&, const screen::WardriveScreen::RowsFn& set_rows,
                       const screen::WardriveScreen::StatusFn& status) {
                    std::ifstream in(path);
                    std::string line;
                    std::map<std::string, std::vector<std::string>> unique;
                    bool skip = true;
                    int pmf_col = -1;
                    while (std::getline(in, line)) {
                        if (!line.empty() && line.back() == '\r') line.pop_back();
                        if (skip) {
                            if (line.find("WigleWifi") != std::string::npos) continue; // i18n-ignore: CSV header
                            if (line.find("MAC,SSID") != std::string::npos) { // i18n-ignore: CSV header
                                const auto hdr = tools::split_csv_line(line);
                                for (size_t i = 0; i < hdr.size(); ++i) {
                                    if (hdr[i] == "PMF") pmf_col = static_cast<int>(i);
                                }
                                skip = false;
                                continue;
                            }
                        }
                        auto cols = tools::split_csv_line(line);
                        if (cols.size() < 7) continue;
                        if (cols.size() > 13 && cols[13] == "FLAG") continue;
                        if (!unique.count(cols[0])) unique[cols[0]] = std::move(cols);
                    }
                    std::vector<screen::WardriveRow> rows;
                    rows.reserve(unique.size());
                    for (const auto& kv : unique) {
                        const auto& c = kv.second;
                        auto col = [&](size_t i) -> std::string {
                            return c.size() > i ? c[i] : std::string();
                        };
                        screen::WardriveRow row;
                        row.key = kv.first;
                        row.name = col(1).empty() ? kv.first : col(1);
                        row.mac = col(0);
                        row.channel = col(4);
                        row.rssi = col(6);
                        const std::string type = col(13);
                        if (type == "BLE") {
                            platform::BleDevice d;
                            d.address = col(0);
                            d.name = col(1);
                            d.rssi = 0;
                            try {
                                if (!col(6).empty()) d.rssi = std::stoi(col(6));
                            } catch (...) {
                            }
                            d.mfg_hex = col(12);
                            if (col(2) == "[BLE DRONE]") d.services = "0000fffa-0000-1000-8000-00805f9b34fb"; // i18n-ignore: CSV value
                            apply_ble_row_meta(row, d);
                        } else {
                            platform::WifiAp ap;
                            ap.bssid = col(0);
                            ap.ssid = col(1);
                            try {
                                if (!col(4).empty()) ap.channel = std::stoi(col(4));
                                if (!col(6).empty()) ap.rssi = std::stoi(col(6));
                            } catch (...) {
                            }
                            apply_wifi_row_meta(row, ap);
                        }
                        row.details = {
                            {"SSID", row.name},
                            {"MAC", col(0)},
                            {"BSSID", col(0)},
                            {N_("Device"), row.mark},
                            {N_("Vendor"), row.vendor.empty() ? "—" : row.vendor},
                            {N_("Confidence"), row.confidence.empty() ? "—" : row.confidence},
                            {N_("Auth"), col(2)},
                            {"PMF", (pmf_col >= 0 && !col(static_cast<size_t>(pmf_col)).empty())
                                        ? col(static_cast<size_t>(pmf_col))
                                        : "—"},
                            {N_("FirstSeen"), col(3)},
                            {N_("Channel"), col(4)},
                            {"RSSI", col(6)},
                            {N_("Lat"), col(7)},
                            {N_("Lon"), col(8)},
                            {N_("Type"), type},
                        };
                        rows.push_back(std::move(row));
                    }
                    const size_t n = rows.size();
                    set_rows(std::move(rows));
                    status(n == 0 ? N_("(no networks)") : sfmt(trn("%zu network", "%zu networks", n), n));
                });
            scr->set_column_headers(N_("CH"), "dBm", N_("Device"));
            return scr;
        }
        std::ifstream in(path);
        std::vector<std::string> lines;
        std::string l;
        while (std::getline(in, l) && lines.size() < 500) {
            if (!l.empty() && l.back() == '\r') l.pop_back();
            lines.push_back(l);
        }
        return make_results(vm, assets, st.arg, std::move(lines));
    }
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& de : fs::directory_iterator(dir, ec)) {
        std::error_code ec2;
        if (!de.is_regular_file(ec2) || de.path().extension() != ".csv") continue;
        names.push_back(de.path().filename().string());
    }
    std::sort(names.begin(), names.end());
    std::vector<MenuEntry> e;
    for (const auto& n : names) {
        e.push_back({n, [&vm, n]() { nav(vm, ToolId::GpsCaptures, "view", n); }});
    }
    if (e.empty()) e.push_back({sfmt(tr("No .csv in %s"), dir.c_str()), [&vm]() { vm.go_back(); }});
    return make_options(vm, assets, tr("GPS Captures"), std::move(e));
}

// --- Live Wardrive -----------------------------------------------------------

struct WdCtrls {
    std::atomic<bool> pause_log{false};
    std::atomic<bool> wifi_stopped{false};
    std::atomic<bool> flag_pulse{false};
    std::atomic<bool> muted{false};
    std::atomic<bool> show_help{false};
    std::atomic<bool> reconnect_gps{false};
    std::atomic<int> blank_pct{-1};
};

struct GpsLiveSnap {
    std::mutex mu;
    platform::GpsSessionState st;
};

Screen make_live(VM& vm, AssetManager& assets, const std::string& mode) {
    const std::string name_col = mode == "ble" ? N_("Device") : "SSID";
    auto ctrls = std::make_shared<WdCtrls>();
    struct Summary {
        std::string file;  // stays English
        std::string shown;
        std::string path;  // the capture CSV, for Save / Discard
        bool discard = false;
    };
    auto summary = std::make_shared<Summary>();
    auto gps_snap = std::make_shared<GpsLiveSnap>();

    screen::WardriveScreen::KeyFn on_key = [ctrls](uint32_t key) -> bool {
        char c = 0;
        if (key >= 'A' && key <= 'Z') c = static_cast<char>(key - 'A' + 'a');
        else if (key >= 'a' && key <= 'z') c = static_cast<char>(key);
        else return false;
        switch (c) {
        case 'h': ctrls->show_help = true; return true;
        case 'p': ctrls->pause_log = !ctrls->pause_log.load(); return true;
        case 'x': ctrls->wifi_stopped = !ctrls->wifi_stopped.load(); return true;
        case 'f': ctrls->flag_pulse = true; return true;
        case 's': ctrls->muted = !ctrls->muted.load(); return true;
        case 'b': {
            int32_t cur = 50;
            platform::read_brightness_percent(cur);
            if (ctrls->blank_pct < 0) {
                ctrls->blank_pct = cur;
                platform::write_brightness_percent(0);
            } else {
                platform::write_brightness_percent(ctrls->blank_pct.load());
                ctrls->blank_pct = -1;
            }
            return true;
        }
        case 'q': return false; // Esc path via cancel
        default: return false;
        }
    };

    screen::WardriveScreen::DoneFn on_done = [&vm, summary]() {
        if (summary->file.empty()) *summary = {"Session ended.", tr("Session ended.")}; // i18n-ignore: file text
        write_text_file(gps_file("last_summary.txt"), summary->file);
        if (summary->discard && !summary->path.empty()) { // the worker has stopped: file is closed
            std::error_code ec;
            fs::remove(summary->path, ec);
            nav(vm, ToolId::None, "info", tr("Capture discarded."));
            return;
        }
        nav(vm, ToolId::None, "info", summary->shown);
    };

    auto scr = std::make_unique<screen::WardriveScreen>(
        vm, assets, tr("Wardrive"), name_col,
        [mode, ctrls, summary, gps_snap](Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
                                   const screen::WardriveScreen::StatusFn& status) {
            const platform::WdConfig cfg = load_wd_cfg();
            maybe_auto_upload(cfg, status, cancel);
            if (cancel) return;

            platform::GpsSession session;
            std::string gerr;
            (void)start_gps_session(session, gerr);

            const std::string dir = captures_dir();
            const std::string fname = next_wd_filename(dir);
            const std::string out_path = (fs::path(dir) / fname).string();
            std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
            if (!out) {
                status("Cannot write capture");  // i18n-ignore: error
                return;
            }
            out << "WigleWifi-1.6,appRelease=" << app_version()
                << ",model=kvxputerzero,release=kvxputerzero,"
                   "device=CardputerZero,display=SPI TFT,board=Linux,brand=kvxputer,star=Sol,body=4,subBody=1\n"; // i18n-ignore: file text
            out << "MAC,SSID,AuthMode,FirstSeen,Channel,Frequency,RSSI,CurrentLatitude,CurrentLongitude,"
                   "AltitudeMeters,AccuracyMeters,RCOIs,MfgrId,Type,PMF\n"; // i18n-ignore: file text
            out.flush();
            summary->path = out_path;

            struct Seen {
                int hits{0};
                int rssi{-127};
                int best{-127};
                std::string first;
                std::string last;
                double lat{0};
                double lon{0};
                bool located{false};
                screen::WardriveRow row;
            };
            std::map<std::string, Seen> seen;
            std::unordered_set<std::string> unique;
            uint32_t wifi_logged = 0, ble_logged = 0, blocked = 0, flags = 0, sweeps = 0, write_errs = 0;
            double distance_m = 0;
            bool ever_fix = false;
            double last_lat = 0, last_lon = 0;
            double prev_lat = 0, prev_lon = 0;
            bool have_prev = false;
            auto last_stats = std::chrono::steady_clock::now();
            std::ofstream stats;
            if (cfg.stats_enabled) {
                stats.open((fs::path(dir) / "stats.csv").string(), std::ios::app);
                if (stats.tellp() == 0) stats << "event,time,rows,wifi,ble,unique,battery\n";
                stats << "init,—,0,0,0,0,-\n";
            }

            auto beep_if = [&](bool want) {
                if (!want || ctrls->muted) return;
                std::string e;
                platform::beep(e);
            };

            CaptureStore store;
            std::string dberr;
            std::string session_id;
            if (store.open(dberr)) {
                session_id = store.begin_session("wardrive", app_version(), load_wifi_iface(), load_hardware_raw(),
                                                 read_text_file(gps_file("wardriverconfig.txt")),
                                                 tools::wigle_first_seen({}, {}));
            }
            CapturePcap pcap;
            if (cfg.pcap_enabled) {
                const std::string mon = platform::load_monitor_iface();
                std::string perr;
                const std::string ppath =
                    (fs::path(wifi_captures_dir()) / (fname.substr(0, fname.size() - 4) + ".pcapng")).string();
                if (!pcap.start(mon, ppath, cfg.log_probes, cfg.log_clients, perr)) {
                    status(perr.empty() ? "PCAPNG needs a USB monitor adapter" : perr);
                }
            }
            auto last_track = std::chrono::steady_clock::now() - std::chrono::seconds(2);

            auto write_row = [&](const std::string& mac, const std::string& ssid, const std::string& auth,
                                 const std::string& when, int ch, int freq, int rssi, const LogFix& fix,
                                 const std::string& mfg, const std::string& type, const std::string& pmf) {
                if (ctrls->pause_log) return;
                if (!fix.can_log && cfg.gps_log_mode == "fix_only") return;
                if (!fix.can_log && cfg.gps_log_mode == "last_known") return;
                const bool skip_geo = (cfg.gps_log_mode == "zero_gps" && !(fix.has_fix && fix.accuracy_ok));
                if (!platform::wd_allow_log(cfg, ssid, mac, fix.lat, fix.lon, skip_geo)) {
                    blocked++;
                    beep_if(cfg.beep_on_blocked || cfg.beep_on_geofence);
                    return;
                }
                out << tools::wigle_csv_row(mac, ssid, auth, when, ch, freq, rssi, fix.lat, fix.lon, fix.alt,
                                            fix.accuracy_m, mfg, type, pmf);
                if (!out) write_errs++;
                if (type == "WIFI") wifi_logged++;
                else if (type == "BLE") ble_logged++;
                else if (type == "FLAG") flags++;
                unique.insert(mac);
            };

            auto publish = [&]() {
                std::vector<const Seen*> order;
                for (const auto& kv : seen) order.push_back(&kv.second);
                std::sort(order.begin(), order.end(), [](const Seen* a, const Seen* b) {
                    if (a->rssi != b->rssi) return a->rssi > b->rssi;
                    return a->row.name < b->row.name;
                });
                std::vector<screen::WardriveRow> rows;
                for (const Seen* s : order) {
                    rows.push_back(s->row);
                    if (rows.size() >= 120) break;
                }
                set_rows(std::move(rows));
            };

            auto shown = [](const std::string& s) { return s.empty() ? std::string("—") : s; };

            while (!cancel) {
                if (ctrls->show_help.exchange(false)) {
                    status(ui::kLarge ? N_("H help  P pause  X wifi  F flag  Shift+S mute  B blank  Tab=GPS  Esc")
                                       : N_("H help  P pause  X wifi  F flag  S mute  B blank  Tab=GPS  Esc"));
                }
                if (ctrls->reconnect_gps.exchange(false)) {
                    session.stop();
                    std::string err;
                    if (start_gps_session(session, err)) status(N_("GPS reconnecting…"));
                    else status(err.empty() ? "GPS reconnect failed" : err);  // i18n-ignore: error
                }
                auto st = session.state();
                {
                    std::lock_guard<std::mutex> lock(gps_snap->mu);
                    gps_snap->st = st;
                }
                LogFix fix = resolve_log_fix(st, cfg, ever_fix, last_lat, last_lon);
                auto refresh_fix = [&]() {
                    st = session.state();
                    {
                        std::lock_guard<std::mutex> lock(gps_snap->mu);
                        gps_snap->st = st;
                    }
                    fix = resolve_log_fix(st, cfg, ever_fix, last_lat, last_lon);
                    if (pcap.running()) pcap.set_gps(st, fix.datetime);
                    if (!session_id.empty() &&
                        std::chrono::steady_clock::now() - last_track >= std::chrono::seconds(1)) {
                        store.add_gps(session_id, fix.datetime, st);
                        last_track = std::chrono::steady_clock::now();
                    }
                };
                refresh_fix();
                if (fix.has_fix && fix.can_log && (fix.lat != 0 || fix.lon != 0)) {
                    if (have_prev) distance_m += haversine_m(prev_lat, prev_lon, fix.lat, fix.lon);
                    prev_lat = fix.lat;
                    prev_lon = fix.lon;
                    have_prev = true;
                }

                if (ctrls->flag_pulse.exchange(false)) {
                    write_row("FLAG", "FLAG", "FLAG", fix.datetime, 0, 0, 0, fix, "", "FLAG", "");
                    beep_if(true);
                }

                const auto bat = platform::read_device_status();
                if (cfg.low_battery_pct > 0 && bat.battery_present && bat.battery_percent >= 0 &&
                    bat.battery_percent <= cfg.low_battery_pct) {
                    status(N_("Low battery — exiting"));
                    break;
                }

                if ((mode == "wifi" || mode == "both") && !ctrls->wifi_stopped) {
                    std::string err;
                    const auto aps = platform::wifi_scan(err, cancel_ptr(cancel), load_wifi_iface());
                    refresh_fix();
                    for (const auto& ap : aps) {
                        const std::string id = ap.bssid.empty() ? ap.ssid : ap.bssid;
                        if (id.empty()) continue;
                        const std::string key = "w:" + id;
                        Seen& s = seen[key];
                        const bool is_new = s.hits == 0;
                        ++s.hits;
                        s.rssi = ap.rssi;
                        if (is_new || ap.rssi > s.best) s.best = ap.rssi;
                        s.last = fix.datetime;
                        if (is_new) s.first = s.last;
                        if (fix.can_log && (fix.lat != 0 || fix.lon != 0 || cfg.gps_log_mode == "zero_gps")) {
                            s.lat = fix.lat;
                            s.lon = fix.lon;
                            s.located = fix.has_fix || cfg.gps_log_mode == "zero_gps";
                        }
                        const std::string auth = auth_from_ap(ap);
                        screen::WardriveRow row;
                        row.key = key;
                        row.name = ap.ssid.empty() ? N_("(hidden)") : ap.ssid;
                        row.channel = ap.channel < 0 ? "-" : std::to_string(ap.channel);
                        row.band = ghz_label(ap.frequency_mhz, ap.channel);
                        row.rssi = std::to_string(ap.rssi);
                        apply_wifi_row_meta(row, ap);
                        const int freq = ap.frequency_mhz > 0 ? ap.frequency_mhz : channel_freq(ap.channel);
                        row.details = {
                            {"SSID", row.name},
                            {"MAC", shown(ap.bssid)},
                            {"BSSID", shown(ap.bssid)},
                            {N_("Device"), row.mark},
                            {N_("Vendor"), shown(row.vendor)},
                            {N_("Confidence"), row.confidence},
                            {N_("Channel"), row.channel},
                            {"GHz", row.band.empty() ? "—" : row.band},
                            {"RSSI", sfmt("%d dBm", ap.rssi)},
                            {N_("Security"), ap.auth_detail.empty() ? auth : ap.auth_detail},
                            {"PMF", pmf_text(ap.pmf)},
                            {N_("Sec mark"), sec_mark(ap)},
                            {"WPS", ap.wps.empty() ? "—" : ap.wps},
                            {"BSS Load", ap.bss_load.empty() ? "—" : ap.bss_load},
                            {"Gen", ap.generation.empty() ? "—" : ap.generation},
                            {N_("Seen"), std::to_string(s.hits)},
                            {N_("Latitude"), s.located ? sfmt("%.5f", s.lat) : "0"},
                            {N_("Longitude"), s.located ? sfmt("%.5f", s.lon) : "0"},
                            {"GPS", fix.status_note},
                        };
                        s.row = std::move(row);
                        const std::string pmf = pmf_text(ap.pmf);
                        if (!wifi_bss_stale(ap)) {
                            write_row(ap.bssid.empty() ? id : ap.bssid, ap.ssid, auth, fix.datetime, ap.channel, freq,
                                      ap.rssi, fix, "", "WIFI", pmf == "—" ? std::string() : pmf);
                            if (!session_id.empty())
                                store.add_wifi(session_id, fix.datetime, ap, auth, st, fix.lat, fix.lon);
                        }
                        if (is_new) beep_if(cfg.beep_on_new);
                    }
                }
                if (cancel) break;
                if (mode == "ble" || mode == "both") {
                    std::vector<platform::BleDevice> devices;
                    std::string err;
                    if (platform::ble_scan_once(devices, err, 3, cancel_ptr(cancel)) || !devices.empty()) {
                        refresh_fix();
                        for (const auto& d : devices) {
                            if (d.address.empty()) continue;
                            const std::string key = "b:" + d.address;
                            Seen& s = seen[key];
                            const bool is_new = s.hits == 0;
                            ++s.hits;
                            s.rssi = d.rssi;
                            if (is_new || d.rssi > s.best) s.best = d.rssi;
                            s.last = fix.datetime;
                            if (is_new) s.first = s.last;
                            screen::WardriveRow row;
                            row.key = key;
                            row.name = d.name.empty() ? d.address : d.name;
                            row.channel = "-";
                            row.band = "2.4";
                            row.rssi = std::to_string(d.rssi);
                            apply_ble_row_meta(row, d);
                            row.details = {
                                {N_("Name"), shown(d.name)},
                                {"MAC", d.address},
                                {N_("Address"), d.address},
                                {N_("Device"), row.mark},
                                {N_("Vendor"), shown(row.vendor)},
                                {N_("Confidence"), row.confidence},
                                {"GHz", "2.4"},
                                {"RSSI", sfmt("%d dBm", d.rssi)},
                                {N_("Mfg"), shown(d.mfg_hex)},
                                {N_("Seen"), std::to_string(s.hits)},
                                {"Addr", d.addr_type.empty() ? "—" : d.addr_type},
                                {"Adv", d.adv_type.empty() ? "—" : d.adv_type},
                                {"TX", d.tx_power.empty() ? "—" : d.tx_power},
                                {"GPS", fix.status_note},
                            };
                            s.row = std::move(row);
                            // The WiGLE CSV has no services column; keep the drone verdict in AuthMode.
                            const auto tag = platform::classify_ble(d);
                            const std::string auth = platform::is_drone(tag) ? "BLE " + tag.tag : "BLE"; // i18n-ignore: CSV value
                            const std::string mfgr = tools::ble_company_id(d.mfg_hex);
                            write_row(d.address, d.name, auth, fix.datetime, 0, 2402, d.rssi, fix, mfgr, "BLE", "");
                            if (!session_id.empty())
                                store.add_ble(session_id, fix.datetime, d, st, fix.lat, fix.lon);
                            if (is_new) beep_if(cfg.beep_on_new);
                        }
                    }
                }
                sweeps++;
                publish();
                out.flush();

                // The GPS word stays English: the list screen turns it into the coloured chip.
                status(fix.status_note + "  " +
                       sfmt(tr("sats %d/%d  rows %u  wifi %u  ble %u  uniq %zu  sw %u  %.2fkm%s%s"), st.sats, st.sats_in_view,
                            wifi_logged + ble_logged + flags, wifi_logged, ble_logged, unique.size(), sweeps,
                            distance_m / 1000.0, ctrls->pause_log ? tr(" PAUSE") : "",
                            ctrls->wifi_stopped ? tr(" WIFI-OFF") : ""));

                if (cfg.stats_enabled && stats &&
                    std::chrono::steady_clock::now() - last_stats >
                        std::chrono::seconds(std::max(10, cfg.stats_interval_s))) {
                    last_stats = std::chrono::steady_clock::now();
                    stats << "tick,—," << (wifi_logged + ble_logged) << ',' << wifi_logged << ',' << ble_logged
                          << ',' << unique.size() << ",-\n";
                    stats.flush();
                }

                if (!sleep_cancel(cancel, cfg.scan_delay_ms)) break;
            }

            out.flush();
            pcap.stop();
            if (!session_id.empty()) store.end_session(session_id, tools::wigle_first_seen({}, {}));
            std::error_code fec;
            const auto bytes = fs::file_size(out_path, fec);
            if (stats) {
                stats << "exit,—," << (wifi_logged + ble_logged) << ',' << wifi_logged << ',' << ble_logged << ','
                      << unique.size() << ",-\n";
            }
            session.stop();
            if (ctrls->blank_pct >= 0) platform::write_brightness_percent(ctrls->blank_pct.load());

            auto add = [&](const char* text, auto... value) {
                summary->file += sfmt(text, value...) + "\n";
                summary->shown += sfmt(tr(text), value...) + "\n";
            };
            add(N_("File: %s"), fname.c_str());
            add(N_("Rows: %u"), wifi_logged + ble_logged + flags);
            add("WiFi: %u  BLE: %u", wifi_logged, ble_logged); // i18n-ignore: names
            add(N_("Unique: %zu"), unique.size());
            add(N_("Sweeps: %u"), sweeps);
            add(N_("Dist: %.2f km"), distance_m / 1000.0);
            add(N_("Blocked: %u"), blocked);
            if (write_errs) add("Write errs: %u", write_errs); // i18n-ignore: error
            add(N_("On disk: %ju B"), static_cast<uintmax_t>(bytes));
            if (wifi_logged + ble_logged == 0) add(N_("\nWarning: header-only / no rows"));
            if (bytes < 200) add(N_("Warning: file looks too small"));
            status(sfmt(tr("Saved %s"), fname.c_str()));
        },
        std::move(on_key), std::move(on_done));

    scr->set_column_headers(N_("CH"), "dBm", N_("Device"));
    scr->set_show_band(true);
    if (ui::kLarge) scr->set_discard_prompt([summary]() { summary->discard = true; });
    auto* raw = scr.get();
    scr->set_tab_menu([ctrls, gps_snap, raw]() {
        std::vector<view::widgets::ContextAction> acts;
        // i18n: max 168 px at 14
        acts.push_back({tr("Reconnect GPS"), view::ICON_CH_GPS, [ctrls]() { ctrls->reconnect_gps = true; }});
        const auto hw = load_hardware();
        auto pick = [ctrls](const char* id) {
            write_text_file(gps_file("hardware.txt"), std::string(id) + "\n");
            ctrls->reconnect_gps = true;
        };
        if (platform::kDevice.has_cap_power_rails) { // module choice only switches power rails
            acts.push_back({"Unit GPS v1.1 / GPS SMA", view::ICON_CH_GPS, [pick]() { pick("unit_v11"); }}); // i18n-ignore: product name
            acts.back().active = hw == platform::GpsHardware::UnitGpsV11;
            acts.push_back({"LoRa Cap GNSS", view::ICON_CH_GPS, [pick]() { pick("cap_lora"); }}); // i18n-ignore: product name
            acts.back().active = hw == platform::GpsHardware::CapLoRa;
        } else {
            for (auto& a : view::widgets::gps_source_actions([ctrls]() { ctrls->reconnect_gps = true; }))
                acts.push_back(std::move(a));
        }
        const std::string saved_iface = load_wifi_iface();
        std::string ierr;
        const auto ifaces = platform::wifi_scan_ifaces(ierr);
        auto pick_iface = [](const std::string& name) {
            write_text_file(gps_file("wifi_iface.txt"), name.empty() ? std::string("\n") : name + "\n");
        };
        // i18n: max 168 px at 14
        acts.push_back({tr("Wi-Fi default"), view::ICON_CH_WIFI, [pick_iface]() { pick_iface(""); }});
        acts.back().active = saved_iface.empty();
        bool iface_listed = saved_iface.empty();
        for (const auto& name : ifaces) {
            if (name == saved_iface) iface_listed = true;
            acts.push_back({name, view::ICON_CH_WIFI, [pick_iface, name]() { pick_iface(name); }});
            acts.back().active = name == saved_iface;
        }
        if (!saved_iface.empty() && !iface_listed) {
            // i18n: max 168 px at 14
            acts.push_back({sfmt(tr("%s missing"), saved_iface.c_str()), nullptr, []() {}});
            acts.back().active = true;
            acts.back().enabled = false;
        } else if (ifaces.empty()) {
            acts.push_back({ierr.empty() ? tr("No Wi-Fi adapter") : ierr, nullptr, []() {}});
            acts.back().enabled = false;
        }
        // i18n: max 168 px at 14
        acts.push_back({tr("Current satellites"), view::ICON_COMPASS, [gps_snap, raw]() {
                            if (!raw) return;
                            platform::GpsSessionState st;
                            {
                                std::lock_guard<std::mutex> lock(gps_snap->mu);
                                st = gps_snap->st;
                            }
                            std::vector<std::pair<std::string, std::string>> fields;
                            auto add = [&](const std::string& k, const std::string& v) {
                                fields.push_back({k, v});
                            };
                            add(N_("Source"), st.open ? (st.source_label.empty() ? st.path : st.source_label)
                                                  : tr("not connected"));
                            add(N_("Hardware"), st.hardware_label.empty() ? "—" : st.hardware_label);
                            add(N_("Fix"), st.valid ? tr("yes") : tr("no"));
                            add(N_("Quality"), std::to_string(st.quality));
                            add(N_("Sats used"), std::to_string(st.sats));
                            add(N_("Sats view"), std::to_string(st.sats_in_view));
                            add("HDOP", sfmt("%.1f", st.hdop < 0 ? 0.0 : st.hdop));
                            add(N_("Age"), sfmt("%u ms", st.age_ms == 0xFFFFFFFFu ? 0u : st.age_ms));
                            add(N_("Altitude"), sfmt("%.1f m", st.alt_m));
                            add("UTC", st.time_utc.empty() ? "—" : st.time_utc);
                            add(N_("Latitude"), st.valid ? sfmt("%.5f", st.lat) : "—");
                            add(N_("Longitude"), st.valid ? sfmt("%.5f", st.lon) : "—");
                            if (!st.path.empty()) add(N_("Path"), st.path);
                            add(N_("Baud"), std::to_string(st.baud));
                            add(N_("Bytes"), std::to_string(st.bytes));
                            add(N_("Sentences"), std::to_string(st.sentences));
                            if (!st.last_talker.empty()) add(N_("Talker"), st.last_talker);
                            if (!st.open_result.empty()) add(N_("Port"), st.open_result);
                            if (!st.last_error.empty()) add(N_("Error"), st.last_error);
                            raw->show_stats_grid(tr("GPS satellites"), std::move(fields));
                        }});
        // i18n: max 168 px at 14
        acts.push_back({tr("Blank display"), view::ICON_MOON, [raw]() {
                            if (raw) raw->request_display_blank();
                        }});
        return acts;
    });
    return scr;
}

// After live screen returns, show summary if present — handled by opening GpsLive with stage summary
// via a shared path: make_live itself returns WardriveScreen; tool dispatcher shows summary via
// GpsLive stage "summary" is not automatic. Instead wrap: when mode run finishes user presses Esc
// and we open an info doc. WardriveScreen leave goes back — so stash summary in a config file.
// Simpler: write summary to gps/last_summary.txt and open it when GpsScan* returns... can't.
// Use ToolId stage after: worker writes last_summary.txt; Key Esc already leaves. Add a menu
// entry "Last summary". Better: make_scan opens live, and we also register that Esc path in
// WardriveScreen can't open another tool easily.
// Practical approach: write last_summary.txt; when opening Scan again or from Wardriving menu
// show nothing. After leave, user can open View Captures. Plan asks for summary card on exit.
// Patch: custom leave via KeyFn 'q' that sets cancel — WardriveScreen Esc calls leave().
// We'll write last_summary and have make_scan return a chained screen using a wrapper.
// Easiest UX matching plan: after WardriveScreen destructor... can't.
// Use GpsLive stage run then when opened with empty stage after run — no.
// I'll make Scan tools open live, and on worker end write last_summary.txt; make_wardriving_menu
// can show "Last session" entry. Also open summary via nav when key 'q' — but Esc doesn't.
// Extend WardriveScreen worker_done: when flush sees done, if summary file exists, we could
// change leave to open summary. Add optional on_done callback to WardriveScreen.

Screen make_scan(VM& vm, AssetManager& assets, const char* mode) {
    // Write summary to file; show as Doc after by using a two-step: run live as stage "run",
    // then stage "done" reads summary. User must Esc from live first which goes back to menu.
    // Plan: "on exit show a summary card". Implement by making WardriveScreen call an optional
    // DoneFn. Quick patch to wardrive_screen.
    return make_live(vm, assets, mode);
}

// --- Recon -------------------------------------------------------------------
// Continuous Wi-Fi + BLE scan that identifies/guesses each device from its MAC
// vendor and BLE advert (router / phone / AirTag / Flipper / Tile / SmartTag …),
// stamping GPS when present. Runs until the user leaves. Uses the shared
// WardriveScreen list/detail view; the guessed type is the row's badge.

Screen make_recon(VM& vm, AssetManager& assets) {
    auto screen = std::make_unique<screen::WardriveScreen>(
        vm, assets, tr("Recon"), N_("Device"),
        [cve = app::cve_data(assets), cve_cache = std::map<std::string, int>{}](
            Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
            const screen::WardriveScreen::StatusFn& status) mutable {
            // Known-exploited CVEs for a device's vendor (cached per vendor token).
            auto cve_for = [&](const std::string& vendor) -> std::string {
                const std::string tok = tools::cve_vendor_token(vendor);
                if (tok.empty()) return "-";
                auto it = cve_cache.find(tok);
                const int n = it != cve_cache.end() ? it->second
                                                    : (cve_cache[tok] = tools::cve_count(cve, tok));
                return n > 0 ? std::to_string(n) : "-";
            };
            platform::GpsSession session;
            std::string gerr;
            const bool gps_ok = start_gps_session(session, gerr);

            const std::string recon_dir = tools::data_dir("recon") + "/scans";
            std::error_code rec;
            fs::create_directories(recon_dir, rec);
            const std::time_t rt = std::time(nullptr);
            std::tm rtm{};
            localtime_r(&rt, &rtm);
            char rstamp[32];
            std::snprintf(rstamp, sizeof(rstamp), "%04d%02d%02d_%02d%02d%02d", rtm.tm_year + 1900, rtm.tm_mon + 1,
                          rtm.tm_mday, rtm.tm_hour, rtm.tm_min, rtm.tm_sec);
            const std::string recon_path = recon_dir + "/recon_" + rstamp + ".csv";
            std::ofstream recon_out(recon_path, std::ios::binary | std::ios::trunc);
            if (recon_out) {
                recon_out << "Radio,Type,Device,MAC,Vendor,SSID,BSSID,Channel,RSSI,Security,PMF,Hidden,"
                             "Name,Address,Services,Mfg,Latitude,Longitude,FirstSeen,CVE,Confidence,Seen\n";
                recon_out.flush();
            }

            CaptureStore store;
            std::string dberr;
            std::string session_id;
            if (store.open(dberr)) {
                session_id = store.begin_session("recon", app_version(), load_wifi_iface(), load_hardware_raw(),
                                                 read_text_file(gps_file("wardriverconfig.txt")),
                                                 tools::wigle_first_seen({}, {}));
            }
            auto last_track = std::chrono::steady_clock::now() - std::chrono::seconds(2);

            struct Seen {
                int rssi{-127};
                int best{-127};
                int hits{0};
                bool identified{false};
                std::string revealed_ssid;  // sticky once any scan reports a name for this BSSID
                bool ever_hidden{false};
                screen::WardriveRow row;
            };
            std::map<std::string, Seen> seen;
            // PassiveSSID→SSID memory for the session (passive; no probes / deauth).
            std::map<std::string, std::string> ssid_by_bssid;
            uint32_t sweeps = 0, wifi_n = 0, ble_n = 0;

            auto shown = [](const std::string& s) { return s.empty() ? std::string("—") : s; };
            // A tag counts as "identified" when it names a device kind, not just
            // a generic access point / BLE blob.
            auto is_ident = [](const std::string& tag) { return tag != "BLE" && tag != "AP"; }; // i18n-ignore: badge ids

            auto write_recon = [&](const std::vector<std::string>& cols) {
                if (!recon_out) return;
                for (size_t i = 0; i < cols.size(); ++i) {
                    if (i) recon_out << ',';
                    recon_out << tools::csv_quote_field(cols[i]);
                }
                recon_out << '\n';
            };

            while (!cancel) {
                std::string clat, clon, gnote = "no GPS", shown_note = gnote; // i18n-ignore: gnote goes into the CSV
                platform::GpsSessionState st{};
                std::string when = tools::wigle_first_seen({}, {});
                auto refresh_gps = [&]() {
                    if (!gps_ok) return;
                    st = session.state();
                    when = tools::wigle_first_seen(st.date_utc, st.time_utc);
                    if (st.valid && st.age_ms < 15000) {
                        clat = tools::fmt_coord(st.lat);
                        clon = tools::fmt_coord(st.lon);
                        gnote = sfmt(N_("fix %d sats"), st.sats);
                        shown_note = "fix " + sfmt(tr("%d sats"), st.sats); // i18n-ignore: the list screen translates the first word
                    } else {
                        clat.clear();
                        clon.clear();
                        gnote = sfmt(N_("no fix (%d sats)"), st.sats_in_view);
                        shown_note = "no fix (" + sfmt(tr("%d sats"), st.sats_in_view) + ")"; // i18n-ignore: the list screen translates the first word
                    }
                    if (!session_id.empty() &&
                        std::chrono::steady_clock::now() - last_track >= std::chrono::seconds(1)) {
                        store.add_gps(session_id, when, st);
                        last_track = std::chrono::steady_clock::now();
                    }
                };
                refresh_gps();

                {
                    std::string err;
                    const auto aps = platform::wifi_scan(err, cancel_ptr(cancel), load_wifi_iface());
                    refresh_gps();
                    // First pass: learn any names nmcli returned this sweep.
                    for (const auto& ap : aps) {
                        if (ap.bssid.empty() || ap.ssid.empty()) continue;
                        ssid_by_bssid[ap.bssid] = ap.ssid;
                    }
                    for (const auto& ap : aps) {
                        const std::string id = ap.bssid.empty() ? ap.ssid : ap.bssid;
                        if (id.empty()) continue;
                        const std::string key = "w:" + id;
                        Seen& s = seen[key];
                        const bool is_new = s.hits == 0;
                        ++s.hits;
                        s.rssi = ap.rssi;
                        if (is_new || ap.rssi > s.best) s.best = ap.rssi;
                        if (ap.ssid.empty()) s.ever_hidden = true;
                        if (!ap.ssid.empty()) {
                            s.revealed_ssid = ap.ssid;
                        } else if (s.revealed_ssid.empty() && !ap.bssid.empty()) {
                            const auto it = ssid_by_bssid.find(ap.bssid);
                            if (it != ssid_by_bssid.end()) s.revealed_ssid = it->second;
                        } else if (!s.revealed_ssid.empty() && !ap.bssid.empty()) {
                            ssid_by_bssid[ap.bssid] = s.revealed_ssid;
                        }
                        const auto tag = platform::classify_wifi(ap);
                        s.identified = is_ident(tag.tag);
                        screen::WardriveRow row;
                        row.key = key;
                        // Once a later scan (or same-sweep BSSID match) names it, show the SSID
                        // normally — no special badge for the reveal itself.
                        row.name = s.revealed_ssid.empty() ? N_("(hidden)") : s.revealed_ssid;
                        row.channel = ap.channel < 0 ? "-" : std::to_string(ap.channel);
                        row.rssi = std::to_string(ap.rssi);
                        apply_wifi_row_meta(row, ap);
                        const char* hidden_state =
                            !s.ever_hidden ? N_("no") : (s.revealed_ssid.empty() ? N_("yes") : N_("revealed"));
                        const std::string sec = ap.auth_detail.empty()
                                                    ? (ap.security_raw.empty() ? ap.security : ap.security_raw)
                                                    : ap.auth_detail;
                        row.details = {
                            {N_("Type"), tag.label},
                            {N_("Device"), row.mark},
                            {"MAC", shown(ap.bssid)},
                            {N_("Vendor"), shown(tag.vendor)},
                            {N_("Confidence"), std::to_string(tag.confidence) + "%"},
                            {N_("Radio"), "Wi-Fi"},
                            {"CVE", cve_for(tag.vendor)},
                            {"SSID", row.name},
                            {N_("Hidden"), hidden_state},
                            {"BSSID", shown(ap.bssid)},
                            {N_("Channel"), row.channel},
                            {"RSSI", sfmt("%d dBm", ap.rssi)},
                            {N_("Security"), sec},
                            {"PMF", pmf_text(ap.pmf)},
                            {N_("Seen"), std::to_string(s.hits)},
                            {"FirstSeen", when},
                            {"GPS", gnote},
                        };
                        if (!clat.empty()) {
                            row.details.push_back({N_("Latitude"), clat});
                            row.details.push_back({N_("Longitude"), clon});
                        }
                        s.row = std::move(row);
                        if (!wifi_bss_stale(ap)) {
                            write_recon({"Wi-Fi", tag.label, row.mark, ap.bssid, tag.vendor, row.name, ap.bssid,
                                         row.channel, std::to_string(ap.rssi), sec, pmf_text(ap.pmf), hidden_state, "",
                                         "", "", "", clat, clon, when, cve_for(tag.vendor),
                                         std::to_string(tag.confidence) + "%", std::to_string(s.hits)});
                            if (!session_id.empty())
                                store.add_wifi(session_id, when, ap, sec, st, clat.empty() ? 0 : st.lat,
                                               clon.empty() ? 0 : st.lon);
                        }
                        if (is_new) ++wifi_n;
                    }
                }
                if (cancel) break;

                {
                    std::vector<platform::BleDevice> devices;
                    std::string err;
                    if (platform::ble_scan_once(devices, err, 3, cancel_ptr(cancel)) || !devices.empty()) {
                        refresh_gps();
                        for (const auto& d : devices) {
                            if (d.address.empty()) continue;
                            const std::string key = "b:" + d.address;
                            Seen& s = seen[key];
                            const bool is_new = s.hits == 0;
                            ++s.hits;
                            s.rssi = d.rssi;
                            if (is_new || d.rssi > s.best) s.best = d.rssi;
                            const auto tag = platform::classify_ble(d);
                            s.identified = is_ident(tag.tag);
                            screen::WardriveRow row;
                            row.key = key;
                            row.name = d.name.empty() ? d.address : d.name;
                            row.channel = "-";
                            row.rssi = std::to_string(d.rssi);
                            apply_ble_row_meta(row, d);
                            row.details = {
                                {N_("Type"), tag.label},
                                {N_("Device"), row.mark},
                                {"MAC", d.address},
                                {N_("Vendor"), shown(tag.vendor)},
                                {N_("Confidence"), std::to_string(tag.confidence) + "%"},
                                {N_("Radio"), "BLE"},
                                {"CVE", cve_for(tag.vendor)},
                                {N_("Name"), shown(d.name)},
                                {N_("Address"), d.address},
                                {"RSSI", sfmt("%d dBm", d.rssi)},
                                {N_("Services"), shown(d.services)},
                                {N_("Mfg"), shown(d.mfg_hex)},
                                {N_("Seen"), std::to_string(s.hits)},
                                {"FirstSeen", when},
                                {"GPS", gnote},
                            };
                            if (!clat.empty()) {
                                row.details.push_back({N_("Latitude"), clat});
                                row.details.push_back({N_("Longitude"), clon});
                            }
                            s.row = std::move(row);
                            write_recon({"BLE", tag.label, row.mark, d.address, tag.vendor, "", "", "-",
                                         std::to_string(d.rssi), "", "", "", d.name, d.address, d.services, d.mfg_hex,
                                         clat, clon, when, cve_for(tag.vendor), std::to_string(tag.confidence) + "%",
                                         std::to_string(s.hits)});
                            if (!session_id.empty())
                                store.add_ble(session_id, when, d, st, clat.empty() ? 0 : st.lat,
                                              clon.empty() ? 0 : st.lon);
                            if (is_new) ++ble_n;
                        }
                    }
                }
                ++sweeps;
                if (recon_out) recon_out.flush();

                std::vector<const Seen*> order;
                uint32_t ident = 0;
                for (const auto& kv : seen) {
                    order.push_back(&kv.second);
                    if (kv.second.identified) ++ident;
                }
                std::sort(order.begin(), order.end(), [](const Seen* a, const Seen* b) {
                    if (a->rssi != b->rssi) return a->rssi > b->rssi;
                    return a->row.name < b->row.name;
                });
                std::vector<screen::WardriveRow> rows;
                for (const Seen* s : order) {
                    rows.push_back(s->row);
                    if (rows.size() >= 150) break;
                }
                set_rows(std::move(rows));

                status(shown_note + "  " +
                       sfmt(tr("wifi %u  ble %u  ident %u  sweeps %u"), wifi_n, ble_n, ident, sweeps));

                if (!sleep_cancel(cancel, 400)) break;
            }
            if (recon_out) recon_out.flush();
            if (!session_id.empty()) store.end_session(session_id, tools::wigle_first_seen({}, {}));
            session.stop();
        });
    auto* raw = screen.get();
    // Selecting a device: Details, plus its vendor's known-exploited CVEs (opens Pocket CVSS).
    screen->set_row_menu([&vm, raw](const screen::WardriveRow& row)
                             -> std::vector<view::widgets::ContextAction> {
        std::string vendor, cve;
        for (const auto& kv : row.details) {
            if (kv.first == "Vendor") vendor = kv.second; // i18n-ignore: stored label
            else if (kv.first == "CVE") cve = kv.second;
        }
        std::vector<view::widgets::ContextAction> acts;
        // i18n: max 168 px at 14
        acts.push_back({tr("Details"), view::ICON_INFO, [raw]() { raw->show_details(); }});
        const std::string tok = tools::cve_vendor_token(vendor);
        if (!tok.empty() && cve != "-" && !cve.empty()) {
            // i18n: max 168 px at 14
            acts.push_back({sfmt(tr("CVE findings (%s)"), cve.c_str()), view::ICON_MAGNIFYING_GLASS,
                            [&vm, tok]() { nav(vm, ToolId::PocketCvss, "results", tok); }});
        }
        return acts;
    });
    screen->set_column_headers(N_("CH"), "dBm", N_("Device"));
    return screen;
}

// --- Site Survey -------------------------------------------------------------

Screen make_site_survey(VM& vm, AssetManager& assets, const Stage& st) {
    if (st.name == "help") {
        return make_info(vm, assets,
                         tr("Site Survey Help"),
                         tr("Channel airtime survey with GPS stamps.\n\n"
                         "Writes CSV under captures/:\n"
                         "  survey_<timestamp>.csv\n\n"
                         "Columns:\n"
                         "  time,lat,lon,alt,ch,load_pct,peak_rssi,ap_count\n\n"
                         "load_pct is n/a on Zero (no promiscuous airtime).\n"
                         "Without a fix, lat/lon are 0.\n"
                         "Esc stops and saves.\n"
                         "Distinct from Wardriving (WiGLE AP rows)."));
    }
    if (st.name == "start") {
        return make_run(vm, assets, tr("Site Survey"), [](Cancel& cancel, const Log& log, const Status& status) {
            platform::GpsSession session;
            std::string err;
            (void)start_gps_session(session, err);
            const std::string dir = captures_dir();
            const auto now = std::chrono::system_clock::now();
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
            const std::string path = (fs::path(dir) / sfmt("survey_%lld.csv", (long long)ms)).string();
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            if (!out) {
                log("Create CSV fail");  // i18n-ignore: error
                return;
            }
            out << "time,lat,lon,alt,ch,load_pct,peak_rssi,ap_count\n";
            int rows = 0;
            while (!cancel) {
                const auto st = session.state();
                std::string werr;
                const auto aps = platform::wifi_scan(werr, cancel_ptr(cancel));
                struct ChAgg {
                    int peak{-127};
                    int count{0};
                };
                std::map<int, ChAgg> by_ch;
                for (const auto& ap : aps) {
                    if (ap.channel < 0) continue;
                    auto& a = by_ch[ap.channel];
                    a.count++;
                    if (ap.rssi > a.peak) a.peak = ap.rssi;
                }
                const double lat = st.valid ? st.lat : 0;
                const double lon = st.valid ? st.lon : 0;
                const double alt = st.valid ? st.alt_m : 0;
                const std::string t = st.time_utc.empty() ? std::to_string(ms + rows) : st.time_utc;
                for (const auto& kv : by_ch) {
                    out << t << ',' << lat << ',' << lon << ',' << alt << ',' << kv.first << ",n/a," << kv.second.peak
                        << ',' << kv.second.count << '\n';
                    rows++;
                }
                if (by_ch.empty()) {
                    out << t << ',' << lat << ',' << lon << ',' << alt << ",0,n/a,-127,0\n";
                    rows++;
                }
                out.flush();
                status(sfmt(tr("ch groups %zu  rows %d"), by_ch.size(), rows));
                if (!sleep_cancel(cancel, 1000)) break;
            }
            session.stop();
            log(sfmt("Saved %d rows", rows));  // i18n-ignore: log line
            log(path);
        });
    }
    std::vector<MenuEntry> e;
    e.push_back({tr("Help"), [&vm]() { nav(vm, ToolId::GpsSiteSurvey, "help"); }});
    e.push_back({tr("Start"), [&vm]() { nav(vm, ToolId::GpsSiteSurvey, "start"); }});
    return make_options(vm, assets, tr("Site Survey"), std::move(e));
}

// --- GPS Tracker -------------------------------------------------------------

Screen make_tracker(VM& vm, AssetManager& assets) {
    return std::make_unique<screen::InfoScreen>(
        vm, assets, tr("GPS Track"),
        [](Cancel& cancel, const screen::InfoScreen::PublishFn& publish) {
            platform::GpsSession session;
            std::string err;
            if (!start_gps_session(session, err)) {
                screen::InfoScreen::Fields fields;
                fields.push_back({N_("Error"), err.empty() ? "No GPS on desktop" : err});  // i18n-ignore: error
                fields.push_back({N_("Hardware"), platform::gps_hardware_label(load_hardware())});
                if (platform::kDevice.has_cap_power_rails) {
                    fields.push_back({N_("Run"), "sudo -n /usr/lib/kvxputerzero/sysfs-led grove_5v_out 1"});  // i18n-ignore: command
                    fields.push_back({N_("Also"), "stop scrolld; Hardware=Unit GPS v1.1"});  // i18n-ignore: troubleshooting
                } else {
                    fields.push_back({N_("Try"), tr("Plug in a USB GPS (ttyACM / ttyUSB) or start gpsd")});
                }
                publish(std::move(fields), "power", view::StatusPillKind::Error);
                while (!cancel) sleep_cancel(cancel, 400);
                return;
            }
            std::string filename;
            std::ofstream gpx;
            bool header = false;
            int points = 0;
            double distance = 0;
            double cur_lat = 0, cur_lon = 0;
            bool have_pos = false;
            auto last_pt = std::chrono::steady_clock::now() - std::chrono::seconds(10);
            auto last_byte_check = std::chrono::steady_clock::now();
            uint64_t last_bytes = 0;
            int idle_secs = 0;

            auto close_gpx = [&]() {
                if (!gpx) return;
                gpx << "    </trkseg>\n  </trk>\n</gpx>\n";
                gpx.close();
            };

            while (!cancel) {
                const auto st = session.state();
                if (st.bytes != last_bytes) {
                    last_bytes = st.bytes;
                    idle_secs = 0;
                    last_byte_check = std::chrono::steady_clock::now();
                } else if (std::chrono::steady_clock::now() - last_byte_check > std::chrono::seconds(1)) {
                    last_byte_check = std::chrono::steady_clock::now();
                    idle_secs++;
                }
                if (idle_secs >= 8 && st.bytes == 0) {
                    screen::InfoScreen::Fields fields;
                    fields.push_back({N_("Error"), "No UART data"});  // i18n-ignore: error
                    fields.push_back({N_("Hint"), tr("Config > GPS Hardware + Unit GPS")});
                    fields.push_back({N_("Also"), "stop scrolld / set Source NMEA"});  // i18n-ignore: troubleshooting
                    publish(std::move(fields), N_("NOFIX"), view::StatusPillKind::Error);
                    break;
                }

                const bool fresh = st.valid && st.age_ms < 5000;
                if (fresh && std::chrono::steady_clock::now() - last_pt >= std::chrono::seconds(2)) {
                    if (have_pos) distance += haversine_m(cur_lat, cur_lon, st.lat, st.lon);
                    cur_lat = st.lat;
                    cur_lon = st.lon;
                    have_pos = true;
                    last_pt = std::chrono::steady_clock::now();
                    if (filename.empty() && !st.date_utc.empty() && st.date_utc.size() >= 4) {
                        int year = 0;
                        try {
                            year = std::stoi(st.date_utc.substr(0, 4));
                        } catch (...) {
                        }
                        if (year >= 2020) {
                            // YYMMDD_HHMMSS_gps_tracker.gpx
                            std::string ts = st.date_utc.substr(2, 2) + st.date_utc.substr(5, 2) +
                                             st.date_utc.substr(8, 2);
                            std::string tm = "000000";
                            if (st.time_utc.size() >= 8) {
                                tm.clear();
                                for (char c : st.time_utc) {
                                    if (std::isdigit(static_cast<unsigned char>(c))) tm.push_back(c);
                                }
                                if (tm.size() > 6) tm = tm.substr(0, 6);
                                while (tm.size() < 6) tm.push_back('0');
                            }
                            filename = ts + "_" + tm + "_gps_tracker.gpx";
                        }
                    }
                    if (filename.empty()) {
                        const std::time_t t = std::time(nullptr);
                        std::tm tmv{};
                        gmtime_r(&t, &tmv);
                        char buf[64];
                        std::strftime(buf, sizeof(buf), "%y%m%d_%H%M%S_gps_tracker.gpx", &tmv);
                        filename = buf;
                    }
                    if (!header) {
                        gpx.open((fs::path(tracks_dir()) / filename).string(), std::ios::binary | std::ios::trunc);
                        if (gpx) {
                            gpx << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
                            gpx << "<gpx version=\"1.1\" creator=\"kvxputerzero\" "
                                   "xmlns=\"http://www.topografix.com/GPX/1/1\">\n"; // i18n-ignore: file text
                            gpx << "  <trk>\n    <name>kvxputerzero Route</name>\n    <trkseg>\n";
                            header = true;
                        }
                    }
                    if (gpx) {
                        gpx << sfmt("      <trkpt lat=\"%.7f\" lon=\"%.7f\">\n", st.lat, st.lon);
                        gpx << sfmt("        <ele>%.1f</ele>\n", st.alt_m);
                        gpx << "        <time>" << tools::gpx_time_utc(st.date_utc, st.time_utc) << "</time>\n";
                        if (st.hdop > 0) gpx << sfmt("        <hdop>%.1f</hdop>\n", st.hdop);
                        gpx << sfmt("        <sat>%d</sat>\n", st.sats);
                        gpx << "      </trkpt>\n";
                        gpx.flush();
                        points++;
                    }
                }

                screen::InfoScreen::Fields fields;
                fields.push_back({N_("Hardware"), st.hardware_label.empty()
                                                     ? platform::gps_hardware_label(load_hardware())
                                                     : st.hardware_label});
                fields.push_back({"UART", sfmt("%s @ %d", st.path.c_str(), st.baud)});
                fields.push_back({N_("Port"), st.open_result.empty() ? st.source_label : st.open_result});
                fields.push_back({N_("Chars / NMEA"), sfmt("%llu / %llu", (unsigned long long)st.bytes,
                                                      (unsigned long long)st.sentences)});
                fields.push_back({N_("Sats used/view"), sfmt("%d / %d", st.sats, st.sats_in_view)});
                fields.push_back({N_("Fix quality"), std::to_string(st.quality)});
                fields.push_back({N_("RMC status"), std::string(1, st.rmc_status)});
                if (st.valid) {
                    fields.push_back({N_("Latitude"), sfmt("%.6f", st.lat)});
                    fields.push_back({N_("Longitude"), sfmt("%.6f", st.lon)});
                } else {
                    fields.push_back({N_("Fix"), tr("No fix yet")});
                    fields.push_back({N_("Hint"), st.sats <= 0 ? tr("Need clear sky") : tr("Acquiring...")});
                }
                if (!st.date_utc.empty()) fields.push_back({N_("Date"), st.date_utc});
                else fields.push_back({N_("Date/Time"), tr("Waiting...")});
                fields.push_back({N_("Time"), st.time_utc.empty() ? "—" : st.time_utc});
                fields.push_back({"HDOP", st.hdop < 0 ? "—" : sfmt("%.1f", st.hdop)});
                fields.push_back({N_("Altitude"), sfmt("%.1f", st.alt_m)});
                fields.push_back({N_("NMEA ok/bad"), sfmt("%llu / %llu", (unsigned long long)st.checksum_ok,
                                                     (unsigned long long)st.checksum_bad)});
                if (points > 0) {
                    fields.push_back({N_("Track points"), std::to_string(points)});
                    fields.push_back({N_("Distance"), sfmt("%.2f km", distance / 1000.0)});
                    fields.push_back({N_("File"), filename});
                }
                fields.push_back({N_("Keys"), tr("Esc exit")});

                std::string pill = N_("NOFIX");
                view::StatusPillKind kind = view::StatusPillKind::Missing;
                if (st.valid) {
                    pill = N_("FIX");
                    kind = view::StatusPillKind::Ok;
                } else if (st.sats > 0 || st.bytes > 0) {
                    pill = N_("ACQ");
                    kind = view::StatusPillKind::Busy;
                }
                publish(std::move(fields), pill, kind);
                sleep_cancel(cancel, 400);
            }
            close_gpx();
            session.stop();
        });
}

} // namespace

std::unique_ptr<screen::KvxScreen> make_gps_tool_screen(viewmodel::BaseViewModel& vm, AssetManager& assets,
                                                        model::ToolId id, const std::string& param) {
    const Stage st = parse_stage(param);
    switch (id) {
    case ToolId::GpsMap: return std::make_unique<screen::MapScreen>(vm, assets);
    case ToolId::GpsWardrivingMenu: return make_wardriving_menu(vm, assets);
    case ToolId::GpsConfigMenu: return make_config_menu(vm, assets);
    case ToolId::GpsSource: return make_source(vm, assets);
    case ToolId::GpsHardware: return make_hardware(vm, assets);
    case ToolId::GpsNmeaPath: return make_nmea_path(vm, assets);
    case ToolId::GpsBaud: return make_baud(vm, assets, st);
    case ToolId::GpsFolder: return make_folder(vm, assets);
    case ToolId::GpsStatus: return make_status(vm, assets);
    case ToolId::GpsWdConfig: return make_wd_config(vm, assets, st);
    case ToolId::GpsWdMaster:
        return make_info(vm, assets, tr("Wardriving Master"),
                         view::device_key_hint(tr("Listens for ESP-NOW slaves. Not available on Cardputer Zero.")));
    case ToolId::GpsCaptures: return make_captures(vm, assets, st);
    case ToolId::GpsScanWifi: return make_scan(vm, assets, "wifi");
    case ToolId::GpsScanBle: return make_scan(vm, assets, "ble");
    case ToolId::GpsScanBoth: return make_scan(vm, assets, "both");
    case ToolId::GpsLive: {
        if (st.name == "run") return make_scan(vm, assets, st.arg.empty() ? "both" : st.arg.c_str());
        std::vector<MenuEntry> e;
        e.push_back({"Wi-Fi", [&vm]() { nav(vm, ToolId::GpsLive, "run", "wifi"); }}); // i18n-ignore: protocol name
        e.push_back({"BLE", [&vm]() { nav(vm, ToolId::GpsLive, "run", "ble"); }}); // i18n-ignore: protocol name
        e.push_back({tr("Both"), [&vm]() { nav(vm, ToolId::GpsLive, "run", "both"); }});
        return make_options(vm, assets, tr("Live Wardrive"), std::move(e));
    }
    case ToolId::GpsSiteSurvey: return make_site_survey(vm, assets, st);
    case ToolId::GpsTracker: return make_tracker(vm, assets);
    case ToolId::Recon: return make_recon(vm, assets);
    default: return nullptr;
    }
}

} // namespace app
