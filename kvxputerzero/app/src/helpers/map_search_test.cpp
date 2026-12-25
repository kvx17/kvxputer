#include "map_search.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int fail(const char* m) {
    std::printf("map_search_test: FAIL %s\n", m);
    return 1;
}

int main() {
    using tools::MapSearchHit;
    using tools::MapSearchIndex;

    MapSearchIndex idx;
    idx.add("Bratislava", "locality", 48.1486, 17.1077);
    idx.add("Buenos Aires", "locality", -34.6037, -58.3816);
    idx.add("Main Street", "road", 48.15, 17.11);
    idx.add("Bratislava Castle", "place", 48.142, 17.100);
    idx.add("Žilina", "locality", 49.2231, 18.7394);
    idx.add("Košice", "locality", 48.7164, 21.2611);
    idx.add("Trenčín", "locality", 48.8945, 18.0444);
    idx.add("Árpád Bridge", "road", 47.54, 19.04);
    idx.add("Slovakia", "country", 48.7, 19.7);
    idx.add("University Hospital", "poi:hospital", 48.15, 17.12);

    idx.assign_cities();

    auto hits = idx.query("brat", 8);
    if (hits.size() < 2) return fail("expected bratislava matches");
    if (hits[0].name.find("Bratislava") == std::string::npos) return fail("first hit name");

    hits = idx.query("main", 8);
    if (hits.size() != 1 || hits[0].kind != "road") return fail("road query");
    if (hits[0].city != "Bratislava") return fail("road city");

    hits = idx.query("hospital", 8);
    if (hits.size() != 1 || hits[0].city != "Bratislava") return fail("hospital city");
    if (idx.city_near(48.15, 17.11) != "Bratislava") return fail("city_near");

    hits = idx.query("zzz", 8);
    if (!hits.empty()) return fail("no false positives");

    // ASCII query must match diacritic / Slovak names on the Cardputer keyboard.
    if (tools::maps_search_fold("Žilina") != "zilina") return fail("fold zilina");
    if (tools::maps_search_fold("Košice") != "kosice") return fail("fold kosice");
    if (tools::maps_search_fold("Trenčín") != "trencin") return fail("fold trencin");
    if (tools::maps_search_fold("áÄôľ") != "aaol") return fail("fold slovak cluster");
    hits = idx.query("zilina", 8);
    if (hits.size() != 1 || hits[0].name != "Žilina") return fail("query zilina");
    hits = idx.query("kosice", 8);
    if (hits.size() != 1 || hits[0].name != "Košice") return fail("query kosice");
    hits = idx.query("trencin", 8);
    if (hits.size() != 1 || hits[0].name != "Trenčín") return fail("query trencin");
    hits = idx.query("arpad", 8);
    if (hits.size() != 1 || hits[0].kind != "road") return fail("query arpad");
    if (tools::maps_search_fold(hits[0].name).find("arpad") == std::string::npos) return fail("arpad fold");

    const char* nom = R"([
      {"display_name":"Obelisco, Buenos Aires","lat":"-34.6037","lon":"-58.3816"},
      {"display_name":"Paris, France","lat":"48.8566","lon":"2.3522"}
    ])";
    auto online = tools::map_search_parse_nominatim(nom, 5);
    if (online.size() != 2) return fail("nominatim parse count");
    if (online[0].name != "Obelisco") return fail("nominatim name");
    if (online[0].city != "Buenos Aires") return fail("nominatim city");
    if (online[0].lat > -34.0 || online[0].lon > -58.0) return fail("nominatim coords");
    if (online[1].name != "Paris" || online[1].city != "France") return fail("nominatim paris");

    idx.set_source_tile_count(42);
    const std::string path = "/tmp/kvx_search_index_test.tsv";
    if (!idx.save(path)) return fail("save");
    MapSearchIndex loaded;
    if (!loaded.load(path)) return fail("load");
    if (loaded.size() != idx.size()) return fail("load size");
    if (loaded.source_tile_count() != 42) return fail("load tile stamp");
    if (loaded.query("brat", 8).empty()) return fail("load query");
    hits = loaded.query("hospital", 8);
    if (hits.size() != 1 || hits[0].city != "Bratislava") return fail("load city");

    MapSearchIndex empty;
    if (!empty.save(path)) return fail("empty save");
    MapSearchIndex empty_loaded;
    if (!empty_loaded.load(path)) return fail("empty load must succeed");
    if (empty_loaded.size() != 0) return fail("empty load size");

    // Tile order under the cap: a big region (many tiles, low x) must not come entirely first.
    std::vector<tools::MapTileKey> keys;
    for (int x = 0; x < 900; ++x) keys.push_back({14, x, 5000});        // "Argentina"
    for (int x = 9000; x < 9100; ++x) keys.push_back({14, x, 2000});    // "Slovakia"
    keys.push_back({8, 140, 80});
    tools::maps_search_tile_order(keys);
    if (keys[0].z != 8) return fail("tile order: low zoom first");
    int small_in_first = 0;
    for (size_t i = 1; i <= 200; ++i) small_in_first += keys[i].x >= 9000;
    if (small_in_first < 5) return fail("tile order: small region reached early");

    std::printf("map_search_test: ok\n");
    return 0;
}
