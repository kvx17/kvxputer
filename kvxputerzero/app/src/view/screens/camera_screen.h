#pragma once

#include "ui_profile.h"
#include "camera_remote.h"
#include "camera_session.h"
#include "kvx_screen.h"

#include <array>
#include <string>

namespace screen {

class CameraScreen final : public KvxScreen {
public:
    CameraScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~CameraScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class GuideMode { Off, Grid, Diamond, Lines, All };

    void on_timer();
    void draw_preview();
    void update_hud();
    void rebuild_guides();
    void update_fit(int frame_w, int frame_h);
    void cycle_guide();
    template <class... A> void say(const char* text, A... args); // set the status line
    void adjust_brightness(float delta);
    void take_photo();
    void capture_now();
    void on_countdown();
    void cycle_self_timer();
    void toggle_record();
    void stop_session();
    void build_help();
    void set_help(bool open);
    void toggle_remote();
    void pump_remote(uint32_t now);  // drain commands, publish state + preview
    // Photo-Booth-style 3x3 filter grid picker (one-shot frozen thumbnails, paged).
    void build_picker();
    void open_picker();
    void close_picker(bool apply);
    void render_picker();
    void picker_move(int dx, int dy);
    void build_timer_modal();
    void show_timer_modal(const char* text, bool autohide);
    void hide_timer_modal();
    void play_tone(float freq_hz, int ms);
    void shutter_flash();
    void cycle_mask();                // multi-exposure coverage mask (M key)
    void adjust_circle(int delta);    // resize the circle mask

    static void timer_cb(lv_timer_t* t);
    static void countdown_cb(lv_timer_t* t);
    static void modal_hide_cb(lv_timer_t* t);
    static void flash_hide_cb(lv_timer_t* t);

    platform::CameraSession session_;
    lv_obj_t* canvas_{nullptr};
    lv_draw_buf_t* draw_{nullptr};
    int stride_{0};
    int plot_w_{ui::kUi.screen_width};
    int plot_h_{ui::kUi.screen_height - ui::kUi.title_bar_height - ui::kUi.action_bar_height};
    int fit_x_{0};
    int fit_y_{0};
    int fit_w_{ui::kUi.screen_width};
    int fit_h_{ui::kUi.screen_height - ui::kUi.title_bar_height - ui::kUi.action_bar_height};
    int preview_w_{0};
    int preview_h_{0};
    int fit_view_h_{0};
    int fitted_plot_h_{0};

    lv_obj_t* hud_{nullptr};
    lv_obj_t* status_lbl_{nullptr};
    lv_obj_t* filter_lbl_{nullptr};
    lv_obj_t* rec_lbl_{nullptr};
    lv_obj_t* guide_layer_{nullptr};
    lv_obj_t* me_chip_{nullptr};       // persistent "ME xN" badge while multi-exposure is on

    lv_timer_t* timer_{nullptr};
    lv_timer_t* countdown_timer_{nullptr};
    lv_timer_t* modal_hide_timer_{nullptr};
    int self_timer_sec_{0};
    int countdown_{0};
    bool sounds_{true};
    lv_obj_t* flash_{nullptr};
    lv_timer_t* flash_timer_{nullptr};
    lv_obj_t* timer_modal_{nullptr};
    lv_obj_t* timer_modal_icon_{nullptr};
    lv_obj_t* timer_modal_lbl_{nullptr};
    GuideMode guide_{GuideMode::Off};
    std::string last_msg_, shown_msg_; // English and translated
    bool chrome_on_{true};
    bool help_open_{false};
    lv_obj_t* help_{nullptr};
    lv_obj_t* help_list_{nullptr};

    // Filter grid picker
    static constexpr int kPickerCells = 9;
    struct PickerCell {
        lv_obj_t* box{nullptr};
        lv_obj_t* canvas{nullptr};
        lv_draw_buf_t* draw{nullptr};
        lv_obj_t* label{nullptr};
    };
    bool picker_open_{false};
    int picker_page_{0};
    int picker_sel_{0};
    int thumb_w_{0};
    int thumb_h_{0};
    lv_obj_t* picker_{nullptr};
    std::array<PickerCell, kPickerCells> picker_cells_{};
    std::vector<uint16_t> thumb_;  // frozen base thumbnail, thumb_w_ x thumb_h_

    // WiFi web remote
    platform::CameraRemote remote_;
    bool remote_on_{false};
    bool remote_announced_{false};
    int me_shots_{0};
    int me_fade_{40};  // mask border softness (from config), for the live preview
    uint32_t last_remote_pub_{0};
};

} // namespace screen
