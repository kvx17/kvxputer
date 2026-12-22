#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace platform {

// One Radio Browser station. Favicon is stored but not drawn on the 320x170 UI.
struct RadioStation {
    std::string uuid;
    std::string name;
    std::string url_resolved;
    std::string country;
    std::string countrycode;
    std::string codec;
    std::string tags;
    std::string favicon;
    int bitrate{0};
    int lastcheckok{0};
    int votes{0};
    int clickcount{0};
    double geo_lat{0.0};
    double geo_long{0.0};
    bool has_geo{false};
};

struct RadioSearchOpts {
    std::string order{"clickcount"}; // clickcount | votes | name | bitrate
    bool reverse{true};
    bool hidebroken{true};
    int limit{40};
    int offset{0};
};

struct RadioCountry {
    std::string name;
    std::string iso2; // iso_3166_1
    int stationcount{0};
};

// True when curl is on PATH.
bool radio_browser_available();

// Discover / cache a working HTTPS mirror for this process. Empty on failure.
std::string radio_browser_base(std::string& error);

// Blocking HTTPS JSON calls. Run off the UI thread.
std::vector<RadioStation> radio_search_name(const std::string& query, const RadioSearchOpts& opts,
                                            std::string& error);
std::vector<RadioStation> radio_search_place(const std::string& query, const RadioSearchOpts& opts,
                                             std::string& error);
std::vector<RadioStation> radio_search_tag(const std::string& query, const RadioSearchOpts& opts,
                                           std::string& error);
std::vector<RadioStation> radio_search_geo(double lat, double lon, int radius_km,
                                           const RadioSearchOpts& opts, std::string& error);
// ISO-3166-1 alpha-2 country code (e.g. "FR").
std::vector<RadioStation> radio_search_countrycode(const std::string& iso2, const RadioSearchOpts& opts,
                                                   std::string& error);
// Full country directory (name + ISO2 + station count), ordered by name.
std::vector<RadioCountry> radio_countries(std::string& error);
RadioStation radio_by_uuid(const std::string& uuid, std::string& error);

// Etiquette click + playable URL. Falls back to stored url_resolved when the call fails.
std::string radio_click_url(const std::string& uuid, const std::string& fallback_url,
                            std::string& error);

// Optional vote. Returns true when the API accepted it.
bool radio_vote(const std::string& uuid, std::string& error);

// Resolve .pls / .m3u to the first http(s) entry. .m3u8 and plain URLs pass through.
std::string radio_resolve_stream(const std::string& url, std::string& error);

} // namespace platform
