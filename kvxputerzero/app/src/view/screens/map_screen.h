#pragma once

#include "gps_fix.h"
#include "kvx_screen.h"
#include "map_layer.h"
#include "map_places.h"
#include "map_tiles.h"

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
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
        Measure,
        Layers,
        Onboarding,
        ConfirmDelete,
        SavePlace,
        Storage,
    };

    static void timer_cb(lv_timer_t* t);
    void on_timer();
    void push_panel(Panel p);
    void pop_panel();
    void show_panel(Panel p);
    void rebuild_panel_ui();
    void draw_map();
    void pan(int dx, int dy, bool accelerate);
    void zoom_by(int delta);
    void recenter_follow();
    void save_last_view();
    void load_settings();
    void save_settings();
    void start_gps();
    void stop_gps();
    void request_visible_tiles();
    void open_context();
    void save_place_at_crosshair();
    void confirm_delete_pack(size_t idx);
    void confirm_delete_place(size_t idx);
    void apply_theme_colors();
    std::string format_coords(double lat, double lon) const;
    std::string format_distance(double m) const;
    void ensure_dirs();
    void refresh_layers();
    bool select_nearest_layer_point();
    void start_pack_download(const std::string& url);
    void freeze_view_as_pack();
    const tools::MapLayerPoint* selected_layer_point() const;

    // Map state
    double center_lat_{-34.6037}; // Buenos Aires (Obelisco) — matches bundled pack
    double center_lon_{-58.3816};
    int zoom_{12};
    bool follow_{false};
    bool chrome_hidden_{false};
    uint32_t last_pan_ms_{0};
    int pan_accel_{1};
    uint32_t last_move_ms_{0};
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
    std::vector<tools::MapPlace> places_;
    std::vector<tools::MapPlaceName> pack_names_;
    int place_sel_{0};
    int pack_sel_{0};
    int place_sort_{0}; // 0 name 1 distance 2 date
    std::string place_filter_;
    int detail_place_{-1};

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

    // Layers
    std::vector<tools::MapLayer> layers_;
    int layer_sel_{0};
    int selected_layer_{-1};
    int selected_point_{-1};
    bool wardrive_visible_{true};

    // Panel stack
    std::vector<Panel> stack_;
    Panel panel_{Panel::Map};
    std::string typing_buf_;
    bool typing_{false};
    std::string confirm_msg_;
    std::function<void()> confirm_fn_;
    size_t delete_pack_idx_{0};
    size_t delete_place_idx_{0};
    int save_cat_{5};
    std::string save_name_;
    std::string save_notes_;
    int save_field_{0}; // 0 name 1 notes 2 cat

    // UI
    lv_obj_t* canvas_{nullptr};
    lv_draw_buf_t* draw_{nullptr};
    lv_obj_t* overlay_{nullptr}; // list / text panel root
    lv_obj_t* status_lbl_{nullptr};
    lv_obj_t* attr_lbl_{nullptr};
    lv_obj_t* coord_lbl_{nullptr};
    lv_obj_t* scale_lbl_{nullptr};
    int stride_{0};
    int cw_{0};
    int ch_{0};
    lv_timer_t* timer_{nullptr};
    const lv_font_t* font_{nullptr};
    const lv_font_t* small_font_{nullptr};

    // Online fetch worker
    std::mutex fetch_mu_;
    std::vector<tools::MapTileKey> fetch_queue_;
    std::atomic<bool> fetch_stop_{false};
    std::thread fetch_thr_;
    void fetch_loop();

    // Pack download / freeze job
    std::mutex pack_job_mu_;
    std::atomic<bool> pack_job_done_{false};
    std::string pack_job_msg_;
    bool pack_job_ok_{false};
    std::thread pack_job_thr_;
};

} // namespace screen
