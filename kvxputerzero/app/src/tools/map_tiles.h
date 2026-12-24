#pragma once

#include "map_paint.h"

#include <cstdint>
#include <fstream>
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
    bool stand_in{false}; // drawn from a parent tile while the real one is fetched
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

// All of a region's tiles in ONE file (tiles.pack) plus a small index (tiles.idx),
// instead of one file per tile. One-file-per-tile exhausted the device's inodes on
// whole-country downloads (millions of tiny files -> dpkg/everything fails with ENOSPC
// while bytes remain free), made retry "verify" do millions of stats, and made deletion
// take half an hour. A pack is 2 inodes regardless of tile count.
//
// Pack record (self-describing so the index can be rebuilt by scanning): little-endian
//   [u32 z][u32 x][u32 y][u32 len][len bytes]. Index record: [u32 z][u32 x][u32 y][u64 off][u32 len]
// where off is the byte offset of the tile data (after the 16-byte header).
class RegionTilePack {
public:
    // Open <tiles_dir>/<date>/tiles.pack (+ .idx), loading the index into memory. Idempotent:
    // re-opening the same path is a no-op. Creates the files lazily on first put().
    // read_only: never write the .idx (for a reader sharing files with the writing resolver).
    void open(const std::string& tiles_dir, const std::string& date, bool read_only = false);
    bool is_open() const;

    bool contains(const MapTileKey& key) const;
    bool get(const MapTileKey& key, std::vector<uint8_t>& out) const;
    void put(const MapTileKey& key, const std::vector<uint8_t>& bytes);  // dedups; thread-safe
    void flush();
    void for_each_key(const std::function<void(const MapTileKey&)>& fn) const;

    size_t size() const;
    void remove_files();                                                  // delete pack + idx
    void keep_only(const std::function<bool(const MapTileKey&)>& keep);   // compacting GC

private:
    struct Entry { uint64_t off{0}; uint32_t len{0}; };
    bool ensure_streams();                 // open pack_ (create if missing); call under mu_
    void scan_pack_from(uint64_t offset);  // recover index records by scanning the pack tail

    std::string dir_;
    std::string pack_path_, idx_path_;
    mutable std::fstream pack_;  // read+write binary
    std::ofstream idx_;          // append binary
    std::unordered_map<MapTileKey, Entry, MapTileKeyHash> index_;
    uint64_t pack_end_{0};
    unsigned since_flush_{0};
    bool read_only_{false};
    mutable std::mutex mu_;
};

class TileResolver {
public:
    void set_packs_dir(const std::string& dir);
    void set_tiles_dir(const std::string& dir);
    void set_online_cache_dir(const std::string& dir);
    void set_archive_date(const std::string& date) {
        archive_date_ = date;
        open_region_pack();
    }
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

    // Region-download path: store the tile blob in the region pack only — no gunzip/parse/paint.
    // Painting every tile while downloading a whole country is pure CPU waste (the user can't
    // see them) and serializes the fetch; the view repaints from the pack on demand.
    void store_region_tile_raw(const MapTileKey& key, const std::vector<uint8_t>& mvt_or_gzip);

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
    // Split delete so the caller can run the fast manifest update on the UI thread and the
    // slow tile cleanup (pack compaction / legacy file removal) on a worker. Call the manifest
    // step first; purge reads the (now-updated) manifests to decide which tiles to keep.
    void delete_region_manifest(const std::string& id);  // remove manifest + reload (fast)
    void purge_uncovered_tiles();                         // drop tiles no region covers (slow)

    std::string tile_disk_path(const MapTileKey& key, bool peek) const;
    bool paint_from_bytes(const MapTileKey& key, const std::vector<uint8_t>& bytes, bool from_online,
                          MapTilePixels& out);

    // Is this region tile already stored (pack or legacy individual file)? Used by the
    // download to skip tiles already fetched — an in-memory index lookup, not a disk stat.
    bool has_region_tile(const MapTileKey& key) const;
    // Flush the region pack's buffered writes to disk (call when a download finishes).
    void flush_region_pack() { region_pack_.flush(); }

private:
    bool load_painted(const std::string& path, const MapTileKey& key, bool from_online, MapTilePixels& out);
    // Read a region tile from the pack (preferred) or a legacy individual file, then paint.
    bool load_region_painted(const MapTileKey& key, MapTilePixels& out);
    void open_region_pack() {
        if (!tiles_dir_.empty() && !archive_date_.empty()) region_pack_.open(tiles_dir_, archive_date_);
    }
    // Build a z+N view by nearest-neighbor upscaling a crop of a lower-zoom parent tile.
    bool overzoom_from_parent(const MapTileKey& key, MapTilePixels& out);

    std::string packs_dir_;
    std::string tiles_dir_;
    std::string online_cache_dir_;
    std::string archive_date_;
    std::vector<MapPackInfo> pack_infos_;
    std::vector<MapRegionManifest> manifests_;
    RegionTilePack region_pack_;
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
