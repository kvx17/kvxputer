#include "map_paint.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace tools {
namespace {

constexpr int kTile = 256;
constexpr int kMaxVerts = 8000;

uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3));
}

void put_px(std::vector<uint16_t>& buf, int x, int y, uint16_t c) {
    if (x < 0 || y < 0 || x >= kTile || y >= kTile) return;
    buf[static_cast<size_t>(y * kTile + x)] = c;
}

void draw_line(std::vector<uint16_t>& buf, int x0, int y0, int x1, int y1, uint16_t c) {
    int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        put_px(buf, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void draw_thick_line(std::vector<uint16_t>& buf, int x0, int y0, int x1, int y1, uint16_t c, int w) {
    draw_line(buf, x0, y0, x1, y1, c);
    if (w <= 1) return;
    for (int o = 1; o < w; ++o) {
        draw_line(buf, x0 + o, y0, x1 + o, y1, c);
        draw_line(buf, x0, y0 + o, x1, y1 + o, c);
    }
}

// Simple scanline fill for a closed ring (tile coords already scaled to 0..255).
void fill_ring(std::vector<uint16_t>& buf, const std::vector<MvtPoint>& pts, uint16_t c) {
    if (pts.size() < 3) return;
    int min_y = kTile, max_y = 0;
    for (const auto& p : pts) {
        min_y = std::min(min_y, p.y);
        max_y = std::max(max_y, p.y);
    }
    min_y = std::max(0, min_y);
    max_y = std::min(kTile - 1, max_y);
    for (int y = min_y; y <= max_y; ++y) {
        std::vector<int> nodes;
        for (size_t i = 0, j = pts.size() - 1; i < pts.size(); j = i++) {
            const int yi = pts[i].y, yj = pts[j].y;
            const int xi = pts[i].x, xj = pts[j].x;
            if ((yi < y && yj >= y) || (yj < y && yi >= y)) {
                const int x = xi + static_cast<int>((static_cast<long long>(y - yi) * (xj - xi)) /
                                                    (yj - yi + (yj == yi ? 1 : 0)));
                nodes.push_back(x);
            }
        }
        std::sort(nodes.begin(), nodes.end());
        for (size_t i = 0; i + 1 < nodes.size(); i += 2) {
            int a = std::max(0, nodes[i]);
            int b = std::min(kTile - 1, nodes[i + 1]);
            for (int x = a; x <= b; ++x) put_px(buf, x, y, c);
        }
    }
}

MvtPoint scale_pt(const MvtPoint& p, int extent) {
    if (extent <= 0) extent = 4096;
    return {static_cast<int32_t>((static_cast<long long>(p.x) * (kTile - 1)) / extent),
            static_cast<int32_t>((static_cast<long long>(p.y) * (kTile - 1)) / extent)};
}

bool is_park_kind(const std::string& k) {
    return k == "park" || k == "forest" || k == "grass" || k == "garden" || k == "wood" ||
           k == "national_park" || k == "scrub" || k == "recreation_ground";
}

bool is_road_kind(const std::string& k, const std::string& detail, int zoom, bool& major) {
    major = false;
    if (k == "highway") {
        major = true;
        return true;
    }
    if (k == "major_road") {
        major = true;
        return true;
    }
    if (zoom >= 14 && k == "major_road") return true;
    if (zoom >= 14 && detail == "secondary") {
        major = false;
        return true;
    }
    // kind_detail secondary often rides on major_road; also accept minor at high zoom? plan says no.
    if (zoom >= 14 && (detail == "secondary" || detail == "primary" || detail == "trunk")) {
        major = detail != "secondary";
        return true;
    }
    return false;
}

} // namespace

MapPaintTheme map_theme_night() {
    return {rgb565(28, 48, 72), rgb565(40, 44, 52), rgb565(36, 64, 48), rgb565(90, 96, 110),
            rgb565(180, 170, 120)};
}

MapPaintTheme map_theme_day() {
    return {rgb565(170, 200, 230), rgb565(220, 224, 230), rgb565(180, 220, 170), rgb565(160, 160, 160),
            rgb565(80, 80, 80)};
}

MapPaintTheme map_theme_contrast() {
    return {rgb565(0, 0, 80), rgb565(0, 0, 0), rgb565(0, 80, 0), rgb565(255, 255, 0), rgb565(255, 255, 255)};
}

bool map_paint_tile(const uint8_t* mvt, size_t len, int zoom, const MapPaintTheme& theme,
                    std::vector<uint16_t>& rgb565, std::vector<MapPaintLabel>& labels,
                    std::string& error) {
    rgb565.assign(static_cast<size_t>(kTile * kTile), theme.water);
    labels.clear();
    std::vector<MvtLayer> layers;
    if (!mvt_parse(mvt, len, layers, kMaxVerts, error)) return false;

    auto paint_polys = [&](const char* layer_name, auto kind_ok, uint16_t color) {
        for (const auto& layer : layers) {
            if (layer.name != layer_name) continue;
            for (const auto& f : layer.features) {
                if (f.type != MvtGeomType::Polygon) continue;
                if (!kind_ok(f)) continue;
                for (size_t ri = 0; ri < f.rings.size(); ++ri) {
                    // First ring outer; holes ignored for this lean painter (overdraw parks ok).
                    if (ri > 0) continue;
                    std::vector<MvtPoint> scaled;
                    scaled.reserve(f.rings[ri].pts.size());
                    for (const auto& p : f.rings[ri].pts) scaled.push_back(scale_pt(p, layer.extent));
                    fill_ring(rgb565, scaled, color);
                }
            }
        }
    };

    paint_polys(
        "earth", [](const MvtFeature& f) { return f.kind == "earth"; }, theme.land);
    paint_polys(
        "water",
        [](const MvtFeature& f) {
            return f.kind == "water" || f.kind == "ocean" || f.kind == "lake" || f.kind == "river";
        },
        theme.water);
    paint_polys(
        "landuse", [](const MvtFeature& f) { return is_park_kind(f.kind); }, theme.park);

    for (const auto& layer : layers) {
        if (layer.name != "roads") continue;
        for (const auto& f : layer.features) {
            if (f.type != MvtGeomType::LineString && f.type != MvtGeomType::Unknown) {
                // some tiles tag roads as lines without type set — still try rings
            }
            bool major = false;
            if (!is_road_kind(f.kind, f.kind_detail, zoom, major)) continue;
            const uint16_t c = major ? theme.road_major : theme.road;
            const int w = major ? 2 : 1;
            for (const auto& ring : f.rings) {
                for (size_t i = 1; i < ring.pts.size(); ++i) {
                    const auto a = scale_pt(ring.pts[i - 1], layer.extent);
                    const auto b = scale_pt(ring.pts[i], layer.extent);
                    draw_thick_line(rgb565, a.x, a.y, b.x, b.y, c, w);
                }
            }
        }
    }

    struct Cand {
        int x, y, rank;
        std::string name;
    };
    std::vector<Cand> cands;
    for (const auto& layer : layers) {
        if (layer.name != "places") continue;
        for (const auto& f : layer.features) {
            if (f.min_zoom > zoom) continue;
            if (f.name.empty()) continue;
            int px = 0, py = 0, n = 0;
            if (!f.points.empty()) {
                const auto s = scale_pt(f.points[0], layer.extent);
                px = s.x;
                py = s.y;
                n = 1;
            } else if (!f.rings.empty() && !f.rings[0].pts.empty()) {
                for (const auto& p : f.rings[0].pts) {
                    const auto s = scale_pt(p, layer.extent);
                    px += s.x;
                    py += s.y;
                    ++n;
                }
            }
            if (n == 0) continue;
            cands.push_back({px / n, py / n, f.sort_rank, f.name});
        }
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.rank > b.rank; });
    for (size_t i = 0; i < cands.size() && labels.size() < 5; ++i) {
        MapPaintLabel L;
        L.tile_x = cands[i].x;
        L.tile_y = cands[i].y;
        L.name = std::move(cands[i].name);
        L.sort_rank = cands[i].rank;
        labels.push_back(std::move(L));
    }
    return true;
}

} // namespace tools
