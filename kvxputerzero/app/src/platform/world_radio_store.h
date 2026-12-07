#pragma once

#include "radio_browser.h"

#include <string>
#include <vector>

namespace platform {

struct WorldRadioSettings {
    std::string order{"clickcount"}; // clickcount | votes | name | bitrate
    bool reverse{true};
    bool hidebroken{true};
    int limit{40};           // 20 / 40 / 80
    int globe_radius_km{100}; // 25..1000
    bool resume_last{true};
    int sleep_minutes{0}; // 0 / 15 / 30 / 60 / 120
};

struct WorldRadioStore {
    std::vector<RadioStation> favorites;
    std::vector<RadioStation> recents;
    WorldRadioSettings settings;
    std::string last_uuid;
};

WorldRadioStore world_radio_load();
void world_radio_save(const WorldRadioStore& store);

bool world_radio_is_favorite(const WorldRadioStore& store, const std::string& uuid);
void world_radio_toggle_favorite(WorldRadioStore& store, const RadioStation& station);
void world_radio_add_recent(WorldRadioStore& store, const RadioStation& station);

RadioSearchOpts world_radio_search_opts(const WorldRadioSettings& s, int offset = 0);

} // namespace platform
