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
    uint16_t border_country{0}; // admin boundaries, painted on the large (HackberryPi) UI only
    uint16_t border_region{0};  // provinces, departments, counties
};

// Which basemap pieces to paint / label. Overlays (saved places, GPS, …) stay separate.
struct MapPaintLayers {
    bool land{true};
    bool water{true};
    bool parks{true};
    bool roads{true};
    bool place_labels{true};
    bool road_labels{true};
    bool pois{true};
};

struct MapPaintLabel {
    int tile_x{0}; // 0..255 within the 256 tile
    int tile_y{0};
    std::string name;
    int sort_rank{0};
    // place:<kind> | road | poi
    std::string kind;
    int min_zoom{0}; // basemap importance: lower = bigger place
};

// Paint a decompressed MVT into a 256×256 RGB565 buffer. Collects place/road/POI labels.
bool map_paint_tile(const uint8_t* mvt, size_t len, int zoom, const MapPaintTheme& theme,
                    std::vector<uint16_t>& rgb565, std::vector<MapPaintLabel>& labels,
                    std::string& error, const MapPaintLayers& layers = {}, int sub_shift = 0,
                    int sub_x = 0, int sub_y = 0);

MapPaintTheme map_theme_night();
MapPaintTheme map_theme_day();
MapPaintTheme map_theme_contrast();

} // namespace tools
