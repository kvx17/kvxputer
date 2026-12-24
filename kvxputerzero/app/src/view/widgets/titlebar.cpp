/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "titlebar.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <ctime>

#include "asset_manager.h"
#include "ble_scan.h"
#include "device_status.h"
#include "kvx_style.h"
#include "radio_player.h"
#include "theme.h"
#include "ui_const.h"
#include "wifi_scan.h"

namespace view::widgets {
namespace {

constexpr uint32_t kDeviceRefreshTicks = 5;

const char* wifi_icon(int32_t strength_percent, bool connected, bool radio_on) {
    if (connected) {
        if (strength_percent < 0) {
            return ICON_WIFI_HIGH;
        }
        if (strength_percent < 35) {
            return ICON_WIFI_LOW;
        }
        if (strength_percent < 70) {
            return ICON_WIFI_MEDIUM;
        }
        return ICON_WIFI_HIGH;
    }
    // Radio enabled but not associated → wifi-x; radio off → wifi-slash.
    return radio_on ? ICON_WIFI_X : ICON_WIFI_OFF;
}

const char* bluetooth_icon(bool radio_on, bool connected) {
    if (!radio_on) {
        return ICON_BLE_SLASH;
    }
    return connected ? ICON_BLE_CONNECTED : ICON_BLE_X;
}

const char* battery_icon(int32_t capacity_percent, bool charging) {
    if (charging) {
        return ICON_BAT_CHARGING;
    }
    if (capacity_percent >= 95) {
        return ICON_BAT_FULL;
    }
    if (capacity_percent >= 70) {
        return ICON_BAT_HIGH;
    }
    if (capacity_percent >= 35) {
        return ICON_BAT_MEDIUM;
    }
    if (capacity_percent >= 10) {
        return ICON_BAT_LOW;
    }
    return ICON_BAT_EMPTY;
}

void set_visible(lv_obj_t* obj, bool visible) {
    if (!obj) return;
    if (visible) {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

lv_color_t meter_color(int32_t percent, lv_color_t ink) {
    if (percent < 0) return ink;
    if (percent < 50) return lv_color_hex(0x39FF14);   // green
    if (percent < 75) return lv_color_hex(0xF0D030);   // yellow
    if (percent < 90) return lv_color_hex(0xF0A020);   // orange
    return lv_color_hex(0xE03050);                     // red
}

void set_meter_pair(lv_obj_t* icon, lv_obj_t* pct, int32_t value, bool show, lv_color_t ink) {
    set_visible(icon, show && value >= 0);
    set_visible(pct, show && value >= 0);
    if (!show || value < 0 || !pct) return;
    std::array<char, 5> text{};
    std::snprintf(text.data(), text.size(), "%d", std::clamp(value, 0, 100));
    lv_label_set_text(pct, text.data());
    lv_obj_set_style_text_color(pct, meter_color(value, ink), 0);
}

} // namespace

TitleBar::TitleBar(lv_obj_t* parent, viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseWidgets(parent), view_model_(view_model), assets_(assets) {}

TitleBar::~TitleBar() {
    if (refresh_timer_) {
        lv_timer_delete(refresh_timer_);
        refresh_timer_ = nullptr;
    }
}

void TitleBar::layout_status_widths(bool meters_on) {
    // One-line title with a moderately compact meter cluster (between tight and loose).
    if (title_label_) lv_obj_set_width(title_label_, meters_on ? ui::px(92) : ui::px(124));
    if (status_row_) lv_obj_set_size(status_row_, meters_on ? ui::px(224) : ui::px(192), LV_PCT(100));
}

void TitleBar::build() {
    if (core_obj_) {
        return;
    }

    const auto tokens = view::make_tokens(view_model_.pri_color(), view_model_.sec_color(),
                                          view_model_.bg_color());
    meters_on_ = view_model_.model().status_meters();

    core_obj_ = lv_obj_create(parent_);
    lv_obj_remove_style_all(core_obj_);
    lv_obj_set_style_base_dir(core_obj_, LV_BASE_DIR_LTR, 0); // app name, icons and clock
    lv_obj_set_size(core_obj_, LV_PCT(100), kTitleBarHeight);
    lv_obj_align(core_obj_, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_clear_flag(core_obj_, LV_OBJ_FLAG_SCROLLABLE);
    view::style_bar(core_obj_, tokens);
    lv_obj_set_style_border_width(core_obj_, ui::px(1), 0);
    lv_obj_set_style_border_side(core_obj_, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(core_obj_, tokens.rule, 0);
    lv_obj_set_style_border_opa(core_obj_, LV_OPA_COVER, 0);

    title_label_ = lv_label_create(core_obj_);
    lv_label_bind_text(title_label_, view_model_.title_subject(), nullptr);
    lv_label_set_long_mode(title_label_, LV_LABEL_LONG_DOT);
    const lv_font_t* title_font = assets_.load_standard_font(10);
    lv_obj_set_style_text_font(title_label_, title_font ? title_font : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(title_label_, tokens.ink, 0);
    lv_obj_set_height(title_label_, ui::px(14));
    lv_obj_set_style_max_height(title_label_, ui::px(14), 0);
    lv_obj_align(title_label_, LV_ALIGN_LEFT_MID, ui::px(3), 0);

    status_row_ = lv_obj_create(core_obj_);
    lv_obj_remove_style_all(status_row_);
    lv_obj_align(status_row_, LV_ALIGN_RIGHT_MID, -ui::px(2), 0);
    lv_obj_set_flex_flow(status_row_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(status_row_, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(status_row_, ui::px(1), 0);
    lv_obj_clear_flag(status_row_, LV_OBJ_FLAG_SCROLLABLE);
    layout_status_widths(meters_on_);

    const lv_font_t* icon_font = assets_.load_font("Phosphor-Fill.ttf", 11);
    if (!icon_font) {
        icon_font = KVX_FONT(12);
    }
    const lv_font_t* status_font =
        assets_.load_standard_font(10, app::StandardFontWeight::Regular);
    if (!status_font) {
        status_font = KVX_FONT(12);
    }
    auto style_status = [&](lv_obj_t* label, const lv_font_t* font, int32_t width) {
        lv_obj_set_width(label, width);
        lv_obj_set_style_text_font(label, font, 0);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(label, tokens.ink, 0);
    };

    playing_label_ = lv_label_create(status_row_);
    style_status(playing_label_, icon_font, ui::px(11));
    lv_label_set_text(playing_label_, ICON_PLAY);
    set_visible(playing_label_, false);

    wifi_label_ = lv_label_create(status_row_);
    style_status(wifi_label_, icon_font, ui::px(11));
    bluetooth_label_ = lv_label_create(status_row_);
    style_status(bluetooth_label_, icon_font, ui::px(11));
    ethernet_label_ = lv_label_create(status_row_);
    style_status(ethernet_label_, icon_font, ui::px(11));

    circuitry_label_ = lv_label_create(status_row_);
    style_status(circuitry_label_, icon_font, ui::px(11));
    lv_label_set_text(circuitry_label_, ICON_CIRCUITRY);
    set_visible(circuitry_label_, false);

    plugs_label_ = lv_label_create(status_row_);
    style_status(plugs_label_, icon_font, ui::px(11));
    lv_label_set_text(plugs_label_, ICON_PLUGS);
    set_visible(plugs_label_, false);

    cpu_icon_label_ = lv_label_create(status_row_);
    style_status(cpu_icon_label_, icon_font, ui::px(11));
    lv_label_set_text(cpu_icon_label_, ICON_CPU);
    cpu_pct_label_ = lv_label_create(status_row_);
    style_status(cpu_pct_label_, status_font, ui::px(16));

    mem_icon_label_ = lv_label_create(status_row_);
    style_status(mem_icon_label_, icon_font, ui::px(11));
    lv_label_set_text(mem_icon_label_, ICON_MEMORY);
    mem_pct_label_ = lv_label_create(status_row_);
    style_status(mem_pct_label_, status_font, ui::px(16));

    disk_icon_label_ = lv_label_create(status_row_);
    style_status(disk_icon_label_, icon_font, ui::px(11));
    lv_label_set_text(disk_icon_label_, ICON_DATABASE);
    disk_pct_label_ = lv_label_create(status_row_);
    style_status(disk_pct_label_, status_font, ui::px(16));

    battery_icon_label_ = lv_label_create(status_row_);
    style_status(battery_icon_label_, icon_font, ui::px(11));
    battery_percent_label_ = lv_label_create(status_row_);
    style_status(battery_percent_label_, status_font, ui::px(22));
    time_label_ = lv_label_create(status_row_);
    style_status(time_label_, status_font, ui::px(28));

    refresh_time();
    refresh_device_status();
    refresh_timer_ = lv_timer_create(refresh_timer_cb, 1000, this);
}

void TitleBar::refresh_time() {
    const std::time_t now = std::time(nullptr);
    std::tm local_time{};
#if defined(_WIN32)
    localtime_s(&local_time, &now);
#else
    localtime_r(&now, &local_time);
#endif
    std::array<char, 6> text{};
    std::strftime(text.data(), text.size(), "%H:%M", &local_time);
    lv_label_set_text(time_label_, text.data());
}

void TitleBar::refresh_device_status() {
    const auto status = platform::read_device_status();
    const auto tokens = view::make_tokens(view_model_.pri_color(), view_model_.sec_color(),
                                          view_model_.bg_color());

    const bool meters = view_model_.model().status_meters();
    if (meters != meters_on_) {
        meters_on_ = meters;
        layout_status_widths(meters_on_);
    }

    set_visible(playing_label_, platform::RadioPlayer::instance().is_active());

    const bool wifi_radio_on = status.wifi_connected || platform::wifi_radio_is_on();
    lv_label_set_text(wifi_label_,
                      wifi_icon(status.wifi_strength_percent, status.wifi_connected, wifi_radio_on));
    set_visible(wifi_label_, true);

    const bool ble_on = platform::ble_power_is_on();
    const bool ble_connected = ble_on && platform::ble_any_device_connected();
    lv_label_set_text(bluetooth_label_, bluetooth_icon(ble_on, ble_connected));
    set_visible(bluetooth_label_, true);

    lv_label_set_text(ethernet_label_, status.ethernet_connected ? ICON_ETHERNET : ICON_NETWORK_SLASH);
    set_visible(ethernet_label_, true);

    set_visible(circuitry_label_, status.cap_present);
    set_visible(plugs_label_, status.grove_present);

    set_meter_pair(cpu_icon_label_, cpu_pct_label_, status.cpu_percent, meters_on_, tokens.ink);
    set_meter_pair(mem_icon_label_, mem_pct_label_, status.mem_percent, meters_on_, tokens.ink);
    set_meter_pair(disk_icon_label_, disk_pct_label_, status.disk_percent, meters_on_, tokens.ink);

    lv_label_set_text(battery_icon_label_,
                      battery_icon(status.battery_percent, status.battery_charging));
    set_visible(battery_icon_label_, status.battery_present);
    set_visible(battery_percent_label_, status.battery_present);
    if (status.battery_present) {
        std::array<char, 6> percent{};
        std::snprintf(percent.data(), percent.size(), "%d%%", std::clamp(status.battery_percent, 0, 100));
        lv_label_set_text(battery_percent_label_, percent.data());
    }
}

void TitleBar::refresh_timer_cb(lv_timer_t* timer) {
    auto* title_bar = static_cast<TitleBar*>(lv_timer_get_user_data(timer));
    if (!title_bar) {
        return;
    }
    title_bar->refresh_time();
    // Playing glyph updates every second; Wi-Fi / battery / meters every 5s.
    set_visible(title_bar->playing_label_, platform::RadioPlayer::instance().is_active());
    if (++title_bar->refresh_tick_ >= kDeviceRefreshTicks) {
        title_bar->refresh_tick_ = 0;
        title_bar->refresh_device_status();
    }
}

} // namespace view::widgets
