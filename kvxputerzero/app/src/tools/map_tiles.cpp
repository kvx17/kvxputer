#include "map_tiles.h"

#include "user_paths.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <stdio.h> // popen

#include <png.h>
#include <sqlite3.h>

namespace tools {
namespace {

namespace fs = std::filesystem;
constexpr double kPi = 3.14159265358979323846;
constexpr int kTile = 256;

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string read_text(const std::string& path) {
    std::ifstream in(path);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return trim(ss.str());
}

} // namespace

uint16_t map_rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

void lonlat_to_pixel(double lon, double lat, int zoom, double& px, double& py) {
    const double n = static_cast<double>(1 << zoom);
    lat = std::max(-85.05112878, std::min(85.05112878, lat));
    const double sin_lat = std::sin(lat * kPi / 180.0);
    px = (lon + 180.0) / 360.0 * n * kTile;
    py = (0.5 - std::log((1.0 + sin_lat) / (1.0 - sin_lat)) / (4.0 * kPi)) * n * kTile;
}

void pixel_to_lonlat(double px, double py, int zoom, double& lon, double& lat) {
    const double n = static_cast<double>(1 << zoom);
    lon = px / (n * kTile) * 360.0 - 180.0;
    const double y = 0.5 - py / (n * kTile);
    lat = 90.0 - 360.0 * std::atan(std::exp(-y * 2.0 * kPi)) / kPi;
}

void lonlat_to_tile(double lon, double lat, int zoom, int& tx, int& ty) {
    double px = 0, py = 0;
    lonlat_to_pixel(lon, lat, zoom, px, py);
    tx = static_cast<int>(std::floor(px / kTile));
    ty = static_cast<int>(std::floor(py / kTile));
    const int max = 1 << zoom;
    if (tx < 0) tx = 0;
    if (ty < 0) ty = 0;
    if (tx >= max) tx = max - 1;
    if (ty >= max) ty = max - 1;
}

double meters_per_pixel(double lat, int zoom) {
    return std::cos(lat * kPi / 180.0) * 156543.03392 / static_cast<double>(1 << zoom);
}

std::string format_coord_decimal(double lat, double lon) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.5f, %.5f", lat, lon);
    return buf;
}

std::string format_coord_dms(double lat, double lon) {
    auto one = [](double v, char pos, char neg) {
        const char hemi = v >= 0 ? pos : neg;
        v = std::fabs(v);
        const int d = static_cast<int>(v);
        const double mf = (v - d) * 60.0;
        const int m = static_cast<int>(mf);
        const double s = (mf - m) * 60.0;
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%d°%02d'%04.1f\"%c", d, m, s, hemi);
        return std::string(buf);
    };
    return one(lat, 'N', 'S') + " " + one(lon, 'E', 'W');
}

bool parse_coord(const std::string& text, double& lat, double& lon) {
    std::string t = trim(text);
    for (char& c : t) {
        if (c == ',') c = ' ';
    }
    // Decimal: lat lon
    {
        double a = 0, b = 0;
        if (std::sscanf(t.c_str(), "%lf %lf", &a, &b) == 2 && a >= -90 && a <= 90 && b >= -180 &&
            b <= 180) {
            lat = a;
            lon = b;
            return true;
        }
    }
    // DMS: 52°31'12.0"N 13°24'18.0"E (loose)
    int d1 = 0, m1 = 0, d2 = 0, m2 = 0;
    double s1 = 0, s2 = 0;
    char h1 = 0, h2 = 0;
    if (std::sscanf(t.c_str(), "%d°%d'%lf\"%c %d°%d'%lf\"%c", &d1, &m1, &s1, &h1, &d2, &m2, &s2,
                    &h2) == 8) {
        lat = d1 + m1 / 60.0 + s1 / 3600.0;
        lon = d2 + m2 / 60.0 + s2 / 3600.0;
        if (h1 == 'S' || h1 == 's') lat = -lat;
        if (h2 == 'W' || h2 == 'w') lon = -lon;
        return lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180;
    }
    return false;
}

namespace {

struct PngMem {
    const uint8_t* p;
    size_t left;
};

void png_read_fn(png_structp png, png_bytep out, png_size_t n) {
    auto* m = static_cast<PngMem*>(png_get_io_ptr(png));
    if (!m || n > m->left) {
        png_error(png, "short png");
        return;
    }
    std::memcpy(out, m->p, n);
    m->p += n;
    m->left -= n;
}

} // namespace

bool decode_png_to_rgb565(const uint8_t* data, size_t len, std::vector<uint16_t>& out, int& w, int& h) {
    out.clear();
    w = h = 0;
    if (!data || len < 8) return false;
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!png) return false;
    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_read_struct(&png, nullptr, nullptr);
        return false;
    }
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, nullptr);
        return false;
    }
    PngMem mem{data, len};
    png_set_read_fn(png, &mem, png_read_fn);
    png_read_info(png, info);
    w = static_cast<int>(png_get_image_width(png, info));
    h = static_cast<int>(png_get_image_height(png, info));
    const png_byte color = png_get_color_type(png, info);
    const png_byte bit = png_get_bit_depth(png, info);
    if (color == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (color == PNG_COLOR_TYPE_GRAY && bit < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (color == PNG_COLOR_TYPE_GRAY || color == PNG_COLOR_TYPE_GRAY_ALPHA) png_set_gray_to_rgb(png);
    if (bit == 16) png_set_strip_16(png);
    if (color == PNG_COLOR_TYPE_RGB || color == PNG_COLOR_TYPE_GRAY || color == PNG_COLOR_TYPE_PALETTE)
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    png_read_update_info(png, info);
    if (w <= 0 || h <= 0 || w > 1024 || h > 1024) {
        png_destroy_read_struct(&png, &info, nullptr);
        return false;
    }
    std::vector<png_bytep> rows(static_cast<size_t>(h));
    std::vector<uint8_t> rgba(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    for (int y = 0; y < h; ++y) rows[static_cast<size_t>(y)] = rgba.data() + static_cast<size_t>(y) * w * 4;
    png_read_image(png, rows.data());
    png_destroy_read_struct(&png, &info, nullptr);
    out.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
    for (int i = 0; i < w * h; ++i) {
        const uint8_t* p = rgba.data() + static_cast<size_t>(i) * 4;
        out[static_cast<size_t>(i)] = map_rgb565(p[0], p[1], p[2]);
    }
    return true;
}

MbtilesPack::~MbtilesPack() { close(); }

void MbtilesPack::close() {
    if (db_) {
        sqlite3_close(static_cast<sqlite3*>(db_));
        db_ = nullptr;
    }
}

bool verify_sha256_sidecar(const std::string& path) {
    const std::string side = path + ".sha256";
    if (!fs::exists(side)) return true; // no sidecar = skip
    const std::string expected = read_text(side);
    if (expected.size() < 64) return false;
    const std::string cmd = "sha256sum " + path + " 2>/dev/null";
    FILE* fp = ::popen(cmd.c_str(), "r");
    if (!fp) return false;
    char buf[128];
    const char* got = std::fgets(buf, sizeof(buf), fp);
    ::pclose(fp);
    if (!got) return false;
    return std::strncmp(buf, expected.c_str(), 64) == 0;
}

bool MbtilesPack::open(const std::string& path, std::string& error) {
    close();
    info_ = {};
    info_.path = path;
    info_.id = fs::path(path).stem().string();
    info_.name = info_.id;
    if (!verify_sha256_sidecar(path)) {
        error = "sha256 mismatch — deleting corrupt pack";
        std::error_code ec;
        fs::remove(path, ec);
        fs::remove(path + ".sha256", ec);
        return false;
    }
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        error = db ? sqlite3_errmsg(db) : "sqlite open failed";
        if (db) sqlite3_close(db);
        return false;
    }
    db_ = db;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT name,value FROM metadata", -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            const char* n = reinterpret_cast<const char*>(sqlite3_column_text(st, 0));
            const char* v = reinterpret_cast<const char*>(sqlite3_column_text(st, 1));
            if (!n || !v) continue;
            const std::string name = n;
            if (name == "name") info_.name = v;
            else if (name == "minzoom") info_.min_zoom = std::atoi(v);
            else if (name == "maxzoom") info_.max_zoom = std::atoi(v);
            else if (name == "bounds") {
                double w = 0, s = 0, e = 0, nlat = 0;
                if (std::sscanf(v, "%lf,%lf,%lf,%lf", &w, &s, &e, &nlat) == 4) {
                    info_.west = w;
                    info_.south = s;
                    info_.east = e;
                    info_.north = nlat;
                }
            } else if (name == "scheme" && std::string(v) == "xyz") {
                tms_ = false;
            }
        }
        sqlite3_finalize(st);
    }
    std::error_code ec;
    info_.bytes = static_cast<int64_t>(fs::file_size(path, ec));
    const std::string meta_json = fs::path(path).replace_extension(".json").string();
    const std::string js = read_text(meta_json);
    if (!js.empty()) {
        // Minimal: "source_date":"YYYY-MM-DD"
        const auto p = js.find("source_date");
        if (p != std::string::npos) {
            const auto q1 = js.find('"', p + 12);
            const auto q2 = js.find('"', q1 == std::string::npos ? p : q1 + 1);
            if (q1 != std::string::npos && q2 != std::string::npos && q2 > q1 + 1)
                info_.source_date = js.substr(q1 + 1, q2 - q1 - 1);
        }
    }
    return true;
}

std::vector<uint8_t> MbtilesPack::get_tile_png(int z, int x, int y) const {
    std::vector<uint8_t> out;
    if (!db_) return out;
    int row = y;
    if (tms_) row = (1 << z) - 1 - y;
    sqlite3_stmt* st = nullptr;
    const char* sql = "SELECT tile_data FROM tiles WHERE zoom_level=? AND tile_column=? AND tile_row=?";
    if (sqlite3_prepare_v2(static_cast<sqlite3*>(db_), sql, -1, &st, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int(st, 1, z);
    sqlite3_bind_int(st, 2, x);
    sqlite3_bind_int(st, 3, row);
    if (sqlite3_step(st) == SQLITE_ROW) {
        const void* blob = sqlite3_column_blob(st, 0);
        const int n = sqlite3_column_bytes(st, 0);
        if (blob && n > 0) {
            out.resize(static_cast<size_t>(n));
            std::memcpy(out.data(), blob, static_cast<size_t>(n));
        }
    }
    sqlite3_finalize(st);
    return out;
}

TileCache::TileCache(int capacity) : capacity_(capacity) {}

MapTilePixels* TileCache::get(const MapTileKey& key) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = map_.find(key);
    if (it == map_.end()) return nullptr;
    it->second.last_use = ++clock_;
    return &it->second;
}

void TileCache::put(MapTilePixels tile) {
    std::lock_guard<std::mutex> lock(mu_);
    tile.last_use = ++clock_;
    map_[tile.key] = std::move(tile);
    while (static_cast<int>(map_.size()) > capacity_) {
        auto oldest = map_.begin();
        for (auto it = map_.begin(); it != map_.end(); ++it) {
            if (it->second.last_use < oldest->second.last_use) oldest = it;
        }
        map_.erase(oldest);
    }
}

void TileCache::clear() {
    std::lock_guard<std::mutex> lock(mu_);
    map_.clear();
}

std::string maps_data_dir() { return tools::data_dir("maps"); }

std::string maps_config_dir() {
    const fs::path p = fs::path(tools::config_dir()) / "map";
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.string();
}

std::string maps_packs_dir() {
    const std::string override = read_text((fs::path(maps_config_dir()) / "pack_dir.txt").string());
    if (!override.empty()) {
        std::error_code ec;
        fs::create_directories(override, ec);
        return override;
    }
    const fs::path p = fs::path(maps_data_dir()) / "packs";
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.string();
}

std::string maps_bundled_packs_dir() {
#ifndef MAP_PACK_BUILD_PATH
#define MAP_PACK_BUILD_PATH ""
#endif
    if (const char* env = std::getenv("KVX_MAP_PACKS")) {
        if (env[0]) return env;
    }
    const char* candidates[] = {
        MAP_PACK_BUILD_PATH,
        "/usr/share/kvxputerzero/maps/packs",
        "/usr/local/share/kvxputerzero/maps/packs",
    };
    for (const char* c : candidates) {
        if (!c || !c[0]) continue;
        std::error_code ec;
        if (fs::is_directory(c, ec)) return c;
    }
    return {};
}

std::string maps_online_cache_dir() {
    const fs::path p = fs::path(maps_data_dir()) / "online-cache";
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.string();
}

std::string maps_places_path() { return (fs::path(maps_data_dir()) / "places.json").string(); }

std::string maps_tracks_dir() {
    const fs::path p = fs::path(maps_data_dir()) / "tracks";
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.string();
}

void TileResolver::set_packs_dir(const std::string& dir) { packs_dir_ = dir; }

void TileResolver::set_online_cache_dir(const std::string& dir) { online_cache_dir_ = dir; }

void TileResolver::reload_packs() {
    packs_.clear();
    pack_infos_.clear();
    cache_.clear();
    auto load_dir = [&](const std::string& dir) {
        if (dir.empty()) return;
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) return;
        for (const auto& de : fs::directory_iterator(dir, ec)) {
            if (!de.is_regular_file(ec)) continue;
            if (de.path().extension() != ".mbtiles") continue;
            // User packs win over bundled with the same id.
            const std::string id = de.path().stem().string();
            bool skip = false;
            for (const auto& info : pack_infos_) {
                if (info.id == id) {
                    skip = true;
                    break;
                }
            }
            if (skip) continue;
            auto pack = std::make_unique<MbtilesPack>();
            std::string err;
            if (!pack->open(de.path().string(), err)) continue;
            pack_infos_.push_back(pack->info());
            packs_.push_back(std::move(pack));
        }
    };
    // User first so they take precedence when ids collide.
    load_dir(packs_dir_);
    load_dir(maps_bundled_packs_dir());
}

void TileResolver::fill_placeholder(MapTilePixels& tile) const {
    tile.rgb565.assign(static_cast<size_t>(kTile * kTile), map_rgb565(40, 44, 52));
    tile.from_online = false;
    // Light checker so missing areas are obvious.
    for (int y = 0; y < kTile; ++y) {
        for (int x = 0; x < kTile; ++x) {
            if (((x >> 4) ^ (y >> 4)) & 1)
                tile.rgb565[static_cast<size_t>(y * kTile + x)] = map_rgb565(48, 52, 60);
        }
    }
}

bool TileResolver::load_from_packs(const MapTileKey& key, MapTilePixels& out) {
    for (auto& pack : packs_) {
        auto png = pack->get_tile_png(key.z, key.x, key.y);
        if (png.empty()) continue;
        int w = 0, h = 0;
        if (!decode_png_to_rgb565(png.data(), png.size(), out.rgb565, w, h)) continue;
        if (w != kTile || h != kTile) {
            // Accept and pad/crop to 256.
            std::vector<uint16_t> full(static_cast<size_t>(kTile * kTile), map_rgb565(40, 44, 52));
            const int cw = std::min(w, kTile);
            const int ch = std::min(h, kTile);
            for (int y = 0; y < ch; ++y)
                for (int x = 0; x < cw; ++x)
                    full[static_cast<size_t>(y * kTile + x)] =
                        out.rgb565[static_cast<size_t>(y * w + x)];
            out.rgb565 = std::move(full);
        }
        out.key = key;
        out.from_online = false;
        return true;
    }
    return false;
}

bool TileResolver::load_oversampled(const MapTileKey& key, MapTilePixels& out) {
    // Walk down zoom until a pack or disk-cache parent exists, then scale that quadrant up.
    for (int depth = 1; depth <= 8 && key.z - depth >= 0; ++depth) {
        const int pz = key.z - depth;
        const int px = key.x >> depth;
        const int py = key.y >> depth;
        MapTilePixels parent;
        if (!load_from_packs({pz, px, py}, parent) && !load_from_disk_cache({pz, px, py}, parent))
            continue;
        if (parent.rgb565.size() < static_cast<size_t>(kTile * kTile)) continue;
        const int scale = 1 << depth;
        const int src_sz = kTile / scale;
        if (src_sz < 1) continue;
        const int ox = (key.x & (scale - 1)) * src_sz;
        const int oy = (key.y & (scale - 1)) * src_sz;
        out.rgb565.resize(static_cast<size_t>(kTile * kTile));
        for (int row = 0; row < kTile; ++row) {
            const int sy = oy + row / scale;
            for (int col = 0; col < kTile; ++col) {
                const int sx = ox + col / scale;
                out.rgb565[static_cast<size_t>(row * kTile + col)] =
                    parent.rgb565[static_cast<size_t>(sy * kTile + sx)];
            }
        }
        out.key = key;
        out.from_online = parent.from_online;
        if (parent.from_online) any_online_ = true;
        return true;
    }
    return false;
}

std::string TileResolver::disk_cache_path(const MapTileKey& key) const {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%d/%d/%d.png", key.z, key.x, key.y);
    return (fs::path(online_cache_dir_) / buf).string();
}

bool TileResolver::load_from_disk_cache(const MapTileKey& key, MapTilePixels& out) {
    if (online_cache_dir_.empty()) return false;
    const std::string path = disk_cache_path(key);
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> png((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (png.empty()) return false;
    int w = 0, h = 0;
    if (!decode_png_to_rgb565(png.data(), png.size(), out.rgb565, w, h)) return false;
    if (w != kTile || h != kTile) return false;
    out.key = key;
    out.from_online = true;
    any_online_ = true;
    return true;
}

MapTilePixels TileResolver::resolve(const MapTileKey& key, bool* need_fetch) {
    if (need_fetch) *need_fetch = false;
    if (auto* hit = cache_.get(key)) {
        if (hit->from_online) any_online_ = true;
        return *hit;
    }
    MapTilePixels tile;
    tile.key = key;
    if (load_from_packs(key, tile)) {
        cache_.put(tile);
        return tile;
    }
    if (load_from_disk_cache(key, tile)) {
        cache_.put(tile);
        return tile;
    }
    // Prefer scaled parent tiles over checker placeholders when zooming past pack maxzoom.
    if (load_oversampled(key, tile)) {
        cache_.put(tile);
        return tile;
    }
    if (online_enabled_) {
        if (need_fetch) *need_fetch = true;
    }
    fill_placeholder(tile);
    // Do not cache placeholders — they may be filled later.
    return tile;
}

bool TileResolver::write_pack_from_online_cache(const std::string& out_path, const std::string& name,
                                                double west, double south, double east, double north,
                                                int min_z, int max_z, std::string& error) const {
    if (online_cache_dir_.empty()) {
        error = "no online cache";
        return false;
    }
    if (west >= east || south >= north) {
        error = "bad bbox";
        return false;
    }
    min_z = std::clamp(min_z, 0, 18);
    max_z = std::clamp(max_z, min_z, 18);

    sqlite3* db = nullptr;
    if (sqlite3_open(out_path.c_str(), &db) != SQLITE_OK) {
        error = "cannot create mbtiles";
        return false;
    }
    auto fail = [&](const char* msg) {
        error = msg;
        sqlite3_close(db);
        std::error_code ec;
        fs::remove(out_path, ec);
        return false;
    };
    if (sqlite3_exec(db,
                     "CREATE TABLE tiles (zoom_level INTEGER, tile_column INTEGER, tile_row INTEGER, "
                     "tile_data BLOB);"
                     "CREATE UNIQUE INDEX tile_index ON tiles (zoom_level, tile_column, tile_row);"
                     "CREATE TABLE metadata (name TEXT, value TEXT);",
                     nullptr, nullptr, nullptr) != SQLITE_OK)
        return fail("schema");

    auto meta = [&](const char* k, const std::string& v) {
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(db, "INSERT INTO metadata(name,value) VALUES(?,?)", -1, &st, nullptr) !=
            SQLITE_OK)
            return;
        sqlite3_bind_text(st, 1, k, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, v.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(st);
        sqlite3_finalize(st);
    };
    meta("name", name);
    meta("format", "png");
    meta("type", "baselayer");
    meta("version", "1");
    meta("description", "Frozen from on-device online tile cache");
    meta("attribution", "© OpenStreetMap contributors");
    {
        char b[96];
        std::snprintf(b, sizeof(b), "%g,%g,%g,%g", west, south, east, north);
        meta("bounds", b);
        std::snprintf(b, sizeof(b), "%d", min_z);
        meta("minzoom", b);
        std::snprintf(b, sizeof(b), "%d", max_z);
        meta("maxzoom", b);
    }

    sqlite3_stmt* ins = nullptr;
    if (sqlite3_prepare_v2(db,
                           "INSERT OR REPLACE INTO tiles(zoom_level,tile_column,tile_row,tile_data) "
                           "VALUES(?,?,?,?)",
                           -1, &ins, nullptr) != SQLITE_OK)
        return fail("prepare insert");

    int written = 0;
    for (int z = min_z; z <= max_z; ++z) {
        int tx0 = 0, ty0 = 0, tx1 = 0, ty1 = 0;
        lonlat_to_tile(west, north, z, tx0, ty0);
        lonlat_to_tile(east, south, z, tx1, ty1);
        if (tx0 > tx1) std::swap(tx0, tx1);
        if (ty0 > ty1) std::swap(ty0, ty1);
        for (int ty = ty0; ty <= ty1; ++ty) {
            for (int tx = tx0; tx <= tx1; ++tx) {
                char rel[64];
                std::snprintf(rel, sizeof(rel), "%d/%d/%d.png", z, tx, ty);
                const fs::path path = fs::path(online_cache_dir_) / rel;
                std::ifstream in(path, std::ios::binary);
                if (!in) continue;
                std::vector<uint8_t> png((std::istreambuf_iterator<char>(in)),
                                         std::istreambuf_iterator<char>());
                if (png.empty()) continue;
                const int tms_row = (1 << z) - 1 - ty;
                sqlite3_bind_int(ins, 1, z);
                sqlite3_bind_int(ins, 2, tx);
                sqlite3_bind_int(ins, 3, tms_row);
                sqlite3_bind_blob(ins, 4, png.data(), static_cast<int>(png.size()), SQLITE_TRANSIENT);
                if (sqlite3_step(ins) == SQLITE_DONE) ++written;
                sqlite3_reset(ins);
            }
        }
    }
    sqlite3_finalize(ins);
    sqlite3_close(db);
    if (written == 0) {
        std::error_code ec;
        fs::remove(out_path, ec);
        error = "no cached tiles in view";
        return false;
    }
    return true;
}

void TileResolver::store_online_tile(const MapTileKey& key, const std::vector<uint8_t>& png) {
    if (png.empty()) return;
    if (!online_cache_dir_.empty()) {
        const fs::path path = disk_cache_path(key);
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (out) out.write(reinterpret_cast<const char*>(png.data()),
                           static_cast<std::streamsize>(png.size()));
        // meta with timestamp for LRU / min-keep
        std::ofstream meta(path.string() + ".meta", std::ios::trunc);
        if (meta) meta << "time=" << std::time(nullptr) << "\n";
        evict_online_cache(50LL * 1024 * 1024); // keep in sync with map_limits::kOnlineCacheMaxBytes
    }
    MapTilePixels tile;
    tile.key = key;
    int w = 0, h = 0;
    if (!decode_png_to_rgb565(png.data(), png.size(), tile.rgb565, w, h) || w != kTile || h != kTile)
        return;
    tile.from_online = true;
    any_online_ = true;
    cache_.put(std::move(tile));
}

int64_t TileResolver::packs_bytes() const {
    int64_t n = 0;
    for (const auto& p : pack_infos_) n += p.bytes;
    return n;
}

int64_t TileResolver::online_cache_bytes() const {
    if (online_cache_dir_.empty()) return 0;
    int64_t n = 0;
    std::error_code ec;
    if (!fs::is_directory(online_cache_dir_, ec)) return 0;
    for (const auto& de : fs::recursive_directory_iterator(online_cache_dir_, ec)) {
        if (de.is_regular_file(ec)) n += static_cast<int64_t>(de.file_size(ec));
    }
    return n;
}

void TileResolver::evict_online_cache(int64_t max_bytes) {
    if (online_cache_dir_.empty()) return;
    struct Entry {
        fs::path path;
        int64_t size;
        std::time_t mtime;
    };
    std::vector<Entry> files;
    int64_t total = 0;
    std::error_code ec;
    const auto now = std::time(nullptr);
    const auto min_keep = static_cast<std::time_t>(7) * 86400; // map_limits::kOnlineCacheMinKeepDays
    for (const auto& de : fs::recursive_directory_iterator(online_cache_dir_, ec)) {
        if (!de.is_regular_file(ec)) continue;
        if (de.path().extension() != ".png") continue;
        Entry e;
        e.path = de.path();
        e.size = static_cast<int64_t>(de.file_size(ec));
        e.mtime = static_cast<std::time_t>(fs::last_write_time(de, ec).time_since_epoch().count());
        // Prefer .meta time when present.
        const auto meta = read_text(de.path().string() + ".meta");
        if (meta.find("time=") == 0) e.mtime = static_cast<std::time_t>(std::atoll(meta.c_str() + 5));
        total += e.size;
        files.push_back(e);
    }
    if (total <= max_bytes) return;
    std::sort(files.begin(), files.end(), [](const Entry& a, const Entry& b) { return a.mtime < b.mtime; });
    for (const auto& e : files) {
        if (total <= max_bytes) break;
        if (now - e.mtime < min_keep) continue; // honor min keep
        fs::remove(e.path, ec);
        fs::remove(e.path.string() + ".meta", ec);
        total -= e.size;
    }
}

} // namespace tools
