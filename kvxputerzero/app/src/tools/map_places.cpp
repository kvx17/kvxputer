#include "map_places.h"

#define JSMN_STATIC
#include "third_party/jsmn/jsmn.h"
#include "json_scan.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace tools {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEarth = 6371000.0;

std::string json_escape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
        case '\\': o += "\\\\"; break;
        case '"': o += "\\\""; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default: o += c; break;
        }
    }
    return o;
}

std::string read_file(const std::string& path) {
    std::ifstream in(path);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string new_id() {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(std::time(nullptr)));
    return buf;
}

} // namespace

const char* map_place_category_name(MapPlaceCategory c) {
    switch (c) {
    case MapPlaceCategory::Home: return "home";
    case MapPlaceCategory::Work: return "work";
    case MapPlaceCategory::Food: return "food";
    case MapPlaceCategory::Camp: return "camp";
    case MapPlaceCategory::Wifi: return "wifi";
    default: return "custom";
    }
}

MapPlaceCategory map_place_category_from(const std::string& s) {
    if (s == "home") return MapPlaceCategory::Home;
    if (s == "work") return MapPlaceCategory::Work;
    if (s == "food") return MapPlaceCategory::Food;
    if (s == "camp") return MapPlaceCategory::Camp;
    if (s == "wifi") return MapPlaceCategory::Wifi;
    return MapPlaceCategory::Custom;
}

double map_haversine_m(double lat1, double lon1, double lat2, double lon2) {
    const double p1 = lat1 * kPi / 180.0;
    const double p2 = lat2 * kPi / 180.0;
    const double dp = (lat2 - lat1) * kPi / 180.0;
    const double dl = (lon2 - lon1) * kPi / 180.0;
    const double sdp = std::sin(dp / 2.0);
    const double sdl = std::sin(dl / 2.0);
    const double a = sdp * sdp + std::cos(p1) * std::cos(p2) * sdl * sdl;
    const double under = 1.0 - a;
    const double c = 2.0 * std::atan2(std::sqrt(a), std::sqrt(under > 0 ? under : 0));
    return kEarth * c;
}

double map_bearing_deg(double lat1, double lon1, double lat2, double lon2) {
    const double p1 = lat1 * kPi / 180.0;
    const double p2 = lat2 * kPi / 180.0;
    const double dl = (lon2 - lon1) * kPi / 180.0;
    const double y = std::sin(dl) * std::cos(p2);
    const double x = std::cos(p1) * std::sin(p2) - std::sin(p1) * std::cos(p2) * std::cos(dl);
    double deg = std::atan2(y, x) * 180.0 / kPi;
    if (deg < 0) deg += 360.0;
    return deg;
}

std::vector<MapPlace> map_places_load(const std::string& path) {
    std::vector<MapPlace> out;
    const std::string js = read_file(path);
    if (js.empty()) return out;
    jsmn_parser p;
    jsmn_init(&p);
    std::vector<jsmntok_t> tok(512);
    int n = jsmn_parse(&p, js.c_str(), js.size(), tok.data(), static_cast<unsigned>(tok.size()));
    if (n < 0) {
        tok.resize(4096);
        jsmn_init(&p);
        n = jsmn_parse(&p, js.c_str(), js.size(), tok.data(), static_cast<unsigned>(tok.size()));
    }
    if (n < 1 || tok[0].type != JSMN_ARRAY) return out;
    int i = 1;
    for (int item = 0; item < tok[0].size && i < n; ++item) {
        if (tok[static_cast<size_t>(i)].type != JSMN_OBJECT) {
            i = tools::json::tok_end(tok.data(), i);
            continue;
        }
        MapPlace pl;
        pl.id = new_id();
        const int obj = i;
        const int end = tools::json::tok_end(tok.data(), obj);
        i = obj + 1;
        while (i < end) {
            if (tok[static_cast<size_t>(i)].type != JSMN_STRING) break;
            const std::string key = tools::json::tok_str(js.c_str(), tok.data(), i);
            const int v = i + 1;
            if (key == "id" && tok[static_cast<size_t>(v)].type == JSMN_STRING)
                pl.id = tools::json::tok_str(js.c_str(), tok.data(), v);
            else if (key == "name" && tok[static_cast<size_t>(v)].type == JSMN_STRING)
                pl.name = tools::json::tok_str(js.c_str(), tok.data(), v);
            else if (key == "category" && tok[static_cast<size_t>(v)].type == JSMN_STRING)
                pl.category = map_place_category_from(tools::json::tok_str(js.c_str(), tok.data(), v));
            else if (key == "notes" && tok[static_cast<size_t>(v)].type == JSMN_STRING)
                pl.notes = tools::json::tok_str(js.c_str(), tok.data(), v);
            else if (key == "lat") pl.lat = tools::json::tok_num(js.c_str(), tok.data(), v);
            else if (key == "lon") pl.lon = tools::json::tok_num(js.c_str(), tok.data(), v);
            else if (key == "alt") {
                pl.alt_m = tools::json::tok_num(js.c_str(), tok.data(), v);
                pl.has_alt = true;
            } else if (key == "created")
                pl.created = static_cast<int64_t>(tools::json::tok_num(js.c_str(), tok.data(), v));
            else if (key == "updated")
                pl.updated = static_cast<int64_t>(tools::json::tok_num(js.c_str(), tok.data(), v));
            else if (key == "pinned" && tok[static_cast<size_t>(v)].type == JSMN_PRIMITIVE) {
                const char c = js[static_cast<size_t>(tok[static_cast<size_t>(v)].start)];
                pl.pinned = (c == 't' || c == '1');
            }
            i = tools::json::tok_end(tok.data(), v);
        }
        i = end;
        if (!pl.name.empty()) out.push_back(std::move(pl));
    }
    return out;
}

bool map_places_save(const std::string& path, const std::vector<MapPlace>& places) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << "[\n";
    for (size_t i = 0; i < places.size(); ++i) {
        const auto& p = places[i];
        out << "  {\"id\":\"" << json_escape(p.id) << "\",\"name\":\"" << json_escape(p.name)
            << "\",\"category\":\"" << map_place_category_name(p.category) << "\",\"notes\":\""
            << json_escape(p.notes) << "\",\"lat\":" << p.lat << ",\"lon\":" << p.lon;
        if (p.has_alt) out << ",\"alt\":" << p.alt_m;
        out << ",\"created\":" << p.created << ",\"updated\":" << p.updated
            << ",\"pinned\":" << (p.pinned ? "true" : "false") << "}";
        if (i + 1 < places.size()) out << ",";
        out << "\n";
    }
    out << "]\n";
    return static_cast<bool>(out);
}

std::vector<MapPlaceName> map_pack_names_load(const std::string& packs_dir) {
    std::vector<MapPlaceName> out;
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(packs_dir, ec)) return out;
    for (const auto& de : fs::directory_iterator(packs_dir, ec)) {
        if (!de.is_regular_file(ec)) continue;
        const std::string name = de.path().filename().string();
        // Landmarks CSV next to region manifests (<id>.places.csv).
        if (name.size() < 12 || name.compare(name.size() - 11, 11, ".places.csv") != 0) continue;
        std::ifstream in(de.path());
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#') continue;
            if (line.rfind("name,", 0) == 0) continue;
            MapPlaceName n;
            std::istringstream ss(line);
            std::string lat_s, lon_s;
            if (!std::getline(ss, n.name, ',')) continue;
            if (!std::getline(ss, lat_s, ',')) continue;
            if (!std::getline(ss, lon_s, ',')) continue;
            std::getline(ss, n.klass, ',');
            try {
                n.lat = std::stod(lat_s);
                n.lon = std::stod(lon_s);
            } catch (...) {
                continue;
            }
            out.push_back(std::move(n));
        }
    }
    return out;
}

std::string map_nearest_place_name(const std::vector<MapPlaceName>& names, double lat, double lon,
                                   double max_m) {
    double best = max_m;
    std::string name;
    for (const auto& n : names) {
        const double d = map_haversine_m(lat, lon, n.lat, n.lon);
        if (d < best) {
            best = d;
            name = n.name;
        }
    }
    return name;
}

bool map_places_export_gpx(const std::string& path, const std::vector<MapPlace>& places) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<gpx version=\"1.1\" creator=\"kvxputerzero\">\n";
    for (const auto& p : places) {
        out << "  <wpt lat=\"" << p.lat << "\" lon=\"" << p.lon << "\">\n"
            << "    <name>" << p.name << "</name>\n";
        if (!p.notes.empty()) out << "    <desc>" << p.notes << "</desc>\n";
        if (p.has_alt) out << "    <ele>" << p.alt_m << "</ele>\n";
        out << "  </wpt>\n";
    }
    out << "</gpx>\n";
    return static_cast<bool>(out);
}

bool map_places_export_geojson(const std::string& path, const std::vector<MapPlace>& places) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << "{\"type\":\"FeatureCollection\",\"features\":[\n";
    for (size_t i = 0; i < places.size(); ++i) {
        const auto& p = places[i];
        out << "  {\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[" << p.lon
            << "," << p.lat << "]},\"properties\":{\"name\":\"" << json_escape(p.name)
            << "\",\"category\":\"" << map_place_category_name(p.category) << "\",\"notes\":\""
            << json_escape(p.notes) << "\"}}";
        if (i + 1 < places.size()) out << ",";
        out << "\n";
    }
    out << "]}\n";
    return static_cast<bool>(out);
}

bool map_places_export_csv(const std::string& path, const std::vector<MapPlace>& places) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << "name,category,lat,lon,alt,notes,pinned\n";
    for (const auto& p : places) {
        out << '"' << p.name << "\"," << map_place_category_name(p.category) << ',' << p.lat << ','
            << p.lon << ',' << (p.has_alt ? std::to_string(p.alt_m) : "") << ",\"" << p.notes << "\","
            << (p.pinned ? "1" : "0") << "\n";
    }
    return static_cast<bool>(out);
}

bool map_places_import_csv(const std::string& path, std::vector<MapPlace>& places) {
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    bool header = true;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        if (header) {
            header = false;
            if (line.find("name") != std::string::npos && line.find("lat") != std::string::npos) continue;
        }
        // Simple CSV: name,category,lat,lon,...
        MapPlace p;
        p.id = new_id();
        p.created = p.updated = static_cast<int64_t>(std::time(nullptr));
        std::istringstream ss(line);
        std::string cat, lat_s, lon_s, alt_s;
        if (line[0] == '"') {
            const auto end = line.find('"', 1);
            if (end == std::string::npos) continue;
            p.name = line.substr(1, end - 1);
            ss.clear();
            ss.str(line.substr(end + 2));
        } else if (!std::getline(ss, p.name, ','))
            continue;
        if (!std::getline(ss, cat, ',')) continue;
        if (!std::getline(ss, lat_s, ',')) continue;
        if (!std::getline(ss, lon_s, ',')) continue;
        std::getline(ss, alt_s, ',');
        try {
            p.lat = std::stod(lat_s);
            p.lon = std::stod(lon_s);
            if (!alt_s.empty()) {
                p.alt_m = std::stod(alt_s);
                p.has_alt = true;
            }
        } catch (...) {
            continue;
        }
        p.category = map_place_category_from(cat);
        places.push_back(std::move(p));
    }
    return true;
}

bool map_places_import_gpx(const std::string& path, std::vector<MapPlace>& places) {
    const std::string xml = read_file(path);
    if (xml.empty()) return false;
    size_t pos = 0;
    while (true) {
        const auto wpt = xml.find("<wpt ", pos);
        if (wpt == std::string::npos) break;
        MapPlace p;
        p.id = new_id();
        p.created = p.updated = static_cast<int64_t>(std::time(nullptr));
        auto lat_p = xml.find("lat=\"", wpt);
        auto lon_p = xml.find("lon=\"", wpt);
        if (lat_p != std::string::npos && lon_p != std::string::npos) {
            p.lat = std::atof(xml.c_str() + lat_p + 5);
            p.lon = std::atof(xml.c_str() + lon_p + 5);
        }
        const auto name_a = xml.find("<name>", wpt);
        const auto name_b = xml.find("</name>", wpt);
        if (name_a != std::string::npos && name_b != std::string::npos && name_b > name_a)
            p.name = xml.substr(name_a + 6, name_b - name_a - 6);
        else
            p.name = "Waypoint";
        const auto desc_a = xml.find("<desc>", wpt);
        const auto desc_b = xml.find("</desc>", wpt);
        if (desc_a != std::string::npos && desc_b != std::string::npos && desc_b > desc_a &&
            desc_a < xml.find("</wpt>", wpt))
            p.notes = xml.substr(desc_a + 6, desc_b - desc_a - 6);
        places.push_back(std::move(p));
        pos = wpt + 4;
    }
    return true;
}

bool map_places_import_geojson(const std::string& path, std::vector<MapPlace>& places) {
    const std::string js = read_file(path);
    if (js.empty()) return false;
    // Minimal: look for "coordinates":[lon,lat] near "name":"..."
    size_t pos = 0;
    while (true) {
        const auto c = js.find("\"coordinates\"", pos);
        if (c == std::string::npos) break;
        const auto lb = js.find('[', c);
        if (lb == std::string::npos) break;
        double lon = 0, lat = 0;
        if (std::sscanf(js.c_str() + lb + 1, "%lf , %lf", &lon, &lat) < 2 &&
            std::sscanf(js.c_str() + lb + 1, "%lf,%lf", &lon, &lat) < 2) {
            pos = c + 12;
            continue;
        }
        MapPlace p;
        p.id = new_id();
        p.created = p.updated = static_cast<int64_t>(std::time(nullptr));
        p.lat = lat;
        p.lon = lon;
        p.name = "Place";
        // Search backwards a bit for name
        const size_t start = c > 200 ? c - 200 : 0;
        const auto nkey = js.rfind("\"name\"", c);
        if (nkey != std::string::npos && nkey >= start) {
            const auto q1 = js.find('"', nkey + 6);
            const auto q2 = js.find('"', q1 == std::string::npos ? nkey : q1 + 1);
            if (q1 != std::string::npos && q2 != std::string::npos) p.name = js.substr(q1 + 1, q2 - q1 - 1);
        }
        places.push_back(std::move(p));
        pos = c + 12;
    }
    return true;
}

bool map_track_save_gpx(const std::string& path, const std::vector<MapTrackPoint>& pts,
                        const std::string& name) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<gpx version=\"1.1\" creator=\"kvxputerzero\" "
           "xmlns=\"http://www.topografix.com/GPX/1/1\">\n"
           "  <trk>\n    <name>"
        << name << "</name>\n    <trkseg>\n";
    for (const auto& pt : pts) {
        out << "      <trkpt lat=\"" << pt.lat << "\" lon=\"" << pt.lon << "\">";
        if (pt.alt_m != 0) out << "<ele>" << pt.alt_m << "</ele>";
        out << "</trkpt>\n";
    }
    out << "    </trkseg>\n  </trk>\n</gpx>\n";
    return static_cast<bool>(out);
}

bool map_track_load_gpx(const std::string& path, std::vector<MapTrackPoint>& pts) {
    pts.clear();
    const std::string xml = read_file(path);
    if (xml.empty()) return false;
    size_t pos = 0;
    while (true) {
        const auto t = xml.find("<trkpt ", pos);
        if (t == std::string::npos) break;
        MapTrackPoint pt;
        auto lat_p = xml.find("lat=\"", t);
        auto lon_p = xml.find("lon=\"", t);
        if (lat_p != std::string::npos) pt.lat = std::atof(xml.c_str() + lat_p + 5);
        if (lon_p != std::string::npos) pt.lon = std::atof(xml.c_str() + lon_p + 5);
        const auto ele_a = xml.find("<ele>", t);
        const auto ele_b = xml.find("</ele>", t);
        const auto end = xml.find("</trkpt>", t);
        if (ele_a != std::string::npos && ele_b != std::string::npos && ele_a < end)
            pt.alt_m = std::atof(xml.c_str() + ele_a + 5);
        pts.push_back(pt);
        pos = t + 6;
    }
    return !pts.empty();
}

} // namespace tools
