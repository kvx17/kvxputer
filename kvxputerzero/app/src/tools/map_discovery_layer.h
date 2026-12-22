#pragma once

#include "map_layer.h"

#include <string>
#include <vector>

namespace tools {

using MapDiscoveryLayersProvider = std::vector<MapLayer> (*)();

// App registers the real loader (network library + classify). MapScreen only calls this.
void map_discovery_set_provider(MapDiscoveryLayersProvider fn);
std::vector<MapLayer> map_discovery_layers();

bool map_discovery_parse_fix(const std::string& lat_s, const std::string& lon_s, double& lat,
                              double& lon);

} // namespace tools
