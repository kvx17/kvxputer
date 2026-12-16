#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tools {

struct MapCatalogEntry {
    std::string id;
    std::string name;
    std::string kind; // "continent" | "country" | "city"
    double west{0}, south{0}, east{0}, north{0};
    int max_zoom{15};
    int64_t approx_bytes{0}; // hint only; real size from directory walk
    bool downloadable{true};
};

std::vector<MapCatalogEntry> map_catalog_entries();
bool map_catalog_match(const MapCatalogEntry& e, const std::string& filter);
const MapCatalogEntry* map_catalog_find_id(const std::string& id);

// True if inner bbox is covered by outer (with small margin).
bool map_bbox_covers(double owest, double osouth, double oeast, double onorth, double iwest,
                     double isouth, double ieast, double inorth);

} // namespace tools
