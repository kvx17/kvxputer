#include "map_paint.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace tools {
namespace {

constexpr int kTile = 256;
// Dense z14–15 city tiles need far more than a few thousand verts once minor roads
// are included; earth/water used to exhaust the budget before roads decoded.
constexpr int kMaxVerts = 64000;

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
    if (w > 2) { // wide (overzoomed) roads: round brush along the line, no staircase edges
        const int r = w / 2;
        const int steps = std::max(std::abs(x1 - x0), std::abs(y1 - y0));
        for (int i = 0; i <= steps; ++i) {
            const int cx = steps ? x0 + (x1 - x0) * i / steps : x0;
            const int cy = steps ? y0 + (y1 - y0) * i / steps : y0;
            if (cx < -r || cy < -r || cx >= kTile + r || cy >= kTile + r) continue;
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx)
                    if (dx * dx + dy * dy <= r * r) put_px(buf, cx + dx, cy + dy, c);
        }
        return;
    }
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
    if (k == "highway" || detail == "motorway" || detail == "trunk") {
        major = true;
        return true;
    }
    if (k == "major_road" || detail == "primary" || detail == "secondary") {
        major = (detail != "secondary");
        if (k == "major_road") major = true;
        return true;
    }
    if (k == "minor_road" || detail == "tertiary" || detail == "residential" ||
        detail == "unclassified" || detail == "living_street") {
        major = false;
        return true;
    }
    (void)zoom;
    return false;
}

uint16_t landcover_color(const std::string& kind, const MapPaintTheme& theme) {
    if (kind == "forest" || kind == "grassland" || kind == "scrub" || kind == "farmland")
        return theme.park;
    if (kind == "urban_area" || kind == "barren" || kind == "glacier") return theme.land;
    return theme.land;
}

} // namespace

MapPaintTheme map_theme_night() {
    return {rgb565(28, 48, 72), rgb565(40, 44, 52), rgb565(36, 64, 48), rgb565(90, 96, 110),
            rgb565(180, 170, 120), rgb565(235, 80, 170), rgb565(120, 140, 200)};
}

MapPaintTheme map_theme_day() {
    return {rgb565(170, 200, 230), rgb565(220, 224, 230), rgb565(180, 220, 170), rgb565(160, 160, 160),
            rgb565(80, 80, 80), rgb565(190, 30, 130), rgb565(110, 120, 190)};
}

MapPaintTheme map_theme_contrast() {
    return {rgb565(0, 0, 80), rgb565(0, 0, 0), rgb565(0, 80, 0), rgb565(255, 255, 0), rgb565(255, 255, 255),
            rgb565(255, 0, 255), rgb565(0, 200, 255)};
}

bool map_paint_tile(const uint8_t* mvt, size_t len, int zoom, const MapPaintTheme& theme,
                    std::vector<uint16_t>& rgb565, std::vector<MapPaintLabel>& labels,
                    std::string& error, const MapPaintLayers& opts, int sub_shift, int sub_x, int sub_y) {
    // Sub-tile window: paint the (sub_x, sub_y) child, 2^sub_shift per side, of this tile.
    auto sp = [&](const MvtPoint& p, int extent) {
        if (sub_shift <= 0) return scale_pt(p, extent);
        if (extent <= 0) extent = 4096;
        const long long e = extent;
        return scale_pt({static_cast<int32_t>((static_cast<long long>(p.x) << sub_shift) - sub_x * e),
                         static_cast<int32_t>((static_cast<long long>(p.y) << sub_shift) - sub_y * e)},
                        extent);
    };
    rgb565.assign(static_cast<size_t>(kTile * kTile), theme.water);
    labels.clear();
    std::vector<MvtLayer> layers;
    if (!mvt_parse(mvt, len, layers, kMaxVerts, error)) return false;

    // all_rings: low-zoom earth/landcover packs continents as many rings on one
    // feature (not outer+holes). Skipping ri>0 left the world map empty.
    auto paint_polys = [&](const char* layer_name, auto kind_ok, auto color_for, bool all_rings) {
        for (const auto& layer : layers) {
            if (layer.name != layer_name) continue;
            for (const auto& f : layer.features) {
                if (f.rings.empty()) continue;
                if (!kind_ok(f)) continue;
                const uint16_t color = color_for(f);
                for (size_t ri = 0; ri < f.rings.size(); ++ri) {
                    if (!all_rings && ri > 0) continue;
                    std::vector<MvtPoint> scaled;
                    scaled.reserve(f.rings[ri].pts.size());
                    for (const auto& p : f.rings[ri].pts) scaled.push_back(sp(p, layer.extent));
                    fill_ring(rgb565, scaled, color);
                }
            }
        }
    };

    if (opts.land) {
        paint_polys(
            "earth",
            [](const MvtFeature& f) { return f.kind == "earth" || f.kind.empty(); },
            [&](const MvtFeature&) { return theme.land; }, true);
        paint_polys(
            "landcover", [](const MvtFeature&) { return true; },
            [&](const MvtFeature& f) { return landcover_color(f.kind, theme); }, true);
    }
    if (opts.water) {
        paint_polys(
            "water",
            [](const MvtFeature& f) {
                return f.kind == "water" || f.kind == "ocean" || f.kind == "lake" || f.kind == "river" ||
                       f.kind.empty();
            },
            [&](const MvtFeature&) { return theme.water; }, true);
    }
    if (opts.parks) {
        paint_polys(
            "landuse", [](const MvtFeature& f) { return is_park_kind(f.kind); },
            [&](const MvtFeature&) { return theme.park; }, false);
    }

    // Admin boundaries: provinces / counties under the roads, country borders on top of them.
    auto paint_borders = [&](bool countries) {
#if KVX_UI_LARGE
        for (const auto& layer : layers) {
            if (layer.name != "boundaries") continue;
            for (const auto& f : layer.features) {
                if ((f.kind == "country") != countries) continue;
                const uint16_t c = countries ? theme.border_country : theme.border_region;
                const int w = countries ? 2 + std::max(0, sub_shift) : 1;
                for (const auto& ring : f.rings) {
                    for (size_t i = 1; i < ring.pts.size(); ++i) {
                        const auto a = sp(ring.pts[i - 1], layer.extent);
                        const auto b = sp(ring.pts[i], layer.extent);
                        draw_thick_line(rgb565, a.x, a.y, b.x, b.y, c, w);
                    }
                }
            }
        }
#else
        (void)countries;
#endif
    };
    paint_borders(false);

    if (opts.roads) {
        for (const auto& layer : layers) {
            if (layer.name != "roads") continue;
            for (const auto& f : layer.features) {
                bool major = false;
                if (!is_road_kind(f.kind, f.kind_detail, zoom, major)) continue;
                const uint16_t c = major ? theme.road_major : theme.road;
                const int w = (major ? 2 : 1) * (1 + std::max(0, sub_shift)); // streets widen as we zoom in
                for (const auto& ring : f.rings) {
                    for (size_t i = 1; i < ring.pts.size(); ++i) {
                        const auto a = sp(ring.pts[i - 1], layer.extent);
                        const auto b = sp(ring.pts[i], layer.extent);
                        draw_thick_line(rgb565, a.x, a.y, b.x, b.y, c, w);
                    }
                }
            }
        }
    }

    paint_borders(true);

    struct Cand {
        int x, y, rank;
        std::string name;
        std::string kind;
        int min_zoom{0};
    };
    std::vector<Cand> cands;
    auto push_point_name = [&](const MvtLayer& layer, const MvtFeature& f, const char* kind, int rank_boost) {
        if (f.name.empty()) return;
        if (f.min_zoom > zoom) return;
        int px = 0, py = 0, n = 0;
        if (!f.points.empty()) {
            const auto s = sp(f.points[0], layer.extent);
            px = s.x;
            py = s.y;
            n = 1;
        } else if (!f.rings.empty() && !f.rings[0].pts.empty()) {
            for (const auto& p : f.rings[0].pts) {
                const auto s = sp(p, layer.extent);
                px += s.x;
                py += s.y;
                ++n;
            }
        }
        if (n == 0) return;
        cands.push_back({px / n, py / n, f.sort_rank + rank_boost, f.name, kind, f.min_zoom});
    };

    for (const auto& layer : layers) {
        if (opts.place_labels && layer.name == "places") {
            for (const auto& f : layer.features) {
                // Countries / regions outrank cities so they survive the per-tile label cap.
                int boost = f.kind == "country" ? 3000 : f.kind == "region" ? 2000 : 1000;
#if KVX_UI_LARGE
                boost += (30 - f.min_zoom) * 10; // big cities (low min_zoom) win the per-tile label cap
#endif
                push_point_name(layer, f, ("place:" + f.kind).c_str(), boost);
            }
        } else if (opts.pois && layer.name == "pois" && zoom >= 13) {
            for (const auto& f : layer.features) push_point_name(layer, f, "poi", 0);
        } else if (opts.road_labels && layer.name == "roads" && zoom >= 12) {
            for (const auto& f : layer.features) {
                if (f.name.empty() || f.rings.empty() || f.rings[0].pts.size() < 2) continue;
                bool major = false;
                if (!is_road_kind(f.kind, f.kind_detail, zoom, major)) continue;
                if (!major && zoom < 14) continue;
                const auto& pts = f.rings[0].pts;
                const auto mid = sp(pts[pts.size() / 2], layer.extent);
                cands.push_back({mid.x, mid.y, (major ? 500 : 100) + f.sort_rank, f.name, "road"});
            }
        }
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.rank > b.rank; });
    constexpr size_t kMaxLabels = 12;
    for (size_t i = 0; i < cands.size() && labels.size() < kMaxLabels; ++i) {
        if (cands[i].x < 0 || cands[i].y < 0 || cands[i].x >= kTile || cands[i].y >= kTile) continue; // other sub-tile
        bool clash = false;
        for (const auto& L : labels) {
            const int dx = L.tile_x - cands[i].x;
            const int dy = L.tile_y - cands[i].y;
            if (dx * dx + dy * dy < 28 * 28) {
                clash = true;
                break;
            }
        }
        if (clash) continue;
        MapPaintLabel L;
        L.tile_x = cands[i].x;
        L.tile_y = cands[i].y;
        L.name = std::move(cands[i].name);
        L.sort_rank = cands[i].rank;
        L.kind = std::move(cands[i].kind);
        L.min_zoom = cands[i].min_zoom;
        labels.push_back(std::move(L));
    }
    return true;
}

} // namespace tools
