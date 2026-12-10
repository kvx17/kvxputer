#include "chronometer_screen.h"

#include "asset_manager.h"
#include "kvx_style.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace screen {
namespace {

constexpr int kLapPanelW = (view::kScreenWidth * 25) / 100; // ~80px
constexpr int kTimePanelW = view::kScreenWidth - kLapPanelW;
constexpr int kVisibleLaps = 6;

} // namespace

ChronometerScreen::ChronometerScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
}

ChronometerScreen::~ChronometerScreen() {
    if (tick_) {
        lv_timer_delete(tick_);
        tick_ = nullptr;
    }
}

void ChronometerScreen::build() {
    make_header(content(), "Chronometer");
    const auto tok = tokens();

    const int body_h = view::kContentHeight - 20 - 14; // under header, above hint
    auto* time_panel = lv_obj_create(content());
    lv_obj_remove_style_all(time_panel);
    lv_obj_set_size(time_panel, kTimePanelW - 4, body_h);
    lv_obj_set_pos(time_panel, 2, 20);
    lv_obj_clear_flag(time_panel, LV_OBJ_FLAG_SCROLLABLE);

    auto* font = assets().load_standard_font(40);
    if (!font) font = assets().load_standard_font(36);
    label_ = lv_label_create(time_panel);
    lv_obj_set_style_text_font(label_, font ? font : &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(label_, tok.ink, 0);
    lv_obj_set_width(label_, kTimePanelW - 8);
    lv_obj_set_style_text_align(label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(label_, LV_ALIGN_CENTER, 0, 0);
    refresh_label();

    laps_panel_ = lv_obj_create(content());
    lv_obj_remove_style_all(laps_panel_);
    lv_obj_set_size(laps_panel_, kLapPanelW - 4, body_h);
    lv_obj_set_pos(laps_panel_, kTimePanelW, 20);
    lv_obj_set_style_border_width(laps_panel_, 1, 0);
    lv_obj_set_style_border_color(laps_panel_, tok.rule, 0);
    lv_obj_set_style_pad_all(laps_panel_, 3, 0);
    lv_obj_set_scroll_dir(laps_panel_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(laps_panel_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(laps_panel_, LV_OBJ_FLAG_SCROLLABLE);

    auto* lap_font = assets().load_standard_font(11);
    laps_label_ = lv_label_create(laps_panel_);
    lv_obj_set_style_text_font(laps_label_, lap_font ? lap_font : &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(laps_label_, tok.ink_dim, 0);
    lv_obj_set_width(laps_label_, kLapPanelW - 12);
    lv_obj_set_style_text_align(laps_label_, LV_TEXT_ALIGN_LEFT, 0);
    lv_label_set_long_mode(laps_label_, LV_LABEL_LONG_WRAP);
    lv_obj_align(laps_label_, LV_ALIGN_TOP_LEFT, 0, 0);
    refresh_laps();

    auto* hint = lv_label_create(content());
    auto* hint_font = assets().load_standard_font(10);
    lv_label_set_text(hint, "Enter start/stop  Space lap  Up/Dn scroll");
    lv_obj_set_style_text_font(hint, hint_font ? hint_font : &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(hint, tok.ink_dim, 0);
    lv_obj_set_width(hint, view::kScreenWidth - 8);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_CLIP);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -2);

    tick_ = lv_timer_create(on_tick, 100, this);
    lv_timer_pause(tick_);
}

void ChronometerScreen::refresh_label() {
    const uint32_t total = elapsed_tenths_;
    const uint32_t tenths = total % 10;
    const uint32_t secs = (total / 10) % 60;
    const uint32_t mins = total / 600;
    lv_label_set_text_fmt(label_, "%02u:%02u.%u", mins, secs, tenths);
}

void ChronometerScreen::refresh_laps() {
    if (!laps_label_) return;
    if (laps_.empty()) {
        lv_label_set_text(laps_label_, "Laps");
        lap_scroll_ = 0;
        return;
    }
    if (lap_scroll_ < 0) lap_scroll_ = 0;
    if (lap_scroll_ >= static_cast<int>(laps_.size())) {
        lap_scroll_ = static_cast<int>(laps_.size()) - 1;
    }
    std::string text;
    const int start = lap_scroll_;
    const int end = std::min(start + kVisibleLaps, static_cast<int>(laps_.size()));
    for (int i = start; i < end; ++i) {
        const uint32_t total = laps_[static_cast<size_t>(i)];
        const uint32_t tenths = total % 10;
        const uint32_t secs = (total / 10) % 60;
        const uint32_t mins = total / 600;
        char buf[28];
        std::snprintf(buf, sizeof(buf), "%d %02u:%02u.%u", i + 1, mins, secs, tenths);
        if (!text.empty()) text += '\n';
        text += buf;
    }
    lv_label_set_text(laps_label_, text.c_str());
    if (laps_panel_) lv_obj_scroll_to_y(laps_panel_, 0, LV_ANIM_OFF);
}

void ChronometerScreen::scroll_laps(int delta) {
    if (laps_.empty()) return;
    lap_scroll_ += delta;
    if (lap_scroll_ < 0) lap_scroll_ = 0;
    const int max_scroll = std::max(0, static_cast<int>(laps_.size()) - 1);
    if (lap_scroll_ > max_scroll) lap_scroll_ = max_scroll;
    refresh_laps();
}

void ChronometerScreen::on_tick(lv_timer_t* timer) {
    auto* self = static_cast<ChronometerScreen*>(lv_timer_get_user_data(timer));
    if (!self || !self->running_) return;
    ++self->elapsed_tenths_;
    self->refresh_label();
}

void ChronometerScreen::toggle_running() {
    running_ = !running_;
    if (running_) {
        lv_timer_resume(tick_);
        lv_obj_set_style_text_color(label_, tokens().accent, 0);
    } else {
        lv_timer_pause(tick_);
        lv_obj_set_style_text_color(label_, tokens().ink, 0);
    }
}

void ChronometerScreen::reset() {
    running_ = false;
    if (tick_) lv_timer_pause(tick_);
    elapsed_tenths_ = 0;
    laps_.clear();
    lap_scroll_ = 0;
    refresh_label();
    refresh_laps();
    lv_obj_set_style_text_color(label_, tokens().ink, 0);
}

void ChronometerScreen::record_lap() {
    if (!running_) return;
    laps_.insert(laps_.begin(), elapsed_tenths_);
    lap_scroll_ = 0; // newest first
    refresh_laps();
}

bool ChronometerScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ENTER) {
        toggle_running();
        return true;
    }
    if (key == ' ') {
        record_lap();
        return true;
    }
    if (key == 'r' || key == 'R') {
        reset();
        return true;
    }
    if (key == 'l' || key == 'L') {
        record_lap();
        return true;
    }
    if (key == LV_KEY_UP) {
        scroll_laps(-1);
        return true;
    }
    if (key == LV_KEY_DOWN) {
        scroll_laps(1);
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> ChronometerScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_PLUS, [this]() { record_lap(); }},
        {view::ICON_PLAY, [this]() { toggle_running(); }},
        {},
        {view::ICON_STOP, [this]() { reset(); }},
    }};
}

} // namespace screen
