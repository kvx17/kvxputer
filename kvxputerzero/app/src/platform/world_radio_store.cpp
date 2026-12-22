#include "world_radio_store.h"

#define JSMN_STATIC
#include "../tools/third_party/jsmn/jsmn.h"
#include "../tools/json_scan.h"
#include "../tools/user_paths.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace platform {
namespace {

constexpr int kMaxFavorites = 100;
constexpr int kMaxRecents = 20;

std::string station_json(const RadioStation& s) {
    std::ostringstream o;
    o << "{\"stationuuid\":\"" << tools::json::escape(s.uuid) << "\","
      << "\"name\":\"" << tools::json::escape(s.name) << "\","
      << "\"url_resolved\":\"" << tools::json::escape(s.url_resolved) << "\","
      << "\"country\":\"" << tools::json::escape(s.country) << "\","
      << "\"countrycode\":\"" << tools::json::escape(s.countrycode) << "\","
      << "\"codec\":\"" << tools::json::escape(s.codec) << "\","
      << "\"tags\":\"" << tools::json::escape(s.tags) << "\","
      << "\"favicon\":\"" << tools::json::escape(s.favicon) << "\","
      << "\"bitrate\":" << s.bitrate << ","
      << "\"lastcheckok\":" << s.lastcheckok << ","
      << "\"votes\":" << s.votes << ","
      << "\"clickcount\":" << s.clickcount << ","
      << "\"geo_lat\":" << s.geo_lat << ","
      << "\"geo_long\":" << s.geo_long << ","
      << "\"has_geo\":" << (s.has_geo ? "true" : "false") << "}";
    return o.str();
}

RadioStation parse_station(const char* js, const jsmntok_t* t, int obj_i) {
    RadioStation s;
    auto get = [&](const char* key) { return tools::json::obj_get(js, t, obj_i, key); };
    s.uuid = tools::json::tok_str(js, t, get("stationuuid"));
    s.name = tools::json::tok_str(js, t, get("name"));
    s.url_resolved = tools::json::tok_str(js, t, get("url_resolved"));
    s.country = tools::json::tok_str(js, t, get("country"));
    s.countrycode = tools::json::tok_str(js, t, get("countrycode"));
    s.codec = tools::json::tok_str(js, t, get("codec"));
    s.tags = tools::json::tok_str(js, t, get("tags"));
    s.favicon = tools::json::tok_str(js, t, get("favicon"));
    s.bitrate = static_cast<int>(tools::json::tok_num(js, t, get("bitrate")));
    s.lastcheckok = static_cast<int>(tools::json::tok_num(js, t, get("lastcheckok")));
    s.votes = static_cast<int>(tools::json::tok_num(js, t, get("votes")));
    s.clickcount = static_cast<int>(tools::json::tok_num(js, t, get("clickcount")));
    s.geo_lat = tools::json::tok_num(js, t, get("geo_lat"));
    s.geo_long = tools::json::tok_num(js, t, get("geo_long"));
    const int hg = get("has_geo");
    if (hg >= 0 && t[hg].type == JSMN_PRIMITIVE) {
        s.has_geo = js[t[hg].start] == 't';
    } else {
        s.has_geo = s.geo_lat != 0.0 || s.geo_long != 0.0;
    }
    return s;
}

std::vector<RadioStation> parse_array(const char* js, const jsmntok_t* t, int arr_i) {
    std::vector<RadioStation> out;
    if (arr_i < 0 || t[arr_i].type != JSMN_ARRAY) return out;
    int i = arr_i + 1;
    for (int m = 0; m < t[arr_i].size; ++m) {
        if (t[i].type == JSMN_OBJECT) out.push_back(parse_station(js, t, i));
        i = tools::json::tok_end(t, i);
    }
    return out;
}

} // namespace

WorldRadioStore world_radio_load() {
    WorldRadioStore store;
    const std::string path = tools::config_file("world_radio.json");
    std::ifstream in(path);
    if (!in) return store;
    std::stringstream buf;
    buf << in.rdbuf();
    const std::string body = buf.str();
    if (body.empty()) return store;

    std::vector<jsmntok_t> tokens(8192);
    jsmn_parser parser;
    jsmn_init(&parser);
    const int n = jsmn_parse(&parser, body.c_str(), body.size(), tokens.data(),
                             static_cast<unsigned>(tokens.size()));
    if (n < 1 || tokens[0].type != JSMN_OBJECT) return store;

    const char* js = body.c_str();
    const auto* t = tokens.data();
    store.favorites = parse_array(js, t, tools::json::obj_get(js, t, 0, "favorites"));
    store.recents = parse_array(js, t, tools::json::obj_get(js, t, 0, "recents"));
    store.last_uuid = tools::json::tok_str(js, t, tools::json::obj_get(js, t, 0, "last_uuid"));

    const int set_i = tools::json::obj_get(js, t, 0, "settings");
    if (set_i >= 0 && t[set_i].type == JSMN_OBJECT) {
        auto& s = store.settings;
        const std::string order =
            tools::json::tok_str(js, t, tools::json::obj_get(js, t, set_i, "order"));
        if (!order.empty()) s.order = order;
        const int rev = tools::json::obj_get(js, t, set_i, "reverse");
        if (rev >= 0 && t[rev].type == JSMN_PRIMITIVE) s.reverse = js[t[rev].start] == 't';
        const int hb = tools::json::obj_get(js, t, set_i, "hidebroken");
        if (hb >= 0 && t[hb].type == JSMN_PRIMITIVE) s.hidebroken = js[t[hb].start] == 't';
        const int lim = tools::json::obj_get(js, t, set_i, "limit");
        if (lim >= 0) s.limit = static_cast<int>(tools::json::tok_num(js, t, lim));
        const int rad = tools::json::obj_get(js, t, set_i, "globe_radius_km");
        if (rad >= 0) s.globe_radius_km = static_cast<int>(tools::json::tok_num(js, t, rad));
        const int resume = tools::json::obj_get(js, t, set_i, "resume_last");
        if (resume >= 0 && t[resume].type == JSMN_PRIMITIVE)
            s.resume_last = js[t[resume].start] == 't';
        const int sleep = tools::json::obj_get(js, t, set_i, "sleep_minutes");
        if (sleep >= 0) s.sleep_minutes = static_cast<int>(tools::json::tok_num(js, t, sleep));
    }
    if (store.settings.limit != 20 && store.settings.limit != 40 && store.settings.limit != 80) {
        store.settings.limit = 40;
    }
    return store;
}

void world_radio_save(const WorldRadioStore& store) {
    const std::string path = tools::config_file("world_radio.json");
    std::ostringstream o;
    o << "{\n  \"favorites\":[";
    for (size_t i = 0; i < store.favorites.size(); ++i) {
        if (i) o << ',';
        o << station_json(store.favorites[i]);
    }
    o << "],\n  \"recents\":[";
    for (size_t i = 0; i < store.recents.size(); ++i) {
        if (i) o << ',';
        o << station_json(store.recents[i]);
    }
    o << "],\n  \"settings\":{"
      << "\"order\":\"" << tools::json::escape(store.settings.order) << "\","
      << "\"reverse\":" << (store.settings.reverse ? "true" : "false") << ","
      << "\"hidebroken\":" << (store.settings.hidebroken ? "true" : "false") << ","
      << "\"limit\":" << store.settings.limit << ","
      << "\"globe_radius_km\":" << store.settings.globe_radius_km << ","
      << "\"resume_last\":" << (store.settings.resume_last ? "true" : "false") << ","
      << "\"sleep_minutes\":" << store.settings.sleep_minutes << "},"
      << "\n  \"last_uuid\":\"" << tools::json::escape(store.last_uuid) << "\"\n}\n";

    std::ofstream out(path, std::ios::trunc);
    if (out) out << o.str();
}

bool world_radio_is_favorite(const WorldRadioStore& store, const std::string& uuid) {
    for (const auto& s : store.favorites) {
        if (s.uuid == uuid) return true;
    }
    return false;
}

void world_radio_toggle_favorite(WorldRadioStore& store, const RadioStation& station) {
    if (station.uuid.empty()) return;
    for (auto it = store.favorites.begin(); it != store.favorites.end(); ++it) {
        if (it->uuid == station.uuid) {
            store.favorites.erase(it);
            world_radio_save(store);
            return;
        }
    }
    store.favorites.insert(store.favorites.begin(), station);
    if (static_cast<int>(store.favorites.size()) > kMaxFavorites) {
        store.favorites.resize(static_cast<size_t>(kMaxFavorites));
    }
    world_radio_save(store);
}

void world_radio_add_recent(WorldRadioStore& store, const RadioStation& station) {
    if (station.uuid.empty()) return;
    store.recents.erase(std::remove_if(store.recents.begin(), store.recents.end(),
                                       [&](const RadioStation& s) { return s.uuid == station.uuid; }),
                        store.recents.end());
    store.recents.insert(store.recents.begin(), station);
    if (static_cast<int>(store.recents.size()) > kMaxRecents) {
        store.recents.resize(static_cast<size_t>(kMaxRecents));
    }
    store.last_uuid = station.uuid;
    world_radio_save(store);
}

RadioSearchOpts world_radio_search_opts(const WorldRadioSettings& s, int offset) {
    RadioSearchOpts o;
    o.order = s.order;
    o.reverse = s.reverse;
    o.hidebroken = s.hidebroken;
    o.limit = s.limit;
    o.offset = offset;
    return o;
}

} // namespace platform
