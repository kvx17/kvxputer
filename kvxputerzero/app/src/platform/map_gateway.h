#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace platform {

enum class MapHostRole {
    NominatimSearch,
    OsmTileLive, // visible tiles only — never pack download
    PackFile,    // user-supplied HTTPS origin
};

struct MapHttpRequest {
    MapHostRole role{MapHostRole::OsmTileLive};
    std::string host; // e.g. tile.openstreetmap.org
    std::string url;  // full URL
    std::string if_none_match;
    std::string if_modified_since;
    int64_t range_start{-1};
    int64_t range_end{-1};
};

struct MapHttpResponse {
    int status{0};
    std::string body;
    std::string etag;
    std::string last_modified;
    std::string retry_after;
    std::string error;
};

// Injected transport for tests. Returns filled MapHttpResponse.
using MapHttpTransport = std::function<MapHttpResponse(const MapHttpRequest&)>;

class MapGateway {
public:
    MapGateway();

    void set_transport(MapHttpTransport t);
    void set_kill_switch(bool on); // false = block all
    void set_user_online(bool on); // user's Online setting (Off → false)
    void set_pack_host(const std::string& host); // empty = no pack downloads

    bool online_tiles_blocked() const { return osm_session_blocked_; }
    void clear_session_block() { osm_session_blocked_ = false; }

    // Policy checks without performing I/O (for unit tests).
    bool host_allowed(MapHostRole role, const std::string& host) const;
    bool can_request(MapHostRole role, std::string& reason);

    // Test helpers.
    void set_counts_for_test(int nominatim, int osm, int pack);

    MapHttpResponse request(const MapHttpRequest& req);

    // Convenience helpers.
    MapHttpResponse nominatim_search(const std::string& query);
    MapHttpResponse fetch_osm_tile(int z, int x, int y, const std::string& etag = {},
                                   const std::string& ims = {});
    // Resume-aware pack download into path (.part then rename). Returns false on policy/space fail.
    bool download_pack(const std::string& url, const std::string& dest_path, int64_t expected_bytes,
                       std::string& error, const std::function<void(int64_t, int64_t)>& progress = {});

    // Test/reset daily counters (unix day).
    void reset_day_for_test(int64_t day);
    int nominatim_count_today() const { return nominatim_today_; }
    int osm_count_today() const { return osm_today_; }
    int pack_count_today() const { return pack_today_; }

private:
    MapHttpResponse do_curl(const MapHttpRequest& req) const;
    void note_failure(MapHostRole role, int status, const std::string& retry_after);
    void note_success(MapHostRole role);
    void roll_day();
    bool wait_backoff(MapHostRole role, std::string& reason);

    MapHttpTransport transport_;
    bool kill_ok_{true};
    bool user_online_{true};
    std::string pack_host_;

    mutable std::mutex mu_;
    int64_t day_{0};
    int nominatim_today_{0};
    int osm_today_{0};
    int pack_today_{0};

    int64_t last_nominatim_ms_{0};
    int64_t last_osm_ms_{0};
    int64_t last_pack_ms_{0};
    int osm_inflight_{0};
    int pack_inflight_{0};
    bool pack_active_{false};

    int fail_count_nom_{0};
    int fail_count_osm_{0};
    int fail_count_pack_{0};
    int64_t backoff_until_nom_{0};
    int64_t backoff_until_osm_{0};
    int64_t backoff_until_pack_{0};
    int backoff_ms_nom_{0};
    int backoff_ms_osm_{0};
    int backoff_ms_pack_{0};

    bool osm_session_blocked_{false};
};

MapGateway& map_gateway();

} // namespace platform
