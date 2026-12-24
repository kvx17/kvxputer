#include "map_mvt.h"

#include <algorithm>
#include <cstring>

namespace tools {
namespace {

bool read_varint(const uint8_t*& p, const uint8_t* end, uint64_t& out) {
    out = 0;
    int shift = 0;
    while (p < end) {
        const uint8_t b = *p++;
        out |= static_cast<uint64_t>(b & 0x7f) << shift;
        if ((b & 0x80) == 0) return true;
        shift += 7;
        if (shift > 63) return false;
    }
    return false;
}

bool skip_field(const uint8_t*& p, const uint8_t* end, int wire) {
    if (wire == 0) {
        uint64_t v;
        return read_varint(p, end, v);
    }
    if (wire == 1) {
        if (end - p < 8) return false;
        p += 8;
        return true;
    }
    if (wire == 5) {
        if (end - p < 4) return false;
        p += 4;
        return true;
    }
    if (wire == 2) {
        uint64_t n = 0;
        if (!read_varint(p, end, n) || static_cast<uint64_t>(end - p) < n) return false;
        p += static_cast<size_t>(n);
        return true;
    }
    return false;
}

int64_t zigzag(uint64_t n) {
    return static_cast<int64_t>((n >> 1) ^ -static_cast<int64_t>(n & 1));
}

struct Value {
    enum class Kind { None, Str, Int, Double, Bool };
    Kind kind{Kind::None};
    std::string str;
    int64_t i{0};
    double d{0};
    bool b{false};
};

bool parse_value(const uint8_t* data, size_t len, Value& out) {
    const uint8_t* p = data;
    const uint8_t* end = data + len;
    out = {};
    while (p < end) {
        uint64_t key = 0;
        if (!read_varint(p, end, key)) return false;
        const int fn = static_cast<int>(key >> 3);
        const int wt = static_cast<int>(key & 7);
        if (fn == 1 && wt == 2) {
            uint64_t n = 0;
            if (!read_varint(p, end, n) || static_cast<uint64_t>(end - p) < n) return false;
            out.kind = Value::Kind::Str;
            out.str.assign(reinterpret_cast<const char*>(p), static_cast<size_t>(n));
            p += static_cast<size_t>(n);
        } else if (fn == 4 && wt == 0) {
            uint64_t v = 0;
            if (!read_varint(p, end, v)) return false;
            out.kind = Value::Kind::Int;
            out.i = static_cast<int64_t>(v);
        } else if (fn == 5 && wt == 0) {
            uint64_t v = 0;
            if (!read_varint(p, end, v)) return false;
            out.kind = Value::Kind::Int;
            // MVT spec: 5 = uint_value, 6 = sint_value (zigzag), 7 = bool. Protomaps stores
            // min_zoom / sort_rank as sint, which this parser read as bool (so both were always 0).
            // Fixed on the large UI; the Cardputer keeps its tested label behaviour for now.
            out.i = KVX_UI_LARGE ? static_cast<int64_t>(v) : zigzag(v);
        } else if (KVX_UI_LARGE && fn == 6 && wt == 0) {
            uint64_t v = 0;
            if (!read_varint(p, end, v)) return false;
            out.kind = Value::Kind::Int;
            out.i = zigzag(v);
        } else if (fn == 3 && wt == 1) {
            if (end - p < 8) return false;
            double d = 0;
            std::memcpy(&d, p, 8);
            p += 8;
            out.kind = Value::Kind::Double;
            out.d = d;
        } else if ((fn == 6 || fn == 7) && wt == 0) {
            uint64_t v = 0;
            if (!read_varint(p, end, v)) return false;
            out.kind = Value::Kind::Bool;
            out.b = v != 0;
        } else if (!skip_field(p, end, wt)) {
            return false;
        }
    }
    return true;
}

bool decode_geometry(const uint8_t* data, size_t len, MvtGeomType type, MvtFeature& feat, int& verts_left) {
    const uint8_t* p = data;
    const uint8_t* end = data + len;
    int32_t cx = 0, cy = 0;
    MvtRing ring;
    while (p < end) {
        uint64_t cmd_int = 0;
        if (!read_varint(p, end, cmd_int)) return false;
        const int cmd = static_cast<int>(cmd_int & 7);
        const int count = static_cast<int>(cmd_int >> 3);
        if (cmd == 1 || cmd == 2) { // MoveTo / LineTo
            for (int i = 0; i < count; ++i) {
                if (verts_left <= 0) return true;
                uint64_t dx = 0, dy = 0;
                if (!read_varint(p, end, dx) || !read_varint(p, end, dy)) return false;
                cx += static_cast<int32_t>(zigzag(dx));
                cy += static_cast<int32_t>(zigzag(dy));
                if (cmd == 1 && !ring.pts.empty()) {
                    if (type == MvtGeomType::Polygon || type == MvtGeomType::LineString)
                        feat.rings.push_back(std::move(ring));
                    ring = {};
                }
                ring.pts.push_back({cx, cy});
                --verts_left;
            }
        } else if (cmd == 7) { // ClosePath
            if (!ring.pts.empty() && type == MvtGeomType::Polygon) feat.rings.push_back(std::move(ring));
            ring = {};
        } else {
            return false;
        }
    }
    if (!ring.pts.empty()) {
        if (type == MvtGeomType::Point) {
            for (const auto& pt : ring.pts) feat.points.push_back(pt);
        } else {
            feat.rings.push_back(std::move(ring));
        }
    }
    return true;
}

// Only the large (HackberryPi) UI paints admin borders; the Cardputer keeps its vertex budget.
constexpr bool kParseBoundaries = KVX_UI_LARGE != 0;

bool want_geometry(const std::string& layer, const MvtFeature& feat) {
    if (layer == "earth") return feat.kind == "earth" || feat.kind.empty();
    if (layer == "water") return true;
    if (layer == "landcover") return true; // low-zoom Natural Earth / Daylight fills
    if (layer == "landuse") {
        return feat.kind == "park" || feat.kind == "forest" || feat.kind == "grass" ||
               feat.kind == "garden" || feat.kind == "wood" || feat.kind == "national_park" ||
               feat.kind == "scrub" || feat.kind == "recreation_ground";
    }
    if (layer == "roads") {
        // Protomaps kinds: highway, major_road, minor_road (+ path/rail…).
        // Without minor_road the city street grid never paints.
        return feat.kind == "highway" || feat.kind == "major_road" || feat.kind == "minor_road" ||
               feat.kind_detail == "motorway" || feat.kind_detail == "trunk" ||
               feat.kind_detail == "primary" || feat.kind_detail == "secondary" ||
               feat.kind_detail == "tertiary" || feat.kind_detail == "residential" ||
               feat.kind_detail == "unclassified" || feat.kind_detail == "living_street";
    }
    if (layer == "places") return true;
    // POIs are points; only keep named ones (hospitals, monuments, …).
    if (layer == "pois") return !feat.name.empty();
    if (layer == "boundaries") return kParseBoundaries; // country / province / county borders
    return false;
}

bool parse_feature(const uint8_t* data, size_t len, const std::vector<std::string>& keys,
                   const std::vector<Value>& values, const std::string& layer_name, MvtFeature& feat,
                   int& verts_left) {
    const uint8_t* p = data;
    const uint8_t* end = data + len;
    MvtGeomType gtype = MvtGeomType::Unknown;
    const uint8_t* geom = nullptr;
    size_t geom_len = 0;
    std::vector<uint32_t> tags;
    while (p < end) {
        uint64_t key = 0;
        if (!read_varint(p, end, key)) return false;
        const int fn = static_cast<int>(key >> 3);
        const int wt = static_cast<int>(key & 7);
        if (fn == 3 && wt == 0) {
            uint64_t v = 0;
            if (!read_varint(p, end, v)) return false;
            gtype = static_cast<MvtGeomType>(v);
        } else if (fn == 4 && wt == 2) {
            uint64_t n = 0;
            if (!read_varint(p, end, n) || static_cast<uint64_t>(end - p) < n) return false;
            geom = p;
            geom_len = static_cast<size_t>(n);
            p += geom_len;
        } else if (fn == 2 && wt == 2) {
            uint64_t n = 0;
            if (!read_varint(p, end, n) || static_cast<uint64_t>(end - p) < n) return false;
            const uint8_t* tp = p;
            const uint8_t* tend = p + static_cast<size_t>(n);
            p += static_cast<size_t>(n);
            while (tp < tend) {
                uint64_t a = 0, b = 0;
                if (!read_varint(tp, tend, a) || !read_varint(tp, tend, b)) return false;
                tags.push_back(static_cast<uint32_t>(a));
                tags.push_back(static_cast<uint32_t>(b));
            }
        } else if (!skip_field(p, end, wt)) {
            return false;
        }
    }
    for (size_t i = 0; i + 1 < tags.size(); i += 2) {
        const uint32_t ki = tags[i];
        const uint32_t vi = tags[i + 1];
        if (ki >= keys.size() || vi >= values.size()) continue;
        const std::string& k = keys[ki];
        const Value& v = values[vi];
        if (k == "kind" && v.kind == Value::Kind::Str) feat.kind = v.str;
        else if (k == "kind_detail" && v.kind == Value::Kind::Str) feat.kind_detail = v.str;
        else if (k == "name" && v.kind == Value::Kind::Str) feat.name = v.str;
        else if (k == "sort_rank" && v.kind == Value::Kind::Int) feat.sort_rank = static_cast<int>(v.i);
        else if (k == "min_zoom" && v.kind == Value::Kind::Int) feat.min_zoom = static_cast<int>(v.i);
        // Fallbacks when the primary `name` tag is absent (common for some POIs).
        else if (feat.name.empty() && v.kind == Value::Kind::Str &&
                 (k == "name:en" || k == "name:sk" || k == "name:es" || k == "name:latin" ||
                  k == "name:pronunciation")) {
            feat.name = v.str;
        }
    }
    feat.type = gtype;
    if (geom && geom_len && want_geometry(layer_name, feat)) {
        if (!decode_geometry(geom, geom_len, gtype, feat, verts_left)) return false;
    }
    return true;
}

bool parse_layer(const uint8_t* data, size_t len, MvtLayer& layer, int& verts_left) {
    const uint8_t* p = data;
    const uint8_t* end = data + len;
    std::vector<std::string> keys;
    std::vector<Value> values;
    std::vector<std::pair<const uint8_t*, size_t>> feats;
    while (p < end) {
        uint64_t key = 0;
        if (!read_varint(p, end, key)) return false;
        const int fn = static_cast<int>(key >> 3);
        const int wt = static_cast<int>(key & 7);
        if (fn == 1 && wt == 2) {
            uint64_t n = 0;
            if (!read_varint(p, end, n) || static_cast<uint64_t>(end - p) < n) return false;
            layer.name.assign(reinterpret_cast<const char*>(p), static_cast<size_t>(n));
            p += static_cast<size_t>(n);
        } else if (fn == 5 && wt == 0) {
            uint64_t v = 0;
            if (!read_varint(p, end, v)) return false;
            layer.extent = static_cast<int>(v);
        } else if (fn == 3 && wt == 2) {
            uint64_t n = 0;
            if (!read_varint(p, end, n) || static_cast<uint64_t>(end - p) < n) return false;
            keys.emplace_back(reinterpret_cast<const char*>(p), static_cast<size_t>(n));
            p += static_cast<size_t>(n);
        } else if (fn == 4 && wt == 2) {
            uint64_t n = 0;
            if (!read_varint(p, end, n) || static_cast<uint64_t>(end - p) < n) return false;
            Value v;
            if (!parse_value(p, static_cast<size_t>(n), v)) return false;
            values.push_back(std::move(v));
            p += static_cast<size_t>(n);
        } else if (fn == 2 && wt == 2) {
            uint64_t n = 0;
            if (!read_varint(p, end, n) || static_cast<uint64_t>(end - p) < n) return false;
            feats.emplace_back(p, static_cast<size_t>(n));
            p += static_cast<size_t>(n);
        } else if (!skip_field(p, end, wt)) {
            return false;
        }
    }
    // Skip layers we never paint / search.
    if (layer.name != "earth" && layer.name != "water" && layer.name != "landuse" &&
        layer.name != "landcover" && layer.name != "roads" && layer.name != "places" &&
        layer.name != "pois" && !(kParseBoundaries && layer.name == "boundaries"))
        return true;
    for (const auto& f : feats) {
        if (verts_left <= 0) break;
        MvtFeature feat;
        if (!parse_feature(f.first, f.second, keys, values, layer.name, feat, verts_left)) continue;
        if (feat.rings.empty() && feat.points.empty() && layer.name != "places" &&
            layer.name != "pois")
            continue;
        layer.features.push_back(std::move(feat));
    }
    return true;
}

} // namespace

bool mvt_parse(const uint8_t* data, size_t len, std::vector<MvtLayer>& out, int max_vertices,
               std::string& error) {
    out.clear();
    if (!data || len == 0) {
        error = "empty mvt";
        return false;
    }
    const uint8_t* p = data;
    const uint8_t* end = data + len;
    int verts_left = max_vertices > 0 ? max_vertices : 8000;
    // Collect layer blobs first, then decode paint order so roads are not starved
    // when earth/water polygons eat the vertex budget.
    std::vector<std::pair<const uint8_t*, size_t>> blobs;
    while (p < end) {
        uint64_t key = 0;
        if (!read_varint(p, end, key)) {
            error = "bad tile";
            return false;
        }
        const int fn = static_cast<int>(key >> 3);
        const int wt = static_cast<int>(key & 7);
        if (fn == 3 && wt == 2) {
            uint64_t n = 0;
            if (!read_varint(p, end, n) || static_cast<uint64_t>(end - p) < n) {
                error = "bad layer";
                return false;
            }
            blobs.emplace_back(p, static_cast<size_t>(n));
            p += static_cast<size_t>(n);
        } else if (!skip_field(p, end, wt)) {
            error = "skip";
            return false;
        }
    }
    auto layer_name = [](const uint8_t* data, size_t len) -> std::string {
        const uint8_t* q = data;
        const uint8_t* qend = data + len;
        while (q < qend) {
            uint64_t key = 0;
            if (!read_varint(q, qend, key)) return {};
            const int fn = static_cast<int>(key >> 3);
            const int wt = static_cast<int>(key & 7);
            if (fn == 1 && wt == 2) {
                uint64_t n = 0;
                if (!read_varint(q, qend, n) || static_cast<uint64_t>(qend - q) < n) return {};
                return std::string(reinterpret_cast<const char*>(q), static_cast<size_t>(n));
            }
            if (!skip_field(q, qend, wt)) return {};
        }
        return {};
    };
    auto rank = [](const std::string& n) {
        if (n == "earth") return 0;
        if (n == "landcover") return 1;
        if (n == "water") return 2;
        if (n == "landuse") return 3;
        if (n == "roads") return 4;
        if (n == "places") return 5;
        if (n == "pois") return 6;
        if (n == "boundaries") return 7; // last: borders only get what the base layers leave
        return 9;
    };
    std::vector<size_t> order(blobs.size());
    for (size_t i = 0; i < blobs.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return rank(layer_name(blobs[a].first, blobs[a].second)) <
               rank(layer_name(blobs[b].first, blobs[b].second));
    });
    // Reserve ~40% of the budget for roads so city streets still decode.
    const int road_reserve = verts_left / 2;
    int non_road_budget = verts_left - road_reserve;
    for (size_t oi : order) {
        const auto& blob = blobs[oi];
        const std::string name = layer_name(blob.first, blob.second);
        int budget = (name == "roads") ? (road_reserve + std::max(0, non_road_budget)) : non_road_budget;
        if (budget <= 0 && name != "roads") continue;
        int local = budget;
        MvtLayer layer;
        if (!parse_layer(blob.first, blob.second, layer, local)) {
            error = "layer parse";
            return false;
        }
        const int used = budget - local;
        if (name == "roads") {
            verts_left -= used;
        } else {
            non_road_budget -= used;
            verts_left -= used;
        }
        out.push_back(std::move(layer));
    }
    return true;
}

} // namespace tools
