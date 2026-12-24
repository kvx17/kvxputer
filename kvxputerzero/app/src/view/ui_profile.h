/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

// UI size profile, selected at build time (CMake KVX_UI_PROFILE / KVX_DEVICE).
//   compact  Cardputer Zero 320x170. Every value here is the original constant,
//            so the compact build is unchanged by construction.
//   large    HackberryPi CM5 720x720 touch panel, native hi-DPI (2x metrics).
// Screens are shared between profiles: they size things with ui::px() and the
// kUi metrics, and fonts are scaled centrally by AssetManager / KVX_FONT().

#include <cstdint>

#ifndef KVX_UI_LARGE
#define KVX_UI_LARGE 0
#endif

namespace ui {

struct UiMetrics {
    int32_t scale;            // layout multiplier applied by px()
    int32_t screen_width;
    int32_t screen_height;
    int32_t title_bar_height; // status: time / wifi / battery
    int32_t nav_bar_height;
    int32_t action_bar_height;// key 4–8 hints
    int32_t min_touch_target; // smallest comfortable tap target (0 = no touch)
    bool touch;
};

#if KVX_UI_LARGE
inline constexpr UiMetrics kUi{
    .scale = 2,
    .screen_width = 720,
    .screen_height = 720,
    .title_bar_height = 36,
    .nav_bar_height = 60,
    .action_bar_height = 56, // touch-friendly icon bar (no key digits on this device)
    .min_touch_target = 44,
    .touch = true,
};
#else
inline constexpr UiMetrics kUi{
    .scale = 1,
    .screen_width = 320,
    .screen_height = 170,
    .title_bar_height = 18,
    .nav_bar_height = 30,
    .action_bar_height = 18,
    .min_touch_target = 0,
    .touch = false,
};
#endif

inline constexpr bool kLarge = KVX_UI_LARGE != 0;

// Cardputer arrow-cluster letters (F up, X down, Z left, C right; some screens rotate them) used
// as arrows. The HackberryPi keyboard has real arrows and WASD, so there they stay plain letters.
constexpr bool cp_arrow(uint32_t key, char lower) {
    return !kLarge && (key == static_cast<uint32_t>(lower) || key == static_cast<uint32_t>(lower - 32));
}

// Layout pixels: a size designed for the 320x170 panel, in this profile's pixels.
constexpr int32_t px(int32_t v) { return v * kUi.scale; }

// Font pixel size for a size designed for the 320x170 panel.
constexpr uint32_t font_px(uint32_t v) { return v * static_cast<uint32_t>(kUi.scale); }

} // namespace ui

// Built-in Montserrat font for a compact-profile size. LVGL only ships even
// sizes up to 48, so the large profile maps each size to its nearest 2x.
#define KVX_FONT_CAT_(a, b) a##b
#define KVX_FONT_CAT(a, b) KVX_FONT_CAT_(a, b)
#if KVX_UI_LARGE
#define KVX_FONT_PX_10 20
#define KVX_FONT_PX_12 24
#define KVX_FONT_PX_14 28
#define KVX_FONT_PX_16 32
#define KVX_FONT_PX_18 36
#define KVX_FONT_PX_20 40
#define KVX_FONT_PX_24 48
#define KVX_FONT_PX_28 48
#else
#define KVX_FONT_PX_10 10
#define KVX_FONT_PX_12 12
#define KVX_FONT_PX_14 14
#define KVX_FONT_PX_16 16
#define KVX_FONT_PX_18 18
#define KVX_FONT_PX_20 20
#define KVX_FONT_PX_24 24
#define KVX_FONT_PX_28 28
#endif
#define KVX_FONT(n) (&KVX_FONT_CAT(lv_font_montserrat_, KVX_FONT_PX_##n))
