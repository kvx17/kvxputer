#include "map_wardrive_layer.h"

#include "csv_util.h"
#include "map_uhf_layer.h"
#include "user_paths.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <unordered_map>

namespace tools {
namespace {

namespace fs = std::filesystem;

uint32_t color_for_auth(const std::string& auth) {
    std::string a = auth;
    for (char& c : a)
        if (c >= 'A' && c <= 'Z') c += 32;
    if (a.find("wpa3") != std::string::npos) return 0x2080F0;
    if (a.find("wpa2") != std::string::npos || a.find("wpa") != std::string::npos) return 0x18A058;
    if (a.find("wep") != std::string::npos) return 0xF0A020;
    if (a.find("open") != std::string::npos || a.find("[ess]") != std::string::npos) return 0xD03050;
    return 0x888888;
}

} // namespace

MapLayer map_wardrive_layer_from_dir(const std::string& captures_dir, double cell_deg) {
    MapLayer layer;
    layer.id = "wardrive";
    layer.name = "Wardrive";
    layer.visible = true;
    std::error_code ec;
    if (!fs::is_directory(captures_dir, ec)) return layer;

    struct Agg {
        double lat{0}, lon{0};
        int n{0};
        int best_rssi{-999};
        MapLayerPoint sample;
    };
    std::unordered_map<long long, Agg> clusters;

    for (const auto& de : fs::directory_iterator(captures_dir, ec)) {
        if (!de.is_regular_file(ec)) continue;
        if (de.path().extension() != ".csv") continue;
        std::ifstream in(de.path());
        std::string line;
        bool header = false;
        while (std::getline(in, line)) {
            if (line.find("WigleWifi") != std::string::npos) continue;
            if (line.find("MAC,SSID") != std::string::npos) {
                header = true;
                continue;
            }
            if (!header) continue;
            auto cols = tools::split_csv_line(line);
            // MAC,SSID,AuthMode,FirstSeen,Channel,Frequency,RSSI,Lat,Lon,...
            if (cols.size() < 10) continue;
            double lat = 0, lon = 0;
            try {
                lat = std::stod(cols[7]);
                lon = std::stod(cols[8]);
            } catch (...) {
                continue;
            }
            // Drop null-island rows (no GPS fix). 0,0 and near-zero both count.
            if (std::fabs(lat) < 0.05 && std::fabs(lon) < 0.05) continue;
            if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) continue;
            int rssi = -100;
            try {
                rssi = std::stoi(cols[6]);
            } catch (...) {
            }
            MapLayerPoint pt;
            pt.lat = lat;
            pt.lon = lon;
            pt.color_rgb = color_for_auth(cols[2]);
            pt.label = cols[1].empty() ? cols[0] : cols[1];
            pt.detail = "SSID: " + cols[1] + "\nBSSID: " + cols[0] + "\nAuth: " + cols[2] +
                        "\nCh: " + cols[4] + "  RSSI: " + cols[6] + "\n" + cols[3];
            if (cell_deg <= 0) {
                layer.points.push_back(std::move(pt));
                continue;
            }
            const long long cx = static_cast<long long>(std::floor(lon / cell_deg));
            const long long cy = static_cast<long long>(std::floor(lat / cell_deg));
            const long long key = (cx << 32) ^ (cy & 0xffffffffLL);
            auto& a = clusters[key];
            a.lat += lat;
            a.lon += lon;
            a.n++;
            if (rssi > a.best_rssi) {
                a.best_rssi = rssi;
                a.sample = pt;
            }
        }
    }
    if (cell_deg > 0) {
        for (auto& kv : clusters) {
            auto& a = kv.second;
            if (a.n <= 0) continue;
            a.sample.lat = a.lat / a.n;
            a.sample.lon = a.lon / a.n;
            if (a.n > 1) a.sample.label = std::to_string(a.n) + " APs";
            layer.points.push_back(std::move(a.sample));
        }
    }
    return layer;
}

std::vector<MapLayer> map_wardrive_layers_provider() {
    const fs::path dir = fs::path(tools::data_dir("gps")) / "captures";
    // Cluster ~0.001 deg (~100 m) when many points — caller can re-call with 0 for detail.
    auto layer = map_wardrive_layer_from_dir(dir.string(), 0.002);
    std::vector<MapLayer> out;
    if (!layer.points.empty()) out.push_back(std::move(layer));
    // Append UHF library sightings without replacing wardrive.
    for (auto& u : map_uhf_layers()) out.push_back(std::move(u));
    return out;
}

} // namespace tools
