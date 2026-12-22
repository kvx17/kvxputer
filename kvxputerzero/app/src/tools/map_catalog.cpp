#include "map_catalog.h"

#include <algorithm>
#include <cctype>

namespace tools {
namespace {

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 32;
    return s;
}

#include "map_countries.inc"

struct ContinentBox {
    const char* id;
    const char* name;
    double w, s, e, n;
};

// Geographic boxes so Europe does not include Africa.
constexpr ContinentBox kContinents[] = {
    {"cont_af", "Africa", -18.0, -35.0, 52.0, 37.0},
    {"cont_an", "Antarctica", -180.0, -90.0, 180.0, -60.0},
    {"cont_as", "Asia", 40.0, -10.0, 180.0, 78.0},
    {"cont_eu", "Europe", -25.0, 34.0, 40.0, 72.0},
    {"cont_na", "North America", -170.0, 7.0, -50.0, 84.0},
    {"cont_oc", "Oceania", 110.0, -50.0, 180.0, 0.0},
    {"cont_sa", "South America", -82.0, -56.0, -34.0, 13.0},
};

} // namespace

bool map_bbox_covers(double owest, double osouth, double oeast, double onorth, double iwest,
                     double isouth, double ieast, double inorth) {
    constexpr double kEps = 0.05;
    return iwest >= owest - kEps && ieast <= oeast + kEps && isouth >= osouth - kEps &&
           inorth <= onorth + kEps;
}

std::vector<MapCatalogEntry> map_catalog_entries() {
    std::vector<MapCatalogEntry> out;
    out.reserve(16 + sizeof(kCountries) / sizeof(kCountries[0]));
    for (const auto& c : kContinents) {
        MapCatalogEntry e;
        e.id = c.id;
        e.name = c.name;
        e.kind = "continent";
        e.west = c.w;
        e.south = c.s;
        e.east = c.e;
        e.north = c.n;
        e.max_zoom = 15;
        e.downloadable = true;
        out.push_back(std::move(e));
    }
    // Capital Federal as a small city shortcut (downloadable region).
    out.push_back({"buenos_aires", "Capital Federal", "city", -58.531, -34.705, -58.335, -34.526, 15, 0,
                   true});
    for (const auto& c : kCountries) {
        MapCatalogEntry e;
        e.id = c.id;
        e.name = c.name;
        e.kind = "country";
        e.west = c.w;
        e.south = c.s;
        e.east = c.e;
        e.north = c.n;
        e.max_zoom = 15;
        e.downloadable = true;
        out.push_back(std::move(e));
    }
    return out;
}

bool map_catalog_match(const MapCatalogEntry& e, const std::string& filter) {
    if (filter.empty()) return true;
    const std::string f = lower(filter);
    return lower(e.name).find(f) != std::string::npos || lower(e.id).find(f) != std::string::npos ||
           lower(e.kind).find(f) != std::string::npos;
}

const MapCatalogEntry* map_catalog_find_id(const std::string& id) {
    static const auto kEntries = map_catalog_entries();
    for (const auto& e : kEntries) {
        if (e.id == id) return &e;
    }
    return nullptr;
}

} // namespace tools
