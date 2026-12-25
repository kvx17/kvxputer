#pragma once

#include "map_tiles.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace tools {

struct MapSearchHit {
    std::string name;
    std::string kind; // saved | landmark | place | road | online | poi:…
    std::string city; // nearest locality / country for disambiguation
    double lat{0};
    double lon{0};
};

// Offline name → lat/lon index. Built from downloaded MVT place/road labels;
// saved places and landmarks are merged at query time by the screen.
class MapSearchIndex {
public:
    void clear();
    bool load(const std::string& path);
    bool save(const std::string& path) const;

    // Extract searchable names from one stored tile (gzip or raw MVT).
    // Only z <= max_z is indexed; higher zooms add little and cost a lot.
    void index_tile(const MapTileKey& key, const std::vector<uint8_t>& mvt_or_gzip, int max_z = 12);

    // Scan installed region tiles under tiles_dir/<archive_date>/z/x/y.mvt.
    void rebuild_from_tiles(const std::string& tiles_dir, const std::string& archive_date,
                            int max_z = 10, const std::atomic<bool>* stop = nullptr);

    // Fill Entry::city from nearest locality (fallback country). Call after rebuild
    // or before persisting a download batch.
    void assign_cities();

    void add(const std::string& name, const std::string& kind, double lat, double lon,
             const std::string& city = {});

    std::vector<MapSearchHit> query(const std::string& q, int limit = 8) const;

    // Nearest settlement/country name for an arbitrary lat/lon (saved places, etc.).
    std::string city_near(double lat, double lon) const;

    size_t size() const { return entries_.size(); }
    bool dirty() const { return dirty_; }
    void clear_dirty() { dirty_ = false; }

    // How many z>=min_z tiles the persisted index was built from (0 if unknown).
    size_t source_tile_count() const { return source_tile_count_; }
    void set_source_tile_count(size_t n) { source_tile_count_ = n; }

    // Replace contents (used when a background rebuild finishes).
    void swap_from(MapSearchIndex& other);
    // Dedup-merge another index into this one.
    void merge_from(const MapSearchIndex& other);

private:
    struct Entry {
        std::string name_lower;
        std::string name;
        std::string kind;
        std::string city;
        double lat{0};
        double lon{0};
    };

    struct PlaceRef {
        double lat{0};
        double lon{0};
        std::string name;
        int rank{0}; // 3 city/locality, 2 town, 1 village, 0 country/region
    };

    static std::string dedup_key(const std::string& name_fold, double lat, double lon);
    static int place_rank(const std::string& kind);
    void insert(Entry e);
    void rebuild_place_refs();
    std::string nearest_place(double lat, double lon, int min_rank, int max_rank,
                              double max_deg2) const;

    std::vector<Entry> entries_;
    std::unordered_set<std::string> seen_;
    std::vector<PlaceRef> places_;
    size_t source_tile_count_{0};
    bool dirty_{false};
};

std::string maps_search_index_path();

// Order tiles for indexing under the entry cap: low zooms first (towns of every region), then each
// zoom spread across the map, so one big region cannot fill the index before a small one starts.
void maps_search_tile_order(std::vector<MapTileKey>& keys);

// Count installed .mvt tiles at z >= min_z (region detail; world seed is z0–3).
size_t maps_count_indexable_tiles(const std::string& tiles_dir, const std::string& archive_date,
                                  int min_z = 8, int max_z = 14);

// Case + diacritic fold for offline search (á/ä→a, š→s, ľ→l, ô→o, …).
// Keeps letters, digits, spaces, apostrophe and hyphen so multi-word queries work.
std::string maps_search_fold(const std::string& s);

// Parse Nominatim JSON array into hits (display_name / lat / lon).
std::vector<MapSearchHit> map_search_parse_nominatim(const std::string& json, int limit = 5);

} // namespace tools
