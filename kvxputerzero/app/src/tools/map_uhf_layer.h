#pragma once

#include "map_layer.h"

#include <vector>

namespace tools {

// Library tags that have a last-seen fix.
MapLayer map_uhf_layer_from_library();
std::vector<MapLayer> map_uhf_layers();

} // namespace tools
