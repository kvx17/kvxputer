#include "map_gateway.h"
#include "map_limits.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace {

int fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return 1;
}

} // namespace

int main() {
    using namespace platform;

    MapGateway gw;
    gw.reset_day_for_test(1);
    gw.set_kill_switch(true);
    gw.set_user_online(true);

    if (!gw.host_allowed(MapHostRole::OsmTileLive, "tile.openstreetmap.org"))
        return fail("osm tile host should be allowed for live");
    if (gw.host_allowed(MapHostRole::PackFile, "tile.openstreetmap.org"))
        return fail("osm tile host must be blocked for pack");
    if (gw.host_allowed(MapHostRole::PackFile, "build.protomaps.com"))
        return fail("protomaps build must be blocked");
    if (gw.host_allowed(MapHostRole::NominatimSearch, "evil.example"))
        return fail("unknown host blocked for nominatim");

    gw.set_pack_host("files.example.com");
    if (!gw.host_allowed(MapHostRole::PackFile, "files.example.com"))
        return fail("pack host should be allowed when set");

    gw.set_transport([&](const MapHttpRequest& req) {
        MapHttpResponse r;
        if (req.role == MapHostRole::OsmTileLive) {
            r.status = 429;
            r.retry_after = "2";
            return r;
        }
        r.status = 200;
        r.body = "[]";
        return r;
    });

    {
        MapHttpRequest req;
        req.role = MapHostRole::NominatimSearch;
        req.host = "nominatim.openstreetmap.org";
        req.url = "https://nominatim.openstreetmap.org/search?q=x";
        auto r = gw.request(req);
        if (r.status != 200) return fail("nominatim should succeed");
        if (gw.nominatim_count_today() != 1) return fail("nominatim day count");
    }

    {
        MapHttpRequest req;
        req.role = MapHostRole::NominatimSearch;
        req.host = "nominatim.openstreetmap.org";
        req.url = "https://nominatim.openstreetmap.org/search?q=y";
        auto r = gw.request(req);
        if (r.error.find("rate") == std::string::npos && r.error.find("nominatim") == std::string::npos)
            return fail("expected nominatim rate limit");
    }

    {
        MapHttpRequest req;
        req.role = MapHostRole::OsmTileLive;
        req.host = "tile.openstreetmap.org";
        req.url = "https://tile.openstreetmap.org/1/0/0.png";
        auto r = gw.request(req);
        if (r.status != 429) return fail("expected 429");
        if (!gw.online_tiles_blocked()) return fail("session should block after 429");
        auto r2 = gw.request(req);
        if (r2.error.empty()) return fail("further osm requests blocked this session");
    }

    gw.clear_session_block();
    gw.set_kill_switch(false);
    {
        std::string reason;
        if (gw.can_request(MapHostRole::OsmTileLive, reason)) return fail("kill switch should block");
    }

    // Daily cap
    MapGateway gw2;
    gw2.reset_day_for_test(2);
    gw2.set_user_online(true);
    gw2.set_kill_switch(true);
    gw2.set_counts_for_test(map_limits::kNominatimMaxPerDay, map_limits::kOsmTileMaxPerDay,
                            map_limits::kPackMaxPerDay);
    {
        std::string reason;
        if (gw2.can_request(MapHostRole::NominatimSearch, reason))
            return fail("nominatim daily cap");
        if (gw2.can_request(MapHostRole::OsmTileLive, reason)) return fail("osm daily cap");
        if (gw2.can_request(MapHostRole::PackFile, reason)) return fail("pack daily cap");
    }

    // Allow-list block on request
    MapGateway gw3;
    gw3.reset_day_for_test(3);
    gw3.set_user_online(true);
    gw3.set_transport([](const MapHttpRequest&) {
        MapHttpResponse r;
        r.status = 200;
        return r;
    });
    {
        MapHttpRequest req;
        req.role = MapHostRole::OsmTileLive;
        req.host = "evil.example";
        req.url = "https://evil.example/1.png";
        auto r = gw3.request(req);
        if (r.error.find("allow") == std::string::npos) return fail("allow-list should block");
    }

    if (std::strstr(map_limits::kUserAgent, "kvxputerzero-map") == nullptr)
        return fail("user-agent must name the app");

    std::printf("map_gateway_test: ok\n");
    return 0;
}
