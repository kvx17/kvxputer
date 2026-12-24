#pragma once

#include "asset_manager.h"
#include "base_viewmodel.h"
#include "kvx_style.h"
#include "lvgl.h"

#include <functional>
#include <string>

namespace view::widgets {

// Compact control panel for short Tab on the channel home. Fits in the 134px body.
class HomeControlPanel {
public:
    using Action = std::function<void()>;

    HomeControlPanel(lv_obj_t* parent, app::AssetManager& assets, viewmodel::BaseViewModel& vm);
    ~HomeControlPanel();

    void open(const view::KvxTokens& tokens);
    void close();
    bool is_open() const { return open_; }
    bool handle_key(uint32_t key);

    void set_on_settings(Action fn) { on_settings_ = std::move(fn); }
    void set_on_customize(Action fn) { on_customize_ = std::move(fn); }
    void set_customize_label(const std::string& label);
    void refresh_radios();

private:
    enum class Focus : int {
        Wifi = 0,
        Ble,
        WifiSettings,
        BleSettings,
        Brightness,
        Volume,
        Settings,
        Customize,
        Count,
    };

    void rebuild();
    void paint_focus();
    void update_bars();
    void activate();
    void nudge_slider(int delta);
    void set_brightness(int pct);
    void set_volume(int pct);
    void toggle_mute();
    void open_channel(const char* channel_id);
    bool focus_pair_swap(int dir);
    Focus focus_vertical(Focus cur, int dir) const;

    void add_pointer(lv_obj_t* row);
    Focus focus_of(const lv_obj_t* row) const;
    static void on_row_pointer(lv_event_t* e);
    lv_obj_t* make_focus_row(int y, int h);
    lv_obj_t* make_half_row(int x, int y, int w, int h);
    void build_slider_row(lv_obj_t* row, lv_obj_t*& fill, lv_obj_t*& val, const char* icon,
                          lv_color_t accent, const lv_font_t* font, const lv_font_t* icon_font);

    lv_obj_t* parent_ = nullptr;
    app::AssetManager& assets_;
    viewmodel::BaseViewModel& vm_;
    view::KvxTokens tokens_{};

    lv_obj_t* backdrop_ = nullptr;
    lv_obj_t* panel_ = nullptr;

    lv_obj_t* wifi_row_ = nullptr;
    lv_obj_t* ble_row_ = nullptr;
    lv_obj_t* wifi_settings_row_ = nullptr;
    lv_obj_t* ble_settings_row_ = nullptr;
    lv_obj_t* wifi_icon_ = nullptr;
    lv_obj_t* ble_icon_ = nullptr;
    lv_obj_t* wifi_text_ = nullptr;
    lv_obj_t* ble_text_ = nullptr;

    lv_obj_t* bright_row_ = nullptr;
    lv_obj_t* vol_row_ = nullptr;
    lv_obj_t* bright_val_ = nullptr;
    lv_obj_t* vol_val_ = nullptr;
    lv_obj_t* bright_fill_ = nullptr;
    lv_obj_t* vol_fill_ = nullptr;
    int bar_track_w_ = 160;

    lv_obj_t* settings_row_ = nullptr;
    lv_obj_t* customize_row_ = nullptr;
    lv_obj_t* customize_lbl_ = nullptr;

    Focus focus_ = Focus::Wifi;
    bool open_ = false;
    int brightness_ = 70;
    int volume_ = 70;
    bool muted_ = false;
    bool drag_slider_ = false;
    std::string customize_label_ = "Customize Main Menu";

    Action on_settings_;
    Action on_customize_;
};

} // namespace view::widgets
