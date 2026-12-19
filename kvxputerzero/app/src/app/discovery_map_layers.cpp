#include "discovery_map_layers.h"
#include "map_discovery_layer.h"

#include "device_classify.h"
#include "menu_icons.h"
#include "network_library.h"

#include <cctype>
#include <map>

namespace {

std::string upper_copy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string title_tag(const std::string& tag) {
    if (tag.empty()) return tag;
    std::string out = tag;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
    return out;
}

bool known_mark(const std::string& tag) { return view::device_mark_color(tag.c_str()) != 0; }

std::string wifi_tag_for(const app::netlib::NetworkRow& row) {
    platform::WifiAp ap;
    ap.ssid = row.ssid;
    ap.bssid = row.bssid;
    ap.security_raw = row.security;
    const std::string sec = upper_copy(row.security);
    ap.open = row.security.empty() || sec.find("OPEN") != std::string::npos || sec == "OPN";
    try {
        if (!row.channel.empty()) ap.channel = std::stoi(row.channel);
    } catch (...) {
    }
    try {
        if (!row.frequency.empty()) ap.frequency_mhz = std::stoi(row.frequency);
    } catch (...) {
    }
    try {
        if (!row.best_rssi.empty()) ap.rssi = std::stoi(row.best_rssi);
    } catch (...) {
    }
    const auto tag = platform::classify_wifi(ap);
    return tag.tag.empty() ? std::string("AP") : tag.tag;
}

std::string ble_tag_from_fields(const app::netlib::DeviceRow& row) {
    const std::string up = upper_copy(row.type);
    if (known_mark(up) && up.find(' ') == std::string::npos) return up;

    platform::BleDevice dev;
    dev.name = row.name;
    dev.address = row.address;
    dev.services = row.services;
    dev.mfg_hex = row.mfg;
    const auto tag = platform::classify_ble(dev);
    if (!tag.tag.empty()) return tag.tag;
    return "BLE";
}

uint32_t color_for_tag(const std::string& tag) {
    const uint32_t c = view::device_mark_color(tag.c_str());
    if (c) return c;
    return tag == "BLE" ? 0x2979FFu : 0x8FA0B3u;
}

std::string icon_for(const std::string& tag, const std::string& vendor) {
    const char* g = view::device_mark_icon(tag.c_str(), vendor.c_str());
    return g ? std::string(g) : std::string{};
}

struct Bucket {
    tools::MapLayer layer;
};

void push_point(std::map<std::string, Bucket>& buckets, const std::string& kind,
                const std::string& tag, tools::MapLayerPoint pt) {
    const std::string id = kind + ":" + tag;
    auto& b = buckets[id];
    if (b.layer.id.empty()) {
        b.layer.id = id;
        b.layer.name = title_tag(tag);
        b.layer.visible = true;
    }
    b.layer.points.push_back(std::move(pt));
}

std::vector<tools::MapLayer> build_discovery_layers() {
    std::map<std::string, Bucket> buckets;

    for (const auto& row : app::netlib::merge_by_identity(app::netlib::load_all_sightings())) {
        double lat = 0, lon = 0;
        if (!tools::map_discovery_parse_fix(row.latitude, row.longitude, lat, lon)) continue;
        const std::string tag = wifi_tag_for(row);
        tools::MapLayerPoint pt;
        pt.lat = lat;
        pt.lon = lon;
        pt.color_rgb = color_for_tag(tag);
        pt.label = row.ssid.empty() ? row.bssid : row.ssid;
        pt.id = row.identity;
        pt.icon = icon_for(tag, row.vendor);
        pt.detail = "SSID: " + row.ssid + "\nBSSID: " + row.bssid + "\nType: " + tag +
                    "\nVendor: " + row.vendor + "\nRSSI: " + row.best_rssi;
        push_point(buckets, "wifi", tag, std::move(pt));
    }

    for (const auto& row : app::netlib::load_discovered_device_rows()) {
        double lat = 0, lon = 0;
        if (!tools::map_discovery_parse_fix(row.latitude, row.longitude, lat, lon)) continue;
        const std::string tag = ble_tag_from_fields(row);
        tools::MapLayerPoint pt;
        pt.lat = lat;
        pt.lon = lon;
        pt.color_rgb = color_for_tag(tag);
        pt.label = row.name.empty() ? row.address : row.name;
        pt.id = row.identity;
        pt.icon = icon_for(tag, row.vendor);
        pt.detail = "Name: " + row.name + "\nAddress: " + row.address + "\nType: " + tag +
                    "\nVendor: " + row.vendor + "\nRSSI: " + row.best_rssi;
        push_point(buckets, "ble", tag, std::move(pt));
    }

    std::vector<tools::MapLayer> out;
    out.reserve(buckets.size());
    for (auto& kv : buckets) out.push_back(std::move(kv.second.layer));
    return out;
}

} // namespace

namespace app {

void ensure_discovery_map_layers_registered() {
    tools::map_discovery_set_provider(&build_discovery_layers);
}

} // namespace app
