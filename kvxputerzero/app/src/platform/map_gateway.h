#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <sys/types.h>
#include <vector>

namespace platform {

enum class MapHostRole {
    NominatimSearch,
    PmtilesRange, // bounded Range against pinned Protomaps (or VersaTiles fallback)
    PackFile,     // user-supplied HTTPS origin (not used for basemap tiles)
};

struct MapHttpRequest {
    MapHostRole role{MapHostRole::PmtilesRange};
    std::string host;
    std::string url;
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

using MapHttpTransport = std::function<MapHttpResponse(const MapHttpRequest&)>;

class MapGateway {
public:
    MapGateway();

    void set_transport(MapHttpTransport t);
    void set_kill_switch(bool on);
    void set_user_online(bool on);
    void set_pack_host(const std::string& host);
    void set_pmtiles_fallback(bool on) { pmtiles_fallback_ = on; }
    // Higher request rate for coalesced region downloads (not for pan peeks).
    void set_pmtiles_bulk(bool on);
    // Kill in-flight curl children so a screen can leave without waiting on --max-time.
    void abort_curl();
    void clear_curl_abort();

    bool online_tiles_blocked() const { return pmtiles_session_blocked_; }
    void clear_session_block() { pmtiles_session_blocked_ = false; }

    bool host_allowed(MapHostRole role, const std::string& host) const;
    bool can_request(MapHostRole role, std::string& reason);

    void set_counts_for_test(int nominatim, int pmtiles, int pack);

    MapHttpResponse request(const MapHttpRequest& req);

    MapHttpResponse nominatim_search(const std::string& query);
    // Bounded range against the pinned archive. Both ends required; length capped.
    MapHttpResponse fetch_pmtiles_range(int64_t start, int64_t end_inclusive);

    bool download_pack(const std::string& url, const std::string& dest_path, int64_t expected_bytes,
                       std::string& error, const std::function<void(int64_t, int64_t)>& progress = {});

    void reset_day_for_test(int64_t day);
    int nominatim_count_today() const { return nominatim_today_; }
    int pmtiles_count_today() const { return pmtiles_today_; }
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
    bool pmtiles_fallback_{false};
    bool pmtiles_bulk_{false};

    mutable std::mutex mu_;
    int64_t day_{0};
    int nominatim_today_{0};
    int pmtiles_today_{0};
    int pack_today_{0};

    int64_t last_nominatim_ms_{0};
    int64_t last_pmtiles_ms_{0};
    int64_t last_pack_ms_{0};
    int pmtiles_inflight_{0};
    int pack_inflight_{0};
    bool pack_active_{false};

    int fail_count_nom_{0};
    int fail_count_pmtiles_{0};
    int fail_count_pack_{0};
    int64_t backoff_until_nom_{0};
    int64_t backoff_until_pmtiles_{0};
    int64_t backoff_until_pack_{0};
    int backoff_ms_nom_{0};
    int backoff_ms_pmtiles_{0};
    int backoff_ms_pack_{0};

    bool pmtiles_session_blocked_{false};

    mutable std::vector<pid_t> curl_pids_;
    mutable bool curl_abort_{false};
};

MapGateway& map_gateway();

} // namespace platform
