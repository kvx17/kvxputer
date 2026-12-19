#include "map_discovery_layer.h"

#include <cmath>

namespace tools {
namespace {

MapDiscoveryLayersProvider g_provider = nullptr;

} // namespace

void map_discovery_set_provider(MapDiscoveryLayersProvider fn) { g_provider = fn; }

std::vector<MapLayer> map_discovery_layers() {
    if (!g_provider) return {};
    return g_provider();
}

bool map_discovery_parse_fix(const std::string& lat_s, const std::string& lon_s, double& lat,
                              double& lon) {
    if (lat_s.empty() || lon_s.empty()) return false;
    try {
        lat = std::stod(lat_s);
        lon = std::stod(lon_s);
    } catch (...) {
        return false;
    }
    if (std::fabs(lat) < 0.05 && std::fabs(lon) < 0.05) return false;
    if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) return false;
    return true;
}

} // namespace tools
