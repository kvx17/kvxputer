#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace tools {

enum class MvtGeomType { Unknown = 0, Point = 1, LineString = 2, Polygon = 3 };

struct MvtPoint {
    int32_t x{0};
    int32_t y{0};
};

struct MvtRing {
    std::vector<MvtPoint> pts;
};

struct MvtFeature {
    MvtGeomType type{MvtGeomType::Unknown};
    std::vector<MvtRing> rings; // polygons: outer then holes; lines: one ring per line
    std::vector<MvtPoint> points;
    // Sparse tags we care about (empty if absent).
    std::string kind;
    std::string kind_detail;
    std::string name;
    int sort_rank{0};
    int min_zoom{0};
};

struct MvtLayer {
    std::string name;
    int extent{4096};
    std::vector<MvtFeature> features;
};

// Walk a Mapbox Vector Tile. Caps total vertices across all features.
bool mvt_parse(const uint8_t* data, size_t len, std::vector<MvtLayer>& out, int max_vertices,
               std::string& error);

} // namespace tools
