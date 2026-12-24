#include "home_control_panel.h"

#include "i18n.h"
#include "audio.h"
#include "backlight.h"
#include "ble_scan.h"
#include "home_layout.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"
#include "wifi_scan.h"

#include <algorithm>
#include <cstdio>

namespace view::widgets {
namespace {

// Large (CM5): full-width panel with finger-sized rows; compact keeps the 134px-body fit.
constexpr int kPanelW = ui::kLarge ? 680 : ui::px(292);
constexpr int kRowH = ui::kLarge ? 60 : ui::px(17);
constexpr int kTop = ui::kLarge ? 8 : ui::px(2);
constexpr int kGap = ui::kLarge ? 6 : ui::px(1);
constexpr int kPanelH = ui::kLarge ? kTop + 5 * (kRowH + kGap) + 40 : ui::px(128);
constexpr int kBarTrackH = ui::px(6);
constexpr int kPctReserve = ui::px(36); // room for "100%" / "Mute"
constexpr int kPlusW = ui::px(16);
constexpr int kBarLeft = ui::px(40); // icon + minus

void style_row(lv_obj_t* obj, const view::KvxTokens& tok, bool focused) {
    if (!obj) return;
    lv_obj_set_style_radius(obj, ui::px(4), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(obj, focused ? tok.surface_sel : tok.surface, 0);
    lv_obj_set_style_border_width(obj, focused ? ui::px(2) : 0, 0);
    lv_obj_set_style_border_color(obj, tok.accent, 0);
}

lv_color_t rgb(uint32_t c) {
    return lv_color_make(static_cast<uint8_t>((c >> 16) & 0xff),
                         static_cast<uint8_t>((c >> 8) & 0xff),
                         static_cast<uint8_t>(c & 0xff));
}

} // namespace

HomeControlPanel::HomeControlPanel(lv_obj_t* parent, app::AssetManager& assets,
                                   viewmodel::BaseViewModel& vm)
    : parent_(parent), assets_(assets), vm_(vm) {}

HomeControlPanel::~HomeControlPanel() {
    if (backdrop_) {
        lv_obj_delete(backdrop_);
        backdrop_ = nullptr;
    }
}

void HomeControlPanel::set_customize_label(const std::string& label) {
    customize_label_ = label;
    if (customize_lbl_) lv_label_set_text(customize_lbl_, customize_label_.c_str());
}

lv_obj_t* HomeControlPanel::make_focus_row(int y, int h) {
    auto* row = lv_obj_create(panel_);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, kPanelW - ui::px(8), h);
    lv_obj_set_pos(row, ui::px(4), y);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    add_pointer(row);
    return row;
}

lv_obj_t* HomeControlPanel::make_half_row(int x, int y, int w, int h) {
    auto* row = lv_obj_create(panel_);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, w, h);
    lv_obj_set_pos(row, x, y);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    add_pointer(row);
    return row;
}

void HomeControlPanel::build_slider_row(lv_obj_t* row, lv_obj_t*& fill, lv_obj_t*& val,
                                        const char* icon, lv_color_t accent, const lv_font_t* font,
                                        const lv_font_t* icon_font) {
    const int row_w = kPanelW - ui::px(8);
    bar_track_w_ = std::max(40, row_w - kBarLeft - kPlusW - 4 - kPctReserve - 4);

    auto* lead = lv_label_create(row);
    auto* minus = lv_label_create(row);
    auto* track = lv_obj_create(row);
    auto* plus = lv_label_create(row);
    val = lv_label_create(row);
    if (icon_font) {
        lv_obj_set_style_text_font(lead, icon_font, 0);
        lv_obj_set_style_text_font(minus, icon_font, 0);
        lv_obj_set_style_text_font(plus, icon_font, 0);
    }
    lv_obj_set_style_text_font(val, font, 0);
    lv_label_set_text(lead, icon);
    lv_obj_set_style_text_color(lead, accent, 0);
    lv_label_set_text(minus, view::ICON_MINUS);
    lv_label_set_text(plus, view::ICON_PLUS);
    lv_obj_set_style_text_color(minus, accent, 0);
    lv_obj_set_style_text_color(plus, accent, 0);
    lv_obj_set_style_text_color(val, tokens_.ink, 0);

    lv_obj_align(lead, LV_ALIGN_LEFT_MID, ui::px(4), 0);
    lv_obj_align(minus, LV_ALIGN_LEFT_MID, ui::px(24), 0);
    lv_obj_remove_style_all(track);
    lv_obj_set_size(track, bar_track_w_, kBarTrackH);
    lv_obj_set_style_radius(track, ui::px(3), 0);
    lv_obj_set_style_bg_color(track, tokens_.rule, 0);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
    lv_obj_align(track, LV_ALIGN_LEFT_MID, kBarLeft, 0);

    fill = lv_obj_create(track);
    lv_obj_remove_style_all(fill);
    lv_obj_set_height(fill, kBarTrackH);
    lv_obj_set_style_radius(fill, ui::px(3), 0);
    lv_obj_set_style_bg_color(fill, accent, 0);
    lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
    lv_obj_align(fill, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_align(plus, LV_ALIGN_LEFT_MID, kBarLeft + bar_track_w_ + ui::px(4), 0);
    view::align(val, LV_ALIGN_RIGHT_MID, -ui::px(4), 0);
}

void HomeControlPanel::open(const view::KvxTokens& tokens) {
    tokens_ = tokens;
    focus_ = Focus::Wifi;
    open_ = true;

    int32_t bright = 70;
    if (platform::read_brightness_percent(bright)) brightness_ = static_cast<int>(bright);
    volume_ = std::clamp(vm_.model().sound_volume(), 0, 100);
    muted_ = !vm_.model().sound_enabled();

    if (!backdrop_) {
        backdrop_ = lv_obj_create(parent_);
        lv_obj_remove_style_all(backdrop_);
        lv_obj_set_size(backdrop_, view::kScreenWidth, view::kContentHeight);
        lv_obj_set_pos(backdrop_, 0, 0);
        lv_obj_set_style_bg_color(backdrop_, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(backdrop_, LV_OPA_60, 0);
        lv_obj_clear_flag(backdrop_, LV_OBJ_FLAG_SCROLLABLE);
        if (ui::kLarge) {
            // Tap outside the panel closes it.
            lv_obj_add_event_cb(
                backdrop_,
                [](lv_event_t* e) {
                    auto* self = static_cast<HomeControlPanel*>(lv_event_get_user_data(e));
                    if (lv_event_get_target(e) == self->backdrop_) self->close();
                },
                LV_EVENT_CLICKED, this);
        }

        panel_ = lv_obj_create(backdrop_);
        lv_obj_remove_style_all(panel_);
        lv_obj_set_size(panel_, kPanelW, kPanelH);
        lv_obj_center(panel_);
        lv_obj_set_style_radius(panel_, ui::px(8), 0);
        lv_obj_set_style_border_width(panel_, ui::px(1), 0);
        lv_obj_set_style_pad_all(panel_, 0, 0);
        lv_obj_clear_flag(panel_, LV_OBJ_FLAG_SCROLLABLE);
    }

    lv_obj_clear_flag(backdrop_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(backdrop_);
    rebuild();
}

void HomeControlPanel::close() {
    open_ = false;
    if (backdrop_) lv_obj_add_flag(backdrop_, LV_OBJ_FLAG_HIDDEN);
}

void HomeControlPanel::rebuild() {
    if (!panel_) return;
    lv_obj_clean(panel_);
    wifi_row_ = ble_row_ = wifi_settings_row_ = ble_settings_row_ = nullptr;
    wifi_icon_ = ble_icon_ = wifi_text_ = ble_text_ = nullptr;
    bright_row_ = vol_row_ = bright_val_ = vol_val_ = bright_fill_ = vol_fill_ = nullptr;
    settings_row_ = customize_row_ = customize_lbl_ = nullptr;

    lv_obj_set_style_bg_color(panel_, tokens_.surface, 0);
    lv_obj_set_style_bg_opa(panel_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel_, tokens_.accent, 0);

    auto* f10 = assets_.load_standard_font(ui::kLarge ? 11 : 10);
    auto* icon_font = assets_.load_font("Phosphor-Fill.ttf", ui::kLarge ? 13 : 14);
    const lv_font_t* font = f10 ? f10 : KVX_FONT(12);

    const bool wifi_on = platform::wifi_radio_is_on();
    const bool ble_on = platform::ble_power_is_on();
    const lv_color_t green = rgb(0x18a058);
    const lv_color_t blue = rgb(0x2080f0);
    const lv_color_t red = rgb(0xd03050);
    const lv_color_t amber = rgb(0xf0a020);
    const lv_color_t grey = rgb(0x9aa0a6);

    const int half = (kPanelW - 3 * ui::px(4)) / 2;

    // Row 0: Wi-Fi | BLE power toggles
    wifi_row_ = make_half_row(ui::px(4), kTop, half, kRowH);
    wifi_icon_ = lv_label_create(wifi_row_);
    wifi_text_ = lv_label_create(wifi_row_);
    if (icon_font) lv_obj_set_style_text_font(wifi_icon_, icon_font, 0);
    lv_obj_set_style_text_font(wifi_text_, font, 0);
    lv_label_set_text(wifi_icon_, wifi_on ? view::ICON_WIFI_HIGH : view::ICON_WIFI_OFF);
    lv_obj_set_style_text_color(wifi_icon_, wifi_on ? green : red, 0);
    lv_label_set_text(wifi_text_, wifi_on ? tr("Wi-Fi ON") : tr("Wi-Fi OFF"));
    lv_obj_set_style_text_color(wifi_text_, tokens_.ink, 0);
    lv_obj_align(wifi_icon_, LV_ALIGN_LEFT_MID, ui::px(4), 0);
    lv_obj_align(wifi_text_, LV_ALIGN_LEFT_MID, ui::px(22), 0);

    ble_row_ = make_half_row(ui::px(4) + half + ui::px(4), kTop, half, kRowH);
    ble_icon_ = lv_label_create(ble_row_);
    ble_text_ = lv_label_create(ble_row_);
    if (icon_font) lv_obj_set_style_text_font(ble_icon_, icon_font, 0);
    lv_obj_set_style_text_font(ble_text_, font, 0);
    lv_label_set_text(ble_icon_, ble_on ? view::ICON_CH_BLE : view::ICON_BLE_OFF);
    lv_obj_set_style_text_color(ble_icon_, ble_on ? blue : red, 0);
    lv_label_set_text(ble_text_, ble_on ? tr("BT ON") : tr("BT OFF"));
    lv_obj_set_style_text_color(ble_text_, tokens_.ink, 0);
    lv_obj_align(ble_icon_, LV_ALIGN_LEFT_MID, ui::px(4), 0);
    lv_obj_align(ble_text_, LV_ALIGN_LEFT_MID, ui::px(22), 0);

    // Row 1: Wi-Fi Settings | BLE Settings (under the radio icons)
    wifi_settings_row_ = make_half_row(ui::px(4), kTop + kRowH + kGap, half, kRowH);
    {
        auto* gear = lv_label_create(wifi_settings_row_);
        auto* st = lv_label_create(wifi_settings_row_);
        if (icon_font) lv_obj_set_style_text_font(gear, icon_font, 0);
        lv_obj_set_style_text_font(st, font, 0);
        lv_label_set_text(gear, view::ICON_CH_CONFIG);
        lv_obj_set_style_text_color(gear, green, 0);
        lv_label_set_text(st, tr("Wi-Fi Settings"));
        lv_obj_set_style_text_color(st, tokens_.ink, 0);
        lv_obj_align(gear, LV_ALIGN_LEFT_MID, ui::px(4), 0);
        lv_obj_align(st, LV_ALIGN_LEFT_MID, ui::px(22), 0);
    }

    ble_settings_row_ = make_half_row(ui::px(4) + half + ui::px(4), kTop + kRowH + kGap, half, kRowH);
    {
        auto* gear = lv_label_create(ble_settings_row_);
        auto* st = lv_label_create(ble_settings_row_);
        if (icon_font) lv_obj_set_style_text_font(gear, icon_font, 0);
        lv_obj_set_style_text_font(st, font, 0);
        lv_label_set_text(gear, view::ICON_CH_CONFIG);
        lv_obj_set_style_text_color(gear, blue, 0);
        lv_label_set_text(st, tr("BLE Settings"));
        lv_obj_set_style_text_color(st, tokens_.ink, 0);
        lv_obj_align(gear, LV_ALIGN_LEFT_MID, ui::px(4), 0);
        lv_obj_align(st, LV_ALIGN_LEFT_MID, ui::px(22), 0);
    }

    const int slider_y0 = kTop + 2 * (kRowH + kGap);
    bright_row_ = make_focus_row(slider_y0, kRowH);
    build_slider_row(bright_row_, bright_fill_, bright_val_, view::ICON_SUN_BRIGHT, amber, font,
                     icon_font);

    vol_row_ = make_focus_row(slider_y0 + kRowH + kGap, kRowH);
    build_slider_row(vol_row_, vol_fill_, vol_val_, view::ICON_SPEAKER, grey, font, icon_font);

    const int action_y = slider_y0 + 2 * (kRowH + kGap);
    settings_row_ = make_half_row(ui::px(4), action_y, half, kRowH);
    {
        auto* gear = lv_label_create(settings_row_);
        auto* st = lv_label_create(settings_row_);
        if (icon_font) lv_obj_set_style_text_font(gear, icon_font, 0);
        lv_obj_set_style_text_font(st, font, 0);
        lv_label_set_text(gear, view::ICON_CH_CONFIG);
        lv_obj_set_style_text_color(gear, tokens_.ink, 0);
        lv_label_set_text(st, tr("Settings"));
        lv_obj_set_style_text_color(st, tokens_.ink, 0);
        lv_obj_align(gear, LV_ALIGN_LEFT_MID, ui::px(4), 0);
        lv_obj_align(st, LV_ALIGN_LEFT_MID, ui::px(22), 0);
    }

    customize_row_ = make_half_row(ui::px(4) + half + ui::px(4), action_y, half, kRowH);
    {
        auto* star = lv_label_create(customize_row_);
        customize_lbl_ = lv_label_create(customize_row_);
        if (icon_font) lv_obj_set_style_text_font(star, icon_font, 0);
        lv_obj_set_style_text_font(customize_lbl_, font, 0);
        lv_label_set_text(star, view::ICON_BADGE_STAR);
        lv_obj_set_style_text_color(star, amber, 0);
        lv_label_set_text(customize_lbl_, customize_label_.c_str());
        lv_label_set_long_mode(customize_lbl_, LV_LABEL_LONG_DOT);
        lv_obj_set_size(customize_lbl_, half - ui::px(28), lv_font_get_line_height(font));
        lv_obj_set_style_text_color(customize_lbl_, tokens_.ink, 0);
        lv_obj_align(star, LV_ALIGN_LEFT_MID, ui::px(4), 0);
        lv_obj_align(customize_lbl_, LV_ALIGN_LEFT_MID, ui::px(22), 0);
    }

    auto* hint = lv_label_create(panel_);
    lv_obj_set_style_text_font(hint, font, 0);
    lv_obj_set_style_text_color(hint, tokens_.ink_dim, 0);
    lv_label_set_text(hint, ui::kLarge ? tr("Enter toggle/open/mute  Left/Right slide  Esc close")
                                       : tr("OK toggle/open/mute  Z/C slide  Esc close"));
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -ui::px(2));

    update_bars();
    paint_focus();
}

void HomeControlPanel::update_bars() {
    if (bright_fill_) {
        const int w = std::max(1, (bar_track_w_ * std::clamp(brightness_, 0, 100)) / 100);
        lv_obj_set_width(bright_fill_, w);
    }
    if (vol_fill_) {
        const int pct = muted_ ? 0 : std::clamp(volume_, 0, 100);
        const int w = std::max(muted_ ? 0 : 1, (bar_track_w_ * pct) / 100);
        lv_obj_set_width(vol_fill_, w);
    }
    if (bright_val_) view::set_label_text(bright_val_, (std::to_string(brightness_) + "%").c_str());
    if (vol_val_) {
        if (muted_) lv_label_set_text(vol_val_, tr("Mute"));
        else view::set_label_text(vol_val_, (std::to_string(volume_) + "%").c_str());
    }
}

void HomeControlPanel::refresh_radios() {
    if (!open_ || !panel_) return;
    rebuild();
}

void HomeControlPanel::add_pointer(lv_obj_t* row) {
    if (!ui::kLarge) return;
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    for (auto code : {LV_EVENT_HOVER_OVER, LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_CLICKED})
        lv_obj_add_event_cb(row, on_row_pointer, code, this);
}

HomeControlPanel::Focus HomeControlPanel::focus_of(const lv_obj_t* row) const {
    const lv_obj_t* rows[] = {wifi_row_, ble_row_, wifi_settings_row_, ble_settings_row_,
                              bright_row_, vol_row_, settings_row_, customize_row_};
    for (int i = 0; i < static_cast<int>(Focus::Count); ++i)
        if (rows[i] == row) return static_cast<Focus>(i);
    return Focus::Count;
}

void HomeControlPanel::on_row_pointer(lv_event_t* e) {
    auto* self = static_cast<HomeControlPanel*>(lv_event_get_user_data(e));
    auto* row = static_cast<lv_obj_t*>(lv_event_get_current_target(e));
    const Focus f = self->focus_of(row);
    if (f == Focus::Count || !self->open_) return;
    const auto code = lv_event_get_code(e);
    if (self->focus_ != f && code != LV_EVENT_RELEASED) {
        self->focus_ = f;
        self->paint_focus();
    }
    const bool slider = f == Focus::Brightness || f == Focus::Volume;
    if (slider) {
        if (code == LV_EVENT_HOVER_OVER || code == LV_EVENT_CLICKED) return;
        lv_point_t p{};
        lv_indev_get_point(lv_indev_active(), &p);
        lv_area_t a{};
        lv_obj_get_coords(row, &a);
        const int x = p.x - a.x1;
        const int track_end = kBarLeft + self->bar_track_w_;
        if (code == LV_EVENT_PRESSED && (x < kBarLeft || x > track_end)) {
            // The - / + icons step by 10, and the value text toggles mute (volume).
            if (x > track_end + kPlusW + 4) {
                if (f == Focus::Volume) self->toggle_mute();
            } else {
                self->nudge_slider(x < kBarLeft ? -10 : 10);
            }
            self->drag_slider_ = false;
            return;
        }
        if (code == LV_EVENT_PRESSED) self->drag_slider_ = true;
        if (!self->drag_slider_) return;
        const int pct = std::clamp((x - kBarLeft) * 100 / std::max(1, self->bar_track_w_), 0, 100);
        if (f == Focus::Brightness) {
            self->set_brightness(pct);
        } else if (code == LV_EVENT_RELEASED) {
            self->set_volume(pct); // one mixer call per drag, not per frame
            self->drag_slider_ = false;
        } else {
            self->volume_ = pct;
            self->muted_ = false;
            self->update_bars();
        }
        return;
    }
    // Activation may rebuild the panel and delete this row: run it after the event.
    if (code == LV_EVENT_CLICKED)
        lv_async_call([](void* p) { static_cast<HomeControlPanel*>(p)->activate(); }, self);
}

void HomeControlPanel::paint_focus() {
    style_row(wifi_row_, tokens_, focus_ == Focus::Wifi);
    style_row(ble_row_, tokens_, focus_ == Focus::Ble);
    style_row(wifi_settings_row_, tokens_, focus_ == Focus::WifiSettings);
    style_row(ble_settings_row_, tokens_, focus_ == Focus::BleSettings);
    style_row(bright_row_, tokens_, focus_ == Focus::Brightness);
    style_row(vol_row_, tokens_, focus_ == Focus::Volume);
    style_row(settings_row_, tokens_, focus_ == Focus::Settings);
    style_row(customize_row_, tokens_, focus_ == Focus::Customize);
}

void HomeControlPanel::set_brightness(int pct) {
    brightness_ = std::clamp(pct, 5, 100);
    platform::write_brightness_percent(brightness_);
    update_bars();
}

void HomeControlPanel::set_volume(int pct) {
    volume_ = std::clamp(pct, 0, 100);
    muted_ = false;
    const int cur = vm_.model().sound_volume();
    const int delta = volume_ - cur;
    platform::OutputLevel level;
    if (delta != 0 && platform::adjust_output_volume(delta, level)) {
        if (level.percent >= 0) {
            volume_ = level.percent;
            muted_ = level.muted;
            vm_.model().set_sound_volume(level.percent);
            vm_.model().set_sound_enabled(!level.muted && level.percent > 0);
            vm_.model().save_user_config();
        }
    } else {
        vm_.model().set_sound_volume(volume_);
        vm_.model().set_sound_enabled(volume_ > 0);
        vm_.model().save_user_config();
    }
    update_bars();
}

void HomeControlPanel::toggle_mute() {
    platform::OutputLevel level;
    if (platform::toggle_output_mute(level)) {
        if (level.percent >= 0) {
            volume_ = level.percent;
            muted_ = level.muted;
            vm_.model().set_sound_volume(level.percent);
            vm_.model().set_sound_enabled(!level.muted && level.percent > 0);
            vm_.model().save_user_config();
        } else {
            muted_ = level.muted;
            vm_.model().set_sound_enabled(!muted_);
            vm_.model().save_user_config();
        }
    } else {
        muted_ = !muted_;
        vm_.model().set_sound_enabled(!muted_);
        vm_.model().save_user_config();
    }
    update_bars();
}

void HomeControlPanel::nudge_slider(int delta) {
    if (focus_ == Focus::Brightness) set_brightness(brightness_ + delta);
    else if (focus_ == Focus::Volume) set_volume(volume_ + delta);
}

void HomeControlPanel::open_channel(const char* channel_id) {
    close();
    const int idx = model::HomeLayout::catalog_index(channel_id);
    if (idx < 0) return;
    vm_.set_channel_index(idx);
    vm_.open_selected_channel();
}

void HomeControlPanel::activate() {
    std::string err;
    switch (focus_) {
    case Focus::Wifi:
        if (platform::wifi_radio_is_on()) platform::wifi_radio_off(err);
        else platform::wifi_radio_on(err);
        rebuild();
        break;
    case Focus::Ble:
        if (platform::ble_power_is_on()) platform::ble_power_off(err);
        else platform::ble_power_on(err);
        rebuild();
        break;
    case Focus::WifiSettings:
        open_channel("wifi");
        break;
    case Focus::BleSettings:
        open_channel("ble");
        break;
    case Focus::Brightness:
        break;
    case Focus::Volume:
        toggle_mute();
        break;
    case Focus::Settings:
        close();
        if (on_settings_) on_settings_();
        break;
    case Focus::Customize:
        close();
        if (on_customize_) on_customize_();
        break;
    default:
        break;
    }
}

bool HomeControlPanel::focus_pair_swap(int dir) {
    // Horizontal move within a paired row (left/right halves).
    struct Pair {
        Focus a;
        Focus b;
    };
    const Pair pairs[] = {
        {Focus::Wifi, Focus::Ble},
        {Focus::WifiSettings, Focus::BleSettings},
        {Focus::Settings, Focus::Customize},
    };
    for (const auto& p : pairs) {
        if (focus_ == p.a && dir > 0) {
            focus_ = p.b;
            paint_focus();
            return true;
        }
        if (focus_ == p.b && dir < 0) {
            focus_ = p.a;
            paint_focus();
            return true;
        }
    }
    return false;
}

HomeControlPanel::Focus HomeControlPanel::focus_vertical(Focus cur, int dir) const {
    // Move by visual row, preserving left/right column when possible.
    const bool right = cur == Focus::Ble || cur == Focus::BleSettings || cur == Focus::Customize;
    enum class Row { Radios, RadioSettings, Brightness, Volume, Actions };
    Row row = Row::Radios;
    switch (cur) {
    case Focus::Wifi:
    case Focus::Ble:
        row = Row::Radios;
        break;
    case Focus::WifiSettings:
    case Focus::BleSettings:
        row = Row::RadioSettings;
        break;
    case Focus::Brightness:
        row = Row::Brightness;
        break;
    case Focus::Volume:
        row = Row::Volume;
        break;
    case Focus::Settings:
    case Focus::Customize:
        row = Row::Actions;
        break;
    default:
        break;
    }
    int r = static_cast<int>(row) + dir;
    if (r < 0) r = static_cast<int>(Row::Actions);
    if (r > static_cast<int>(Row::Actions)) r = 0;
    switch (static_cast<Row>(r)) {
    case Row::Radios:
        return right ? Focus::Ble : Focus::Wifi;
    case Row::RadioSettings:
        return right ? Focus::BleSettings : Focus::WifiSettings;
    case Row::Brightness:
        return Focus::Brightness;
    case Row::Volume:
        return Focus::Volume;
    case Row::Actions:
        return right ? Focus::Customize : Focus::Settings;
    }
    return cur;
}

bool HomeControlPanel::handle_key(uint32_t key) {
    if (!open_) return false;
    key = view::mirror_key(panel_, key);
    if (key == LV_KEY_ESC || key == platform::kKeyTab) {
        close();
        return true;
    }
    if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
        focus_ = focus_vertical(focus_, -1);
        paint_focus();
        return true;
    }
    if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x')) {
        focus_ = focus_vertical(focus_, 1);
        paint_focus();
        return true;
    }
    const bool on_slider = focus_ == Focus::Brightness || focus_ == Focus::Volume;
    if (on_slider && (key == LV_KEY_LEFT || ui::cp_arrow(key, 'z'))) {
        nudge_slider(-10);
        return true;
    }
    if (on_slider && (key == LV_KEY_RIGHT || ui::cp_arrow(key, 'c'))) {
        nudge_slider(10);
        return true;
    }
    if (!on_slider && (key == LV_KEY_LEFT || ui::cp_arrow(key, 'z'))) {
        if (!focus_pair_swap(-1)) {
            focus_ = focus_vertical(focus_, -1);
            paint_focus();
        }
        return true;
    }
    if (!on_slider && (key == LV_KEY_RIGHT || ui::cp_arrow(key, 'c'))) {
        if (!focus_pair_swap(1)) {
            focus_ = focus_vertical(focus_, 1);
            paint_focus();
        }
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n' || key == ' ') {
        activate();
        return true;
    }
    return true;
}

} // namespace view::widgets
