#pragma once

#include "map_mvt.h"

#include <cstdint>
#include <string>
#include <vector>

namespace tools {

struct MapPaintTheme {
    uint16_t water{0};
    uint16_t land{0};
    uint16_t park{0};
    uint16_t road{0};
    uint16_t road_major{0};
};

struct MapPaintLabel {
    int tile_x{0}; // 0..255 within the 256 tile
    int tile_y{0};
    std::string name;
    int sort_rank{0};
};

// Paint a decompressed MVT into a 256×256 RGB565 buffer. Collects up to 5 place labels.
bool map_paint_tile(const uint8_t* mvt, size_t len, int zoom, const MapPaintTheme& theme,
                    std::vector<uint16_t>& rgb565, std::vector<MapPaintLabel>& labels,
                    std::string& error);

MapPaintTheme map_theme_night();
MapPaintTheme map_theme_day();
MapPaintTheme map_theme_contrast();

} // namespace tools
