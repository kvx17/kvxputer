#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace tools {

struct MapTileKey {
    int z{0};
    int x{0};
    int y{0}; // XYZ (north-origin), not TMS
    bool operator==(const MapTileKey& o) const { return z == o.z && x == o.x && y == o.y; }
};

struct MapTileKeyHash {
    size_t operator()(const MapTileKey& k) const {
        return (static_cast<size_t>(k.z) << 28) ^ (static_cast<size_t>(k.x) << 14) ^
               static_cast<size_t>(k.y);
    }
};

// Decoded RGB565 tile (256×256).
struct MapTilePixels {
    MapTileKey key;
    std::vector<uint16_t> rgb565; // 256*256
    bool from_online{false};
    uint32_t last_use{0};
};

struct MapPackInfo {
    std::string id;
    std::string path;
    std::string name;
    double west{-180}, south{-90}, east{180}, north{90};
    int min_zoom{0};
    int max_zoom{14};
    int64_t bytes{0};
    std::string source_date;
};

// Slippy-map helpers (Web Mercator).
void lonlat_to_pixel(double lon, double lat, int zoom, double& px, double& py);
void pixel_to_lonlat(double px, double py, int zoom, double& lon, double& lat);
void lonlat_to_tile(double lon, double lat, int zoom, int& tx, int& ty);
double meters_per_pixel(double lat, int zoom);
std::string format_coord_decimal(double lat, double lon);
std::string format_coord_dms(double lat, double lon);
bool parse_coord(const std::string& text, double& lat, double& lon);

uint16_t map_rgb565(uint8_t r, uint8_t g, uint8_t b);
bool decode_png_to_rgb565(const uint8_t* data, size_t len, std::vector<uint16_t>& out, int& w, int& h);

class MbtilesPack {
public:
    MbtilesPack() = default;
    ~MbtilesPack();
    MbtilesPack(const MbtilesPack&) = delete;
    MbtilesPack& operator=(const MbtilesPack&) = delete;

    bool open(const std::string& path, std::string& error);
    void close();
    bool ok() const { return db_ != nullptr; }
    const MapPackInfo& info() const { return info_; }

    // Returns PNG bytes for XYZ tile. Empty if missing.
    std::vector<uint8_t> get_tile_png(int z, int x, int y) const;

private:
    void* db_{nullptr}; // sqlite3*
    MapPackInfo info_;
    bool tms_{true}; // MBTiles default row order
};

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

class TileResolver {
public:
    void set_packs_dir(const std::string& dir);
    void reload_packs();
    const std::vector<MapPackInfo>& packs() const { return pack_infos_; }
    bool has_packs() const { return !packs_.empty(); }

    void set_online_cache_dir(const std::string& dir);
    void set_online_fetch(bool enabled) { online_enabled_ = enabled; }
    bool online_enabled() const { return online_enabled_; }
    bool any_online_on_screen() const { return any_online_; }
    void clear_online_flag() { any_online_ = false; }

    // Resolve one tile: pack → online disk cache → parent oversample → (optional) online → placeholder.
    // If need_fetch is set, caller should request that tile via the gateway after idle debounce.
    MapTilePixels resolve(const MapTileKey& key, bool* need_fetch);

    // Store a freshly fetched online PNG (also writes disk cache).
    void store_online_tile(const MapTileKey& key, const std::vector<uint8_t>& png);

    void fill_placeholder(MapTilePixels& tile) const;

    std::string packs_dir() const { return packs_dir_; }
    int64_t packs_bytes() const;
    int64_t online_cache_bytes() const;
    void evict_online_cache(int64_t max_bytes);

    // Freeze already-fetched online PNGs in a bbox into a user MBTiles pack (no OSM bulk fetch).
    bool write_pack_from_online_cache(const std::string& out_path, const std::string& name, double west,
                                      double south, double east, double north, int min_z, int max_z,
                                      std::string& error) const;

private:
    bool load_from_packs(const MapTileKey& key, MapTilePixels& out);
    bool load_from_disk_cache(const MapTileKey& key, MapTilePixels& out);
    // Scale a lower-zoom pack/cache tile up when the exact zoom is missing.
    bool load_oversampled(const MapTileKey& key, MapTilePixels& out);
    std::string disk_cache_path(const MapTileKey& key) const;

    std::string packs_dir_;
    std::string online_cache_dir_;
    std::vector<std::unique_ptr<MbtilesPack>> packs_;
    std::vector<MapPackInfo> pack_infos_;
    TileCache cache_;
    bool online_enabled_{false};
    bool any_online_{false};
};

std::string maps_data_dir();
std::string maps_config_dir();
std::string maps_packs_dir();
// Read-only packs shipped with the .deb (e.g. Buenos Aires).
std::string maps_bundled_packs_dir();
std::string maps_online_cache_dir();
std::string maps_places_path();
std::string maps_tracks_dir();

} // namespace tools
