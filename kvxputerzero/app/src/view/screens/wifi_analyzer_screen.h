#pragma once

#include "ui_profile.h"
#include "kvx_screen.h"
#include "net_instrument.h"
#include "tab_strip.h"
#include "wifi_monitor.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace screen {

class WifiAnalyzerScreen final : public KvxScreen {
public:
    WifiAnalyzerScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~WifiAnalyzerScreen() override;

protected:
    void build() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;
    const char* typing_hint() const override;

private:
    enum class Mode { Bars, ApList, Detail };
    static constexpr int kStripCount = 10;
    static constexpr int kStripCh = 0;
    static constexpr int kStripAp = 1;
    static constexpr int kStripProbe0 = 2;  // STAT .. LOG map onto NetInstrument::Tab

    void start_worker();
    void stop_worker();
    void on_timer();
    void draw_bars();
    // Large profile: 2.4 GHz chart + strongest networks in the top half, 5 GHz below.
    void draw_dual_bands();
    void draw_band(lv_layer_t* layer, const platform::WifiAnalyzerState& st, uint8_t band, int y0, int h);
    void update_footer();
    void refresh_list_ui();
    void open_ap_list(uint8_t filter_ch);
    void open_detail(int ap_idx);
    void leave_mode();
    void sync_focus_lock();
    void export_csv();
    void open_analyzer_menu();
    void select_monitor_iface(const std::string& ifname);

    void move_strip(int delta);
    void set_strip(int index);
    void sync_strip();
    void show_ch_ui();
    void show_ap_ui();
    void show_probe_ui();
    bool on_probe_tab() const { return strip_idx_ >= kStripProbe0; }
    NetInstrument::Tab probe_tab() const {
        return static_cast<NetInstrument::Tab>(strip_idx_ - kStripProbe0);
    }

    void build_scan_modal();
    void show_scan_modal(const char* text = "Scanning…");
    void hide_scan_modal();
    void set_scan_busy(bool busy);
    void open_network_actions_menu();
    void scroll_ap_detail(int dy);

    static void timer_cb(lv_timer_t* t);
    // Large UI: drag / mouse wheel scrolls the per-band network lists drawn on the canvas.
    static void on_canvas_pointer(lv_event_t* e);
    void scroll_band_list(int canvas_y, int rows);
    int ap_off_[2]{};      // first row shown, [0] 2.4 GHz, [1] 5 GHz
    int ap_rows_[2]{};     // rows that fit
    int ap_count_[2]{};    // networks in the band
    int band_y_[2][2]{};   // list area top / bottom (canvas y) per band
    int drag_acc_{0};
    int list_x_{0};
    static void scan_anim_cb(lv_timer_t* t);

    Mode mode_{Mode::Bars};
    int strip_idx_{kStripCh};
    platform::WifiAnalyzerState state_{};
    std::string status_msg_;
    std::string error_msg_;
    bool session_ok_{false};

    uint8_t list_filter_{0};
    int list_sel_{0};
    int detail_ap_{-1};
    std::vector<std::string> list_rows_;

    lv_obj_t* footer_lbl_{nullptr};
    lv_obj_t* status_lbl_{nullptr};
    lv_obj_t* canvas_{nullptr};
    lv_obj_t* list_cont_{nullptr};
    lv_obj_t* chip_{nullptr};
    lv_obj_t* probe_body_{nullptr};
    lv_obj_t* detail_scroll_{nullptr};
    lv_obj_t* scan_modal_{nullptr};
    lv_obj_t* scan_modal_lbl_{nullptr};
    lv_obj_t* scan_modal_icon_{nullptr};
    lv_draw_buf_t* draw_{nullptr};
    int stride_{0};
    int plot_w_{ui::kUi.screen_width};
    int plot_h_{100};
    std::vector<platform::WifiPhyChannel> phy_channels_; // adapter + regdomain channels (large chart)
    const lv_font_t* chart_font_{nullptr};
    const lv_font_t* chart_font_small_{nullptr};
    int ap_h_scroll_{0};
    int ap_h_scroll_max_{0};
    bool scan_modal_visible_{false};
    int scan_anim_tick_{0};
    bool initial_scan_pending_{true};

    std::unique_ptr<view::widgets::TabStrip> strip_;
    std::unique_ptr<NetInstrument> inst_;

    lv_timer_t* timer_{nullptr};
    lv_timer_t* scan_anim_timer_{nullptr};
    std::atomic<bool> cancel_{false};
    std::atomic<bool> data_ready_{false};
    std::atomic<bool> running_{false};
    std::thread worker_;
    std::mutex data_mu_;

    std::atomic<uint16_t> want_freq_{2412};
    std::atomic<uint16_t> want_dwell_{350};
    std::atomic<uint16_t> want_lock_freq_{0}; // 0 = hop
    std::atomic<bool> monitor_{false};      // worker runs on a monitor-mode adapter
    uint16_t user_lock_freq_{0};            // lock set with K, restored when a focus lock ends
};

} // namespace screen
