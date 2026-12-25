#pragma once

#include "gps_fix.h"
#include "kvx_screen.h"
#include "map_catalog.h"
#include "map_layer.h"
#include "map_limits.h"
#include "map_places.h"
#include "map_search.h"
#include "map_tiles.h"

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace screen {

class MapScreen final : public KvxScreen {
public:
    MapScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~MapScreen() override;

protected:
    void build() override;
    void on_shown() override;
    bool handle_key(uint32_t key) override;
    bool handle_long_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;
    const char* typing_hint() const override;

private:
    enum class Panel {
        Map,
        Packs,
        Places,
        PlaceDetail,
        PointDetail,
        Gps,
        Settings,
        Goto,
        Layers,
        Onboarding,
        ConfirmDelete,
        SavePlace,
        Storage,
        ConfirmDownload,
        DownloadProgress,
        Search,
    };

    enum class PackJobPhase {
        Idle,
        Sizing,
        Confirm,
        Downloading,
        Deleting,
        Failed,
    };

    struct PackRow {
        tools::MapCatalogEntry entry;
        bool installed{false};
        std::string installed_path;
        int64_t installed_bytes{0};
    };

    struct SizedInfo {
        int64_t bytes{0};
        int max_zoom{platform::map_limits::kMapSourceMaxZoom};
    };

    static void timer_cb(lv_timer_t* t);
    void on_timer();
    void push_panel(Panel p);
    void pop_panel();
    void show_panel(Panel p);
    void rebuild_panel_ui();
    void draw_map();
    void pan(int dx, int dy, bool accelerate);
    static void on_canvas_touch(lv_event_t* e); // HackberryPi: drag pans, double tap zooms
    void zoom_by(int delta);
    void recenter_follow();
    void start_measure();
    void save_last_view();
    void load_settings();
    void save_settings();
    void start_gps();
    void stop_gps();
    void request_visible_tiles();
    void open_context();
    void open_layers_menu();
    void save_place_at_crosshair();
    void apply_theme_colors();
    std::string format_coords(double lat, double lon) const;
    std::string format_distance(double m) const;
    void ensure_dirs();
    void refresh_layers();
    bool select_nearest_layer_point(bool pois_only = false);
    // Update selection/tooltip under the crosshair. Optional soft snap (skipped while holding arrows).
    void magnet_select(bool include_overlays, bool allow_snap);
    void start_pack_download(const tools::MapCatalogEntry& entry);
    void begin_region_download(const tools::MapCatalogEntry& entry);
    void open_pack_menu();
    void open_search();
    void refresh_search_hits();
    void ensure_search_index();
    void start_search_index_rebuild(bool force = false);
    void go_to_search_hit(const tools::MapSearchHit& hit);
    void rebuild_pack_rows();
    void load_sized_cache();
    void save_sized_cache() const;
    void remember_sized(const std::string& id, int64_t bytes, int max_zoom);
    bool pack_is_bundled(const std::string& path) const;
    const tools::MapRegionManifest* covering_region(const tools::MapCatalogEntry& entry) const;
    const tools::MapLayerPoint* selected_layer_point() const;
    void apply_theme_to_resolver();
    void apply_paint_layers();

    // Map state
    double center_lat_{-34.6037}; // Capital Federal (Obelisco)
    double center_lon_{-58.3816};
    int zoom_{12};
    bool follow_{false};
    bool chrome_hidden_{false};
    uint32_t last_pan_ms_{0};
    int pan_accel_{1};
    uint32_t last_move_ms_{0};
    uint32_t shown_ms_{0}; // drop the menu-activation Enter that opens this screen
    bool need_redraw_{true};

    enum class Theme { Day, Night, Contrast };
    enum class Units { Metric, Imperial };
    enum class CoordFmt { Decimal, Dms };
    enum class OnlineMode { Off, Wifi, Always };
    Theme theme_{Theme::Night};
    Units units_{Units::Metric};
    CoordFmt coord_fmt_{CoordFmt::Decimal};
    OnlineMode online_{OnlineMode::Wifi};

    tools::TileResolver resolver_;
    tools::MapSearchIndex search_index_;
    std::mutex search_index_mu_;
    std::thread search_index_thr_;
    std::atomic<bool> search_index_stop_{false};
    std::atomic<bool> search_index_building_{false};
    std::atomic<bool> search_index_build_done_{false};
    std::atomic<size_t> search_index_build_count_{0};
    std::atomic<bool> search_index_ready_{false}; // disk load or rebuild finished (may be empty)
    std::vector<tools::MapSearchHit> search_hits_;
    int search_sel_{0};
    bool search_online_tried_{false};
    std::vector<tools::MapPlace> places_;
    std::vector<tools::MapPlaceName> pack_names_;
    int place_sel_{0};
    int pack_sel_{0};
    int place_sort_{0}; // 0 name 1 distance 2 date
    std::string place_filter_;
    int detail_place_{-1};

    std::vector<PackRow> pack_rows_;
    std::unordered_map<std::string, SizedInfo> sized_cache_;

    // GPS
    std::unique_ptr<platform::GpsSession> gps_;
    bool gps_started_{false};
    double last_fix_lat_{0}, last_fix_lon_{0};
    int64_t last_fix_unix_{0};
    bool have_last_fix_{false};
    bool low_battery_slow_{false};

    // Tracks / measure
    bool tracking_{false};
    std::vector<tools::MapTrackPoint> track_;
    bool measure_armed_{false};
    bool measure_have_a_{false};
    double measure_alat_{0}, measure_alon_{0};
    double measure_blat_{0}, measure_blon_{0};
    int navigate_place_{-1};

    // Layers (toggleable overlays)
    std::vector<tools::MapLayer> layers_; // wardrive points, or Discovery type layers
    int layer_sel_{0};
    int settings_sel_{0};
    int selected_layer_{-1}; // -1=none, 0=saved,1=fav,2=landmarks,3=wardrive/discovery
    int selected_point_{-1};
    bool layer_saved_{true};
    bool layer_favorites_{true};
    bool layer_landmarks_{true};
    bool layer_wardrive_{true};
    bool layer_track_{true};
    bool layer_gps_{true};
    // Basemap blueprint toggles (affect tile paint + on-map labels).
    bool layer_roads_{true};
    bool layer_parks_{true};
    bool layer_place_labels_{true};
    bool layer_road_labels_{true};
    bool layer_pois_{true};

    // Discovery → Show on Map (Discovered Networks / Devices).
    bool discovery_mode_{false};
    bool discovery_focus_wifi_{true}; // false = opened from Devices
    bool layer_names_{true};
    std::string discovery_highlight_id_;
    bool discovery_highlight_missing_{false};
    std::unordered_map<std::string, bool> discovery_layer_on_;
    const lv_font_t* icon_font_{nullptr};


    // Panel stack
    std::vector<Panel> stack_;
    Panel panel_{Panel::Map};
    std::string typing_buf_;
    bool typing_{false};
    std::string confirm_msg_;
    std::function<void()> confirm_fn_;
    size_t delete_pack_idx_{0};
    size_t delete_place_idx_{0};
    tools::MapCatalogEntry pending_download_{};
    int save_cat_{5};
    std::string save_name_;
    std::string save_notes_;
    int save_field_{0}; // 0 name 1 notes 2 cat

    // UI
    lv_obj_t* canvas_{nullptr};
    lv_draw_buf_t* draw_{nullptr};
    lv_obj_t* overlay_{nullptr};
    lv_obj_t* status_lbl_{nullptr};
    lv_obj_t* attr_lbl_{nullptr};
    lv_obj_t* coord_lbl_{nullptr};
    std::string where_from_tiles();
    std::string where_text_;           // HackberryPi: nearest neighbourhood / city under the crosshair
    double where_lat_{1000}, where_lon_{1000};
    const lv_font_t* big_label_font_{nullptr}; // country / region names (large UI)
    int stride_{0};
    int cw_{0};
    int ch_{0};
    lv_timer_t* timer_{nullptr};
    const lv_font_t* font_{nullptr};
    const lv_font_t* small_font_{nullptr};

    std::mutex fetch_mu_;
    std::vector<tools::MapTileKey> fetch_queue_;
    std::atomic<bool> fetch_stop_{false};
    std::thread fetch_thr_;
    void fetch_loop();

    std::mutex pack_job_mu_;
    std::atomic<bool> pack_job_done_{false};
    std::atomic<bool> pack_job_cancel_{false};
    std::atomic<int> pack_prog_pct_{0};
    std::atomic<PackJobPhase> pack_job_phase_{PackJobPhase::Idle};
    std::string pack_job_msg_;
    std::string pack_prog_detail_;
    bool pack_job_ok_{false};
    bool pack_job_exit_after_{false}; // leave map once cancel finishes
    std::thread pack_job_thr_;
    uint32_t delete_anim_ms_{0};  // tick when a background delete started (for the live indicator)
    void set_pack_progress(int pct, const std::string& detail);
    void show_download_progress_panel();
    void refresh_download_progress_ui();
    void request_pack_job_cancel();
    void finish_pack_job_thread();
    // Delete a region's tiles on a worker thread (the pack compaction + any legacy file
    // cleanup can take a while) while a "Deleting…" progress panel keeps the UI responsive.
    void begin_region_delete(const std::string& id);
};

} // namespace screen
