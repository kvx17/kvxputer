#include "map_search.h"

#define JSMN_STATIC
#include "third_party/jsmn/jsmn.h"
#include "json_scan.h"
#include "map_mvt.h"
#include "map_pmtiles.h"
#include "map_tiles.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unordered_map>

namespace tools {
namespace {

namespace fs = std::filesystem;
constexpr size_t kMaxEntries = 200000;
constexpr int kMaxVerts = 48000;
constexpr int kIndexVersion = 6; // 6: tile order spreads the cap over all regions

bool gunzip_tile(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) {
    if (in.size() >= 2 && in[0] == 0x1f && in[1] == 0x8b) {
        std::string err;
        return pmtiles_gunzip(in.data(), in.size(), out, 512 * 1024, err);
    }
    out = in;
    return !out.empty();
}

void feature_lonlat(const MapTileKey& key, int extent, int fx, int fy, double& lon, double& lat) {
    if (extent <= 0) extent = 4096;
    const double px = (static_cast<double>(key.x) + static_cast<double>(fx) / extent) * 256.0;
    const double py = (static_cast<double>(key.y) + static_cast<double>(fy) / extent) * 256.0;
    pixel_to_lonlat(px, py, key.z, lon, lat);
}

bool feature_center(const MvtFeature& f, int extent, int& fx, int& fy) {
    fx = fy = 0;
    int n = 0;
    if (!f.points.empty()) {
        fx = f.points[0].x;
        fy = f.points[0].y;
        return true;
    }
    if (!f.rings.empty() && !f.rings[0].pts.empty()) {
        for (const auto& p : f.rings[0].pts) {
            fx += p.x;
            fy += p.y;
            ++n;
        }
        if (n == 0) return false;
        fx /= n;
        fy /= n;
        return true;
    }
    (void)extent;
    return false;
}

bool want_index_place(const MvtFeature& f) {
    if (f.name.empty()) return false;
    if (f.kind == "neighbourhood" && f.min_zoom > 12) return false;
    return true;
}

bool want_index_road(const MvtFeature& f) {
    // Every named road in the blueprint is searchable.
    return !f.name.empty();
}

bool want_index_poi(const MvtFeature& f) {
    return !f.name.empty();
}

bool utf8_next(const std::string& s, size_t& i, uint32_t& cp) {
    if (i >= s.size()) return false;
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
        cp = c;
        ++i;
        return true;
    }
    if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
        cp = (c & 0x1Fu) << 6 | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
        i += 2;
        return true;
    }
    if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
        cp = (c & 0x0Fu) << 12 | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6 |
             (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
        i += 3;
        return true;
    }
    if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
        cp = (c & 0x07u) << 18 | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12 |
             (static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6 |
             (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
        i += 4;
        return true;
    }
    ++i;
    return false;
}

const std::unordered_map<uint32_t, char>& fold_map() {
    static const std::unordered_map<uint32_t, char> m = [] {
        std::unordered_map<uint32_t, char> out;
        auto add = [&](const char32_t* chars, char base) {
            for (const char32_t* p = chars; *p; ++p) out[static_cast<uint32_t>(*p)] = base;
        };
        // Latin + Slovak (á ä č ď é í ĺ ľ ň ó ô ŕ š ť ú ý ž) and neighbours.
        add(U"ÀÁÂÃÄÅĀĂĄàáâãäåāăą", 'a');
        add(U"ÇĆĈĊČçćĉċč", 'c');
        add(U"ĎĐďđ", 'd');
        add(U"ÈÉÊËĒĔĖĘĚèéêëēĕėęě", 'e');
        add(U"ĜĞĠĢĝğġģ", 'g');
        add(U"ĤĦĥħ", 'h');
        add(U"ÌÍÎÏĨĪĬĮİìíîïĩīĭįı", 'i');
        add(U"Ĵĵ", 'j');
        add(U"Ķķ", 'k');
        add(U"ĹĻĽĿŁĺļľŀł", 'l');
        add(U"ÑŃŅŇŊñńņňŋ", 'n');
        add(U"ÒÓÔÕÖØŌŎŐòóôõöøōŏő", 'o');
        add(U"ŔŖŘŕŗř", 'r');
        add(U"ŚŜŞŠśŝşš", 's');
        add(U"ŢŤŦţťŧ", 't');
        add(U"ÙÚÛÜŨŪŬŮŰŲùúûüũūŭůűų", 'u');
        add(U"Ŵŵ", 'w');
        add(U"ÝŸŶýÿŷ", 'y');
        add(U"ŹŻŽźżž", 'z');
        return out;
    }();
    return m;
}

} // namespace

void maps_search_tile_order(std::vector<MapTileKey>& keys) {
    // A multiplicative hash scatters x/y, so a cut-off index still covers every region.
    auto mix = [](const MapTileKey& k) {
        return (static_cast<uint32_t>(k.x) * 2654435761u) ^ (static_cast<uint32_t>(k.y) * 2246822519u);
    };
    std::sort(keys.begin(), keys.end(), [&](const MapTileKey& a, const MapTileKey& b) {
        return a.z != b.z ? a.z < b.z : mix(a) < mix(b);
    });
}

std::string maps_search_index_path() {
    return (fs::path(maps_data_dir()) / "search_index.tsv").string();
}

size_t maps_count_indexable_tiles(const std::string& tiles_dir, const std::string& archive_date,
                                  int min_z, int max_z) {
    if (tiles_dir.empty() || archive_date.empty()) return 0;
    // Region tiles now live in one pack file; count its index entries in range.
    RegionTilePack pack;
    pack.open(tiles_dir, archive_date, /*read_only=*/true);
    if (pack.size() > 0) {
        size_t n = 0;
        pack.for_each_key([&](const MapTileKey& k) {
            if (k.z >= min_z && k.z <= max_z) ++n;
        });
        return n;
    }
    // Legacy: individual .mvt files on disk.
    const fs::path root = fs::path(tiles_dir) / archive_date;
    std::error_code ec;
    if (!fs::is_directory(root, ec)) return 0;
    size_t n = 0;
    for (auto it = fs::recursive_directory_iterator(root, ec); it != fs::recursive_directory_iterator();
         ++it) {
        if (!it->is_regular_file(ec) || it->path().extension() != ".mvt") continue;
        int z = -1;
        try {
            z = std::stoi(it->path().parent_path().parent_path().filename().string());
        } catch (...) {
            continue;
        }
        if (z >= min_z && z <= max_z) ++n;
    }
    return n;
}

std::string maps_search_fold(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    const auto& m = fold_map();
    size_t i = 0;
    uint32_t cp = 0;
    while (utf8_next(s, i, cp)) {
        if (cp < 128) {
            const unsigned char c = static_cast<unsigned char>(cp);
            if (std::isalpha(c) || std::isdigit(c) || c == ' ' || c == '\'' || c == '-')
                out.push_back(static_cast<char>(std::tolower(c)));
            continue;
        }
        auto it = m.find(cp);
        if (it != m.end()) out.push_back(it->second);
    }
    return out;
}

std::string MapSearchIndex::dedup_key(const std::string& name_fold, double lat, double lon) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%s@%.3f,%.3f", name_fold.c_str(), lat, lon);
    return buf;
}

int MapSearchIndex::place_rank(const std::string& kind) {
    if (kind == "locality" || kind == "city") return 3;
    if (kind == "town") return 2;
    if (kind == "village" || kind == "municipality" || kind == "hamlet") return 1;
    if (kind == "country" || kind == "region" || kind == "state" || kind == "province") return 0;
    return -1;
}

void MapSearchIndex::rebuild_place_refs() {
    places_.clear();
    places_.reserve(4096);
    for (const auto& e : entries_) {
        const int r = place_rank(e.kind);
        if (r < 0) continue;
        places_.push_back(PlaceRef{e.lat, e.lon, e.name, r});
    }
}

std::string MapSearchIndex::nearest_place(double lat, double lon, int min_rank, int max_rank,
                                         double max_deg2) const {
    const PlaceRef* best = nullptr;
    double best_d = max_deg2;
    int best_rank = -1;
    for (const auto& p : places_) {
        if (p.rank < min_rank || p.rank > max_rank) continue;
        const double dlat = p.lat - lat;
        const double dlon = p.lon - lon;
        const double d2 = dlat * dlat + dlon * dlon;
        if (d2 > best_d) continue;
        // Prefer closer; on near-ties prefer higher-rank settlement.
        if (d2 < best_d * 0.85 || (best && p.rank > best_rank && d2 < best_d * 1.15) || !best) {
            best = &p;
            best_d = d2;
            best_rank = p.rank;
        }
    }
    return best ? best->name : std::string{};
}

std::string MapSearchIndex::city_near(double lat, double lon) const {
    // ~55 km for city/town/village; country/region as fallback (~1100 km).
    std::string city = nearest_place(lat, lon, 1, 3, 0.25);
    if (city.empty()) city = nearest_place(lat, lon, 0, 0, 100.0);
    return city;
}

void MapSearchIndex::assign_cities() {
    rebuild_place_refs();
    for (auto& e : entries_) {
        const int r = place_rank(e.kind);
        if (r >= 1) {
            // Settlement row: show enclosing country/region when available.
            e.city = nearest_place(e.lat, e.lon, 0, 0, 100.0);
        } else if (r == 0) {
            e.city.clear();
        } else {
            e.city = city_near(e.lat, e.lon);
        }
    }
    dirty_ = true;
}

void MapSearchIndex::clear() {
    entries_.clear();
    seen_.clear();
    places_.clear();
    source_tile_count_ = 0;
    dirty_ = true;
}

void MapSearchIndex::insert(Entry e) {
    if (e.name.empty() || entries_.size() >= kMaxEntries) return;
    e.name_lower = maps_search_fold(e.name);
    const std::string key = dedup_key(e.name_lower, e.lat, e.lon);
    if (!seen_.insert(key).second) return;
    const int r = place_rank(e.kind);
    if (r >= 0) places_.push_back(PlaceRef{e.lat, e.lon, e.name, r});
    entries_.push_back(std::move(e));
    dirty_ = true;
}

void MapSearchIndex::add(const std::string& name, const std::string& kind, double lat, double lon,
                         const std::string& city) {
    Entry e;
    e.name = name;
    e.kind = kind;
    e.city = city;
    e.lat = lat;
    e.lon = lon;
    insert(std::move(e));
}

void MapSearchIndex::swap_from(MapSearchIndex& other) {
    entries_.swap(other.entries_);
    seen_.swap(other.seen_);
    places_.swap(other.places_);
    source_tile_count_ = other.source_tile_count_;
    dirty_ = other.dirty_;
    other.clear();
    other.dirty_ = false;
}

void MapSearchIndex::merge_from(const MapSearchIndex& other) {
    for (const auto& e : other.entries_) {
        Entry copy;
        copy.name = e.name;
        copy.kind = e.kind;
        copy.city = e.city;
        copy.lat = e.lat;
        copy.lon = e.lon;
        insert(std::move(copy));
    }
}

bool MapSearchIndex::load(const std::string& path) {
    clear();
    dirty_ = false;
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    int version = 1;
    while (std::getline(in, line)) {
        if (line.rfind("# kvx-search ", 0) == 0) {
            try {
                version = std::stoi(line.substr(13));
            } catch (...) {
            }
            continue;
        }
        if (line.rfind("# tiles ", 0) == 0) {
            try {
                source_tile_count_ = static_cast<size_t>(std::stoull(line.substr(8)));
            } catch (...) {
            }
            continue;
        }
        if (line.empty() || line[0] == '#') continue;
        const auto t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        const auto t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue;
        const auto t3 = line.find('\t', t2 + 1);
        if (t3 == std::string::npos) continue;
        Entry e;
        e.name = line.substr(0, t1);
        e.kind = line.substr(t1 + 1, t2 - t1 - 1);
        // v4: name kind city lat lon — v3: name kind lat lon
        const auto t4 = line.find('\t', t3 + 1);
        try {
            if (t4 != std::string::npos) {
                e.city = line.substr(t2 + 1, t3 - t2 - 1);
                e.lat = std::stod(line.substr(t3 + 1, t4 - t3 - 1));
                e.lon = std::stod(line.substr(t4 + 1));
            } else {
                e.lat = std::stod(line.substr(t2 + 1, t3 - t2 - 1));
                e.lon = std::stod(line.substr(t3 + 1));
            }
        } catch (...) {
            continue;
        }
        insert(std::move(e));
    }
    dirty_ = false;
    // Older indexes missed streets/POIs/city; force rebuild.
    if (version < kIndexVersion) {
        clear();
        dirty_ = false;
        return false;
    }
    rebuild_place_refs();
    return true;
}

bool MapSearchIndex::save(const std::string& path) const {
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << "# kvx-search " << kIndexVersion << "\n";
    out << "# tiles " << source_tile_count_ << "\n";
    out << "# name\tkind\tcity\tlat\tlon\n";
    auto scrub = [](std::string s) {
        for (char& c : s) {
            if (c == '\t' || c == '\n' || c == '\r') c = ' ';
        }
        return s;
    };
    for (const auto& e : entries_) {
        out << scrub(e.name) << '\t' << scrub(e.kind) << '\t' << scrub(e.city) << '\t' << e.lat << '\t'
            << e.lon << '\n';
    }
    out.flush();
    return static_cast<bool>(out);
}

void MapSearchIndex::index_tile(const MapTileKey& key, const std::vector<uint8_t>& mvt_or_gzip,
                                int max_z) {
    if (key.z > max_z || mvt_or_gzip.empty() || entries_.size() >= kMaxEntries) return;
    std::vector<uint8_t> mvt;
    if (!gunzip_tile(mvt_or_gzip, mvt)) return;
    std::vector<MvtLayer> layers;
    std::string err;
    if (!mvt_parse(mvt.data(), mvt.size(), layers, kMaxVerts, err)) return;
    for (const auto& layer : layers) {
        const bool places = layer.name == "places";
        const bool roads = layer.name == "roads";
        const bool pois = layer.name == "pois";
        if (!places && !roads && !pois) continue;
        // POIs appear from mid zooms; streets/places at all zooms we store.
        if (pois && key.z < 11) continue;
        for (const auto& f : layer.features) {
            if (places && !want_index_place(f)) continue;
            if (roads && !want_index_road(f)) continue;
            if (pois && !want_index_poi(f)) continue;
            int fx = 0, fy = 0;
            if (!feature_center(f, layer.extent, fx, fy)) continue;
            double lon = 0, lat = 0;
            feature_lonlat(key, layer.extent, fx, fy, lon, lat);
            Entry e;
            e.name = f.name;
            if (pois) e.kind = f.kind.empty() ? "poi" : ("poi:" + f.kind);
            else if (places) e.kind = f.kind.empty() ? "place" : f.kind;
            else e.kind = "road";
            e.lat = lat;
            e.lon = lon;
            insert(std::move(e));
            if (entries_.size() >= kMaxEntries) return;
        }
    }
}

void MapSearchIndex::rebuild_from_tiles(const std::string& tiles_dir, const std::string& archive_date,
                                        int max_z, const std::atomic<bool>* stop) {
    clear();
    if (tiles_dir.empty() || archive_date.empty()) return;

    // Region tiles now live in one pack file. Read them from it; fall back to the legacy
    // per-tile directory walk only when there is no pack (bundled seeds / old installs).
    {
        RegionTilePack pack;
        pack.open(tiles_dir, archive_date, /*read_only=*/true);
        if (pack.size() > 0) {
            std::vector<MapTileKey> keys;
            pack.for_each_key([&](const MapTileKey& k) {
                if (k.z >= 8 && k.z <= max_z) keys.push_back(k);  // z<8 has no searchable names
            });
            source_tile_count_ = keys.size();
            maps_search_tile_order(keys);
            std::vector<uint8_t> bytes;
            for (const auto& key : keys) {
                if (stop && stop->load()) return;
                if (!pack.get(key, bytes)) continue;
                index_tile(key, bytes, max_z);
                if (entries_.size() >= kMaxEntries) break;
            }
            assign_cities();
            return;
        }
    }

    const fs::path root = fs::path(tiles_dir) / archive_date;
    std::error_code ec;
    if (!fs::is_directory(root, ec)) return;
    // Prefer mid zooms first (cities/streets/POIs); skip empty ocean world tiles last.
    std::vector<std::pair<int, fs::path>> files;
    for (auto it = fs::recursive_directory_iterator(root, ec); it != fs::recursive_directory_iterator();
         ++it) {
        if (stop && stop->load()) return;
        if (!it->is_regular_file(ec) || it->path().extension() != ".mvt") continue;
        const auto z_str = it->path().parent_path().parent_path().filename().string();
        int z = -1;
        try {
            z = std::stoi(z_str);
        } catch (...) {
            continue;
        }
        if (z < 0 || z > max_z) continue;
        // World seed z0–3 has almost no searchable names; skip for speed.
        if (z < 8) continue;
        files.push_back({z, it->path()});
    }
    if (stop && stop->load()) return;
    source_tile_count_ = files.size();
    std::sort(files.begin(), files.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [z, path] : files) {
        if (stop && stop->load()) return;
        MapTileKey key{};
        key.z = z;
        try {
            key.x = std::stoi(path.parent_path().filename().string());
            key.y = std::stoi(path.stem().string());
        } catch (...) {
            continue;
        }
        std::ifstream in(path, std::ios::binary);
        if (!in) continue;
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                   std::istreambuf_iterator<char>());
        index_tile(key, bytes, max_z);
        if (entries_.size() >= kMaxEntries) break;
    }
    assign_cities();
}

std::vector<MapSearchHit> MapSearchIndex::query(const std::string& q, int limit) const {
    std::vector<MapSearchHit> out;
    if (limit <= 0) return out;
    const std::string needle = maps_search_fold(q);
    if (needle.empty()) return out;
    for (const auto& e : entries_) {
        if (e.name_lower.find(needle) == std::string::npos) continue;
        MapSearchHit h;
        h.name = e.name;
        h.kind = e.kind;
        h.city = e.city;
        h.lat = e.lat;
        h.lon = e.lon;
        out.push_back(std::move(h));
        if (static_cast<int>(out.size()) >= limit) break;
    }
    return out;
}

std::vector<MapSearchHit> map_search_parse_nominatim(const std::string& json, int limit) {
    std::vector<MapSearchHit> out;
    if (json.empty() || limit <= 0) return out;
    jsmn_parser parser;
    jsmn_init(&parser);
    std::vector<jsmntok_t> tok(256);
    int n = jsmn_parse(&parser, json.c_str(), json.size(), tok.data(),
                       static_cast<unsigned>(tok.size()));
    if (n == JSMN_ERROR_NOMEM) {
        tok.resize(2048);
        jsmn_init(&parser);
        n = jsmn_parse(&parser, json.c_str(), json.size(), tok.data(),
                       static_cast<unsigned>(tok.size()));
    }
    if (n < 1 || tok[0].type != JSMN_ARRAY) return out;
    int i = 1;
    for (int a = 0; a < tok[0].size && static_cast<int>(out.size()) < limit; ++a) {
        if (tok[i].type != JSMN_OBJECT) {
            i = json::tok_end(tok.data(), i);
            continue;
        }
        MapSearchHit h;
        h.kind = "online";
        const int end = json::tok_end(tok.data(), i);
        for (int k = i + 1; k < end;) {
            if (tok[k].type != JSMN_STRING) break;
            const std::string key = json::tok_str(json.c_str(), tok.data(), k);
            const int v = k + 1;
            if (key == "display_name") {
                h.name = json::tok_str(json.c_str(), tok.data(), v);
            } else if (key == "lat" || key == "lon") {
                // Nominatim returns lat/lon as JSON strings.
                double num = 0;
                if (tok[v].type == JSMN_STRING) {
                    num = std::strtod(json.c_str() + tok[v].start, nullptr);
                } else {
                    num = json::tok_num(json.c_str(), tok.data(), v);
                }
                if (key == "lat") h.lat = num;
                else h.lon = num;
            }
            k = json::tok_end(tok.data(), v);
        }
        i = end;
        if (!h.name.empty()) {
            // "POI, street, City, Country" → city ≈ second-to-last segment.
            std::vector<std::string> parts;
            size_t start = 0;
            while (start <= h.name.size()) {
                const auto comma = h.name.find(',', start);
                std::string part = h.name.substr(
                    start, comma == std::string::npos ? std::string::npos : comma - start);
                while (!part.empty() && part.front() == ' ') part.erase(part.begin());
                while (!part.empty() && part.back() == ' ') part.pop_back();
                if (!part.empty()) parts.push_back(std::move(part));
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
            if (parts.size() >= 2) {
                h.name = parts.front();
                if (parts.size() == 2) {
                    h.city = parts[1];
                } else {
                    h.city = parts[parts.size() - 2];
                    if (parts.back().size() <= 24) {
                        h.city += ", ";
                        h.city += parts.back();
                    }
                }
            }
            out.push_back(std::move(h));
        }
    }
    return out;
}

} // namespace tools
