#include "gps_source_menu.h"

#include "i18n.h"
#include "ui_const.h"
#include "user_paths.h"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

namespace view::widgets {
namespace {

std::string read_cfg(const char* name) {
    std::ifstream in(fs::path(tools::config_dir()) / "gps" / name);
    std::string s;
    if (in) std::getline(in, s);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\r')) s.pop_back();
    return s;
}

void write_cfg(const char* name, const std::string& value) {
    std::error_code ec;
    const auto dir = fs::path(tools::config_dir()) / "gps";
    fs::create_directories(dir, ec);
    std::ofstream(dir / name, std::ios::trunc) << value << "\n";
}

struct Device {
    std::string tty;
    std::string name;
};

// USB serial ports, named from /dev/serial/by-id when the device reports one.
std::vector<Device> serial_devices() {
    std::vector<Device> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator("/dev/serial/by-id", ec)) {
        const auto real = fs::canonical(e.path(), ec);
        if (ec) continue;
        out.push_back({real.string(), gps_device_name(e.path().filename().string())});
    }
    for (const char* tty : {"/dev/ttyACM0", "/dev/ttyACM1", "/dev/ttyUSB0", "/dev/ttyUSB1"}) {
        const bool known = std::any_of(out.begin(), out.end(), [&](const Device& d) { return d.tty == tty; });
        if (!known && fs::exists(tty, ec)) out.push_back({tty, {}});
    }
    std::sort(out.begin(), out.end(), [](const Device& a, const Device& b) { return a.tty < b.tty; });
    return out;
}

} // namespace

std::string gps_device_name(const std::string& by_id) {
    std::string s = by_id;
    if (s.rfind("usb-", 0) == 0) s.erase(0, 4);
    if (const auto p = s.rfind("-if"); p != std::string::npos && p + 5 >= s.size()) s.erase(p);
    if (const auto p = s.rfind("-port"); p != std::string::npos) s.erase(p);
    std::replace(s.begin(), s.end(), '_', ' ');
    return s;
}

std::vector<ContextAction> gps_source_actions(std::function<void()> on_change) {
    assert(gps_device_name("usb-u-blox_AG_-_www.u-blox.com_u-blox_7_-_GPS_GNSS_Receiver-if00") ==
           "u-blox AG - www.u-blox.com u-blox 7 - GPS GNSS Receiver");
    std::string src = read_cfg("source.txt");
    if (src.empty()) src = "auto";
    const std::string tty = read_cfg("nmea_tty.txt");
    auto pick = [on_change](std::string source, std::string path) {
        write_cfg("source.txt", source);
        if (!path.empty()) write_cfg("nmea_tty.txt", path);
        if (on_change) on_change();
    };
    std::vector<ContextAction> acts;
    // i18n: max 168 px at 14
    acts.push_back({tr("GPS: Auto (gpsd, then USB)"), view::ICON_CH_GPS, [pick] { pick("auto", {}); }});
    acts.back().active = src == "auto";
    acts.push_back({"GPS: gpsd", view::ICON_CH_GPS, [pick] { pick("gpsd", {}); }}); // i18n-ignore: service name
    acts.back().active = src == "gpsd";
    for (const auto& d : serial_devices()) {
        const std::string label = "GPS: " + fs::path(d.tty).filename().string() + // i18n-ignore: device path
                                  (d.name.empty() ? std::string() : "  " + d.name);
        acts.push_back({label, view::ICON_CH_GPS, [pick, t = d.tty] { pick("nmea", t); }});
        acts.back().active = src == "nmea" && tty == d.tty;
    }
    return acts;
}

} // namespace view::widgets
