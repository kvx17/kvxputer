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

    if (!gw.host_allowed(MapHostRole::PmtilesRange, map_limits::kPmtilesHost))
        return fail("protomaps host should be allowed for range");
    if (gw.host_allowed(MapHostRole::PackFile, "build.protomaps.com"))
        return fail("protomaps build must be blocked for pack");
    if (gw.host_allowed(MapHostRole::PackFile, "tile.openstreetmap.org"))
        return fail("osm tile host must be blocked for pack");
    if (gw.host_allowed(MapHostRole::NominatimSearch, "evil.example"))
        return fail("unknown host blocked for nominatim");
    if (gw.host_allowed(MapHostRole::PmtilesRange, map_limits::kPmtilesFallbackHost))
        return fail("fallback host blocked until enabled");
    gw.set_pmtiles_fallback(true);
    if (!gw.host_allowed(MapHostRole::PmtilesRange, map_limits::kPmtilesFallbackHost))
        return fail("fallback host should be allowed when enabled");

    gw.set_pack_host("files.example.com");
    if (!gw.host_allowed(MapHostRole::PackFile, "files.example.com"))
        return fail("pack host should be allowed when set");

    gw.set_transport([&](const MapHttpRequest& req) {
        MapHttpResponse r;
        if (req.role == MapHostRole::PmtilesRange) {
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
        auto r = gw.fetch_pmtiles_range(0, 127);
        if (r.status != 429) return fail("expected 429");
        if (!gw.online_tiles_blocked()) return fail("session should block after 429");
        auto r2 = gw.fetch_pmtiles_range(0, 127);
        if (r2.error.empty()) return fail("further pmtiles requests blocked this session");
    }

    gw.clear_session_block();
    gw.set_kill_switch(false);
    {
        std::string reason;
        if (gw.can_request(MapHostRole::PmtilesRange, reason)) return fail("kill switch should block");
    }

    // Unbounded / missing end range rejected without transport.
    MapGateway gw4;
    gw4.reset_day_for_test(4);
    gw4.set_user_online(true);
    gw4.set_kill_switch(true);
    gw4.set_transport([](const MapHttpRequest&) {
        MapHttpResponse r;
        r.status = 200;
        r.body.assign(100, 'x');
        return r;
    });
    {
        MapHttpRequest req;
        req.role = MapHostRole::PmtilesRange;
        req.host = map_limits::kPmtilesHost;
        req.url = map_limits::kPmtilesUrl;
        req.range_start = 0;
        // no end
        auto r = gw4.request(req);
        if (r.error.find("range") == std::string::npos) return fail("unbounded range must fail");
    }
    {
        auto r = gw4.fetch_pmtiles_range(0, map_limits::kPmtilesMaxRangeBytes); // length = max+1
        if (r.error.find("large") == std::string::npos && r.error.find("range") == std::string::npos)
            return fail("oversize range must fail");
    }

    if (std::strstr(map_limits::kUserAgent, "kvxputerzero-map") == nullptr)
        return fail("user-agent must name the app");

    std::printf("map_gateway_test: ok\n");
    return 0;
}
