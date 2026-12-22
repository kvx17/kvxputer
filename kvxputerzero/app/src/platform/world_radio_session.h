#pragma once

#include "radio_browser.h"
#include "world_radio_store.h"

#include <mutex>
#include <string>
#include <vector>

namespace platform {

// Process-wide World Radios UI state. Survives KvxScreen rebuilds.
struct WorldRadioSession {
    WorldRadioStore store;
    std::vector<RadioStation> results;
    std::string results_title;
    std::string results_query;
    std::string results_mode; // name | place | tag | geo | country
    int results_offset{0};
    bool results_has_more{false};
    bool pending_append{false};
    bool need_search{false};
    bool results_loading{false};
    std::vector<RadioCountry> countries;
    // Lowercase "name\niso2" keys built once when countries load — filter is O(n) substring only.
    std::vector<std::string> country_search_keys;
    bool need_countries{false};
    bool countries_loading{false};
    std::string countries_error;
    std::string country_filter;
    bool fav_show_recent{false};
    double globe_lat{-34.60}; // Buenos Aires
    double globe_lon{-58.38};
    int globe_radius_km{100};
    // 1 = whole Earth in view; higher = tighter FOV on the crosshair.
    int globe_zoom{1};
    std::string globe_snap_name; // capital under crosshair, if any
    bool loaded{false};
    bool resume_applied{false};
};

WorldRadioSession& world_radio_session();
void world_radio_session_ensure();
void world_radio_session_save();

// Stop playback and hide the mini player. Safe from non-UI code.
using WorldRadioUiHook = void (*)();
void world_radio_set_mini_hide_hook(WorldRadioUiHook fn);
void world_radio_leave();

} // namespace platform
