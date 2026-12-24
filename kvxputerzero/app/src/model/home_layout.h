#pragma once

#include "../view/ui_profile.h"

#include "channel_registry.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace model {

enum class HomeDensity {
    Auto = 0,
    Both,
    Icon,
    Label,
};

enum class HomeBoot {
    Last = 0,
    Favorites,
};

// Pixel metrics follow the UI profile (ui::px); kIconPx / kLabelPx are font sizes,
// which AssetManager scales itself. The large (square, touch) profile defaults to a
// 4x4 grid of big tiles.
struct HomeGridMetrics {
    static constexpr int kMarginX = ui::px(6);
    static constexpr int kMarginTop = ui::px(4);
    static constexpr int kGap = ui::px(4);
    static constexpr int kFooterH = ui::px(14);
    static constexpr int kMinCols = 1;
    static constexpr int kMaxCols = 8;
    static constexpr int kMinRows = 1;
    static constexpr int kMaxRows = 6;
    static constexpr int kDefaultCols = ui::kLarge ? 4 : 3;
    static constexpr int kDefaultRows = ui::kLarge ? 4 : 2;
    static constexpr int kIconPx = ui::kLarge ? 36 : 28;
    static constexpr int kLabelPx = 11;

    int cols = kDefaultCols;
    int rows = kDefaultRows;

    int slots() const { return cols * rows; }

    static void cell_size(int box_w, int box_h, int cols, int rows, int& cell_w, int& cell_h) {
        if (cols < 1) cols = 1;
        if (rows < 1) rows = 1;
        cell_w = (box_w - 2 * kMarginX - kGap * (cols - 1)) / cols;
        cell_h = (box_h - kMarginTop - kGap * (rows - 1) - ui::px(2)) / rows;
        if (cell_w < 1) cell_w = 1;
        if (cell_h < 1) cell_h = 1;
    }
};

// In-memory home layout. Source of truth on disk: ~/kvxputer/Favorites/layout.json
struct HomeLayout {
    int version = 1;
    int cols = HomeGridMetrics::kDefaultCols;
    int rows = HomeGridMetrics::kDefaultRows;
    HomeDensity density = HomeDensity::Auto;
    HomeBoot boot = HomeBoot::Last;
    int last_page = 0; // channel page index (0 = first channel page); favorites is separate
    std::vector<std::string> order;     // channel ids
    std::unordered_set<std::string> hidden;
    std::unordered_map<std::string, std::string> labels; // channel id -> short label
    std::vector<std::string> favorites; // launch-target ids

    bool file_present = false; // true when a valid file was loaded (favorites page shown)
    std::int64_t mtime_ns = 0;

    int slots() const { return cols * rows; }

    static HomeLayout catalog_default();
    static std::string layout_path();
    static std::string layout_path_display(); // ~/kvxputer/... when under $HOME

    // Load from disk. Missing/invalid → catalog_default() with file_present=false; does not overwrite.
    static HomeLayout load();
    bool save() const;

    // Normalize after parse or mutation: clamp, drop unknown ids, append missing channels,
    // trim favorites to slots and drop unresolved launch ids.
    void normalize();

    std::vector<std::string> visible_channel_ids() const;
    int channel_page_count() const;
    // Total pages including optional Favorites page at index 0 when file_present.
    int total_page_count() const;
    bool has_favorites_page() const { return file_present; }
    // Map absolute page index → channel page index, or -1 for favorites page.
    int channel_page_for(int abs_page) const;
    int absolute_page_for_channel_page(int channel_page) const;
    int boot_absolute_page() const;

    bool is_hidden(const std::string& channel_id) const;
    void set_hidden(const std::string& channel_id, bool hide);
    std::string short_label(const std::string& channel_id, const char* catalog_label) const;

    bool is_favorite(const std::string& launch_id) const;
    bool favorites_full() const;
    bool add_favorite(const std::string& launch_id);
    bool remove_favorite(const std::string& launch_id);

    // Catalog channel index for an id, or -1.
    static int catalog_index(const std::string& channel_id);
    static std::string channel_launch_id(const std::string& channel_id);
};

const char* density_name(HomeDensity d);
HomeDensity density_from_name(const std::string& s);
const char* boot_name(HomeBoot b);
HomeBoot boot_from_name(const std::string& s);

} // namespace model
