#pragma once

#include "map_paint.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace tools {

struct MapTileKey {
    int z{0};
    int x{0};
    int y{0}; // XYZ (north-origin)
    bool operator==(const MapTileKey& o) const { return z == o.z && x == o.x && y == o.y; }
};

struct MapTileKeyHash {
    size_t operator()(const MapTileKey& k) const {
        return (static_cast<size_t>(k.z) << 28) ^ (static_cast<size_t>(k.x) << 14) ^
               static_cast<size_t>(k.y);
    }
};

struct MapTilePixels {
    MapTileKey key;
    std::vector<uint16_t> rgb565; // 256*256
    std::vector<MapPaintLabel> labels;
    bool from_online{false};
    uint32_t last_use{0};
};

struct MapPackInfo {
    std::string id;
    std::string path; // manifest path
    std::string name;
    double west{-180}, south{-90}, east{180}, north{90};
    int min_zoom{0};
    int max_zoom{15};
    int64_t bytes{0};
    std::string source_date;
};

void lonlat_to_pixel(double lon, double lat, int zoom, double& px, double& py);
void pixel_to_lonlat(double px, double py, int zoom, double& lon, double& lat);
void lonlat_to_tile(double lon, double lat, int zoom, int& tx, int& ty);
double meters_per_pixel(double lat, int zoom);
std::string format_coord_decimal(double lat, double lon);
std::string format_coord_dms(double lat, double lon);
bool parse_coord(const std::string& text, double& lat, double& lon);

uint16_t map_rgb565(uint8_t r, uint8_t g, uint8_t b);

class TileCache {
public:
    explicit TileCache(int capacity = 12);

    MapTilePixels* get(const MapTileKey& key);
    void put(MapTilePixels tile);
    void clear();

private:
    int capacity_;
    uint32_t clock_{1};
    std::unordered_map<MapTileKey, MapTilePixels, MapTileKeyHash> map_;
    mutable std::mutex mu_;
};

struct MapRegionManifest {
    std::string id;
    std::string name;
    double west{0}, south{0}, east{0}, north{0};
    int min_zoom{0};
    int max_zoom{15};
    int64_t bytes{0};
    std::string archive_date;
};

class TileResolver {
public:
    void set_packs_dir(const std::string& dir);
    void set_tiles_dir(const std::string& dir);
    void set_online_cache_dir(const std::string& dir);
    void set_archive_date(const std::string& date) { archive_date_ = date; }
    void set_theme(MapPaintTheme theme) { theme_ = theme; }
    void set_paint_layers(MapPaintLayers layers) {
        paint_layers_ = layers;
        cache_.clear();
    }
    MapPaintLayers paint_layers() const { return paint_layers_; }
    void reload_packs();
    const std::vector<MapPackInfo>& packs() const { return pack_infos_; }
    bool has_packs() const { return !pack_infos_.empty(); }

    void set_online_fetch(bool enabled) { online_enabled_ = enabled; }
    bool online_enabled() const { return online_enabled_; }
    bool any_online_on_screen() const { return any_online_; }
    void clear_online_flag() { any_online_ = false; }

    // Resolve: memory → installed region → peek cache → (optional online) → placeholder.
    MapTilePixels resolve(const MapTileKey& key, bool* need_fetch);

    // Store a freshly fetched compressed (gzip) or raw MVT tile into the peek cache and paint it.
    void store_online_tile(const MapTileKey& key, const std::vector<uint8_t>& mvt_or_gzip);

    // Store a region tile (already in shared tiles dir); paints into LRU.
    void store_region_tile(const MapTileKey& key, const std::vector<uint8_t>& mvt_or_gzip);

    void fill_placeholder(MapTilePixels& tile) const;

    std::string packs_dir() const { return packs_dir_; }
    std::string tiles_dir() const { return tiles_dir_; }
    int64_t packs_bytes() const;
    int64_t online_cache_bytes() const;
    void evict_online_cache(int64_t max_bytes);

    bool region_covers(const MapRegionManifest& m, const MapTileKey& key) const;
    bool any_region_covers(const MapTileKey& key) const;
    // Highest max_zoom among installed regions covering this lon/lat, or -1 if none.
    int max_offline_zoom_at(double lat, double lon) const;
    const std::vector<MapRegionManifest>& manifests() const { return manifests_; }

    // Write/read region manifests under packs_dir.
    bool save_manifest(const MapRegionManifest& m, std::string& error);
    bool load_manifest(const std::string& path, MapRegionManifest& m, std::string& error) const;
    void delete_region(const std::string& id);

    std::string tile_disk_path(const MapTileKey& key, bool peek) const;
    bool paint_from_bytes(const MapTileKey& key, const std::vector<uint8_t>& bytes, bool from_online,
                          MapTilePixels& out);

private:
    bool load_painted(const std::string& path, const MapTileKey& key, bool from_online, MapTilePixels& out);
    // Build a z+N view by nearest-neighbor upscaling a crop of a lower-zoom parent tile.
    bool overzoom_from_parent(const MapTileKey& key, MapTilePixels& out);

    std::string packs_dir_;
    std::string tiles_dir_;
    std::string online_cache_dir_;
    std::string archive_date_;
    std::vector<MapPackInfo> pack_infos_;
    std::vector<MapRegionManifest> manifests_;
    TileCache cache_;
    MapPaintTheme theme_{map_theme_night()};
    MapPaintLayers paint_layers_{};
    bool online_enabled_{false};
    bool any_online_{false};
};

std::string maps_data_dir();
std::string maps_config_dir();
std::string maps_packs_dir();
std::string maps_bundled_packs_dir();
std::string maps_tiles_dir();
std::string maps_online_cache_dir();
std::string maps_places_path();
std::string maps_tracks_dir();

int64_t maps_free_bytes(const std::string& path);

} // namespace tools
