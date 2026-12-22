#pragma once

#include "map_layer.h"

#include <string>
#include <vector>

namespace tools {

// Reads WiGLE CSV captures (wd_*.csv) into a MapLayer. Skip 0,0 rows.
// Color by AuthMode; cluster when cell_deg > 0 (degrees per cluster cell).
MapLayer map_wardrive_layer_from_dir(const std::string& captures_dir, double cell_deg = 0.0);

std::vector<MapLayer> map_wardrive_layers_provider();

} // namespace tools
