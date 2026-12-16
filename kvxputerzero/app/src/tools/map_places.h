#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tools {

enum class MapPlaceCategory {
    Home,
    Work,
    Food,
    Camp,
    Wifi,
    Custom,
};

struct MapPlace {
    std::string id;
    std::string name;
    MapPlaceCategory category{MapPlaceCategory::Custom};
    std::string notes;
    double lat{0};
    double lon{0};
    double alt_m{0};
    bool has_alt{false};
    int64_t created{0};
    int64_t updated{0};
    bool pinned{false};
};

struct MapPlaceName {
    std::string name;
    double lat{0};
    double lon{0};
    std::string klass;
};

const char* map_place_category_name(MapPlaceCategory c);
MapPlaceCategory map_place_category_from(const std::string& s);

std::vector<MapPlace> map_places_load(const std::string& path);
bool map_places_save(const std::string& path, const std::vector<MapPlace>& places);

std::vector<MapPlaceName> map_pack_names_load(const std::string& packs_dir);
std::string map_nearest_place_name(const std::vector<MapPlaceName>& names, double lat, double lon,
                                   double max_m = 5000.0);

double map_haversine_m(double lat1, double lon1, double lat2, double lon2);
double map_bearing_deg(double lat1, double lon1, double lat2, double lon2);

bool map_places_export_gpx(const std::string& path, const std::vector<MapPlace>& places);
bool map_places_export_geojson(const std::string& path, const std::vector<MapPlace>& places);
bool map_places_export_csv(const std::string& path, const std::vector<MapPlace>& places);
bool map_places_import_gpx(const std::string& path, std::vector<MapPlace>& places);
bool map_places_import_geojson(const std::string& path, std::vector<MapPlace>& places);
bool map_places_import_csv(const std::string& path, std::vector<MapPlace>& places);

struct MapTrackPoint {
    double lat{0};
    double lon{0};
    double alt_m{0};
    int64_t time{0};
};

bool map_track_save_gpx(const std::string& path, const std::vector<MapTrackPoint>& pts,
                        const std::string& name = "kvxputerzero Route");
bool map_track_load_gpx(const std::string& path, std::vector<MapTrackPoint>& pts);

} // namespace tools
