#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tools {

// Generic overlay points any app can supply. The map never knows about wardriver.
struct MapLayerPoint {
    double lat{0};
    double lon{0};
    uint32_t color_rgb{0x00FC00}; // RGB888
    std::string label;
    std::string detail; // multi-line detail when selected
    std::string id;     // BSSID / BLE address for Discovery highlight
    std::string icon;   // optional Phosphor glyph (UTF-8)
};

struct MapLayer {
    std::string id;
    std::string name;
    bool visible{true};
    std::vector<MapLayerPoint> points;
};

// Phase 1/6: return empty until a provider is registered.
using MapLayerProvider = std::vector<MapLayer> (*)();

void map_layer_set_provider(MapLayerProvider fn);
std::vector<MapLayer> map_layers();

} // namespace tools
