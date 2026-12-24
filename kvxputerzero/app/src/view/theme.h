/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "lvgl.h"
#include "ui_profile.h"

namespace view {

// Profile metrics (ui_profile.h). Compact: 320x170, bars 18/30/18.
constexpr int kScreenWidth     = ui::kUi.screen_width;
constexpr int kScreenHeight    = ui::kUi.screen_height;
constexpr int kTitleBarHeight  = ui::kUi.title_bar_height;  // status: time / wifi / battery
constexpr int kNavBarHeight    = ui::kUi.nav_bar_height;
constexpr int kActionBarHeight = ui::kUi.action_bar_height; // key 4–8 hints

// Usable area between status TitleBar and bottom ActionBar.
constexpr int kContentHeight = kScreenHeight - kTitleBarHeight - kActionBarHeight;

struct ThemePalette {
    lv_color_t background;
    lv_color_t surface;
    lv_color_t bar;
    lv_color_t button;
    lv_color_t border;
    lv_color_t text;
    lv_color_t text_disabled;
    lv_color_t primary;
    lv_color_t info;
    lv_color_t success;
    lv_color_t warning;
    lv_color_t error;
};

ThemePalette palette(bool dark_mode);
void apply_lvgl_theme(lv_display_t* display, bool dark_mode, const lv_font_t* font = LV_FONT_DEFAULT);

} // namespace view
