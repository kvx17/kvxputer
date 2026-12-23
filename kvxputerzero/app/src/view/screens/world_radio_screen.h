#pragma once

#include "kvx_screen.h"
#include "radio_browser.h"

#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace screen {

enum class WorldRadioMode {
    Home,
    Results,
    Countries,
    Globe,
    Favorites,
    Settings,
};

// World Radios tool screens. Mini-player lives on lv_layer_top via the session helpers.
class WorldRadioScreen final : public KvxScreen {
public:
    WorldRadioScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, WorldRadioMode mode);
    ~WorldRadioScreen() override;

    void on_shown() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;
    const char* typing_hint() const override;

private:
    static void poll_cb(lv_timer_t* t);
    void on_poll();

    void build_home();
    void build_results();
    void build_countries();
    void rebuild_countries_list();
    void refresh_countries_filter();
    void filter_countries_index();
    void paint_countries_window();
    int countries_nav_count() const;
    void build_globe();
    void build_favorites();
    void build_settings();
    void refresh_list_selection();
    void activate_row();
    void open_row_menu();
    void play_result(int index);
    void leave_tool();
    void toggle_mini_player();
    void start_search_worker(std::function<std::vector<platform::RadioStation>(std::string&)> fn,
                             const std::string& title);
    void start_countries_worker();
    void apply_pending_results();
    void apply_pending_countries();
    void draw_globe();
    void rotate_globe(int dlat, int dlon);
    void bump_radius(int dir);
    void bump_zoom(int dir);
    void snap_to_capital(const std::string& ignore_name = {});
    void run_geo_search();
    bool handle_media_key(uint32_t key);
    bool handle_country_filter_key(uint32_t key);
    void go_back();
    void cycle_setting(int which);
    void tick_loading_anim();
    std::string station_detail(const platform::RadioStation& s) const;

    WorldRadioMode mode_;
    lv_obj_t* list_{nullptr};
    lv_obj_t* status_label_{nullptr};
    lv_obj_t* filter_input_{nullptr};
    lv_obj_t* canvas_{nullptr};
    lv_draw_buf_t* draw_buf_{nullptr};
    lv_obj_t* globe_info_{nullptr};
    lv_obj_t* loading_label_{nullptr};
    std::vector<lv_obj_t*> rows_;
    std::vector<int> country_index_; // filtered matches → sess.countries index
    int country_window_{0};          // first painted match index
    bool countries_virtual_{false};  // fixed row pool for Countries mode
    int selected_{0};
    int settings_which_{0};
    int loading_tick_{0};

    const lv_font_t* font_{nullptr};
    const lv_font_t* icon_font_{nullptr};

    std::thread worker_;
    std::mutex mu_;
    std::atomic<bool> cancel_{false};
    bool pending_ready_{false};
    std::vector<platform::RadioStation> pending_;
    std::string pending_err_;
    std::string pending_title_;
    bool pending_countries_ready_{false};
    std::vector<platform::RadioCountry> pending_countries_;
    std::string pending_countries_err_;
    lv_timer_t* poll_{nullptr};
    bool text_entry_{false};
};

// Process-wide mini player on lv_layer_top.
void world_radio_mini_ensure(app::AssetManager& assets, viewmodel::BaseViewModel& vm);
void world_radio_mini_show();
void world_radio_mini_hide();
bool world_radio_mini_visible();
bool world_radio_mini_handle_key(uint32_t key);
void world_radio_mini_refresh();
void world_radio_mini_shutdown();

} // namespace screen
