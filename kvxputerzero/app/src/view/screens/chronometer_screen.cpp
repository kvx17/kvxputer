#include "chronometer_screen.h"

#include "i18n.h"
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
constexpr int kVisibleLaps = ui::kLarge ? 14 : 6;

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

void ChronometerScreen::update_hint() {
    if (!hint_) return;
    // i18n: max 312 px at 10
    const char* hide = (ui::kLarge ? tr("Enter start/stop  Space lap  Up/Dn  Shift+S hide ms") : tr("Enter start/stop  Space lap  Up/Dn  S hide ms"));
    // i18n: max 312 px at 10
    const char* show = (ui::kLarge ? tr("Enter start/stop  Space lap  Up/Dn  Shift+S show ms") : tr("Enter start/stop  Space lap  Up/Dn  S show ms"));
    lv_label_set_text(hint_, show_ms_ ? hide : show);
}

void ChronometerScreen::build() {
    make_header(content(), tr("Chronometer"));
    const auto tok = tokens();

    const int body_h = view::kContentHeight - ui::px(20) - ui::px(14); // under header, above hint
    auto* time_panel = lv_obj_create(content());
    lv_obj_remove_style_all(time_panel);
    lv_obj_set_size(time_panel, kTimePanelW - ui::px(4), body_h);
    lv_obj_set_pos(time_panel, ui::px(2), ui::px(20));
    lv_obj_clear_flag(time_panel, LV_OBJ_FLAG_SCROLLABLE);

    auto* font = assets().load_standard_font(36);
    if (!font) font = assets().load_standard_font(32);
    label_ = lv_label_create(time_panel);
    lv_obj_set_style_text_font(label_, font ? font : KVX_FONT(28), 0);
    lv_obj_set_style_text_color(label_, tok.ink, 0);
    lv_obj_set_width(label_, kTimePanelW - ui::px(8));
    lv_obj_set_style_text_align(label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(label_, LV_ALIGN_CENTER, 0, 0);
    refresh_label();

    laps_panel_ = lv_obj_create(content());
    lv_obj_remove_style_all(laps_panel_);
    lv_obj_set_size(laps_panel_, kLapPanelW - ui::px(4), body_h);
    lv_obj_set_pos(laps_panel_, kTimePanelW, ui::px(20));
    lv_obj_set_style_border_width(laps_panel_, ui::px(1), 0);
    lv_obj_set_style_border_color(laps_panel_, tok.rule, 0);
    lv_obj_set_style_pad_all(laps_panel_, ui::px(3), 0);
    lv_obj_set_scroll_dir(laps_panel_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(laps_panel_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(laps_panel_, LV_OBJ_FLAG_SCROLLABLE);

    auto* lap_font = assets().load_standard_font(11);
    laps_label_ = lv_label_create(laps_panel_);
    lv_obj_set_style_text_font(laps_label_, lap_font ? lap_font : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(laps_label_, tok.ink_dim, 0);
    lv_obj_set_width(laps_label_, kLapPanelW - ui::px(12));
    lv_obj_set_style_text_align(laps_label_, LV_TEXT_ALIGN_LEFT, 0);
    lv_label_set_long_mode(laps_label_, LV_LABEL_LONG_WRAP);
    lv_obj_align(laps_label_, LV_ALIGN_TOP_LEFT, 0, 0);
    refresh_laps();

    hint_ = lv_label_create(content());
    auto* hint_font = assets().load_standard_font(10);
    lv_obj_set_style_text_font(hint_, hint_font ? hint_font : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(hint_, tok.ink_dim, 0);
    lv_obj_set_width(hint_, view::kScreenWidth - ui::px(8));
    lv_obj_set_style_text_align(hint_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(hint_, LV_LABEL_LONG_CLIP);
    lv_obj_align(hint_, LV_ALIGN_BOTTOM_MID, 0, -ui::px(2));
    update_hint();

    tick_ = lv_timer_create(on_tick, 50, this);
    lv_timer_pause(tick_);
}

uint32_t ChronometerScreen::elapsed_ms() const {
    if (running_) return base_ms_ + (lv_tick_get() - started_at_);
    return base_ms_;
}

void ChronometerScreen::format_time(char* buf, size_t n, uint32_t ms) const {
    const uint32_t total_sec = ms / 1000;
    const uint32_t frac = ms % 1000;
    const uint32_t secs = total_sec % 60;
    const uint32_t mins = total_sec / 60;
    if (show_ms_) std::snprintf(buf, n, "%02u:%02u.%03u", mins, secs, frac);
    else std::snprintf(buf, n, "%02u:%02u", mins, secs);
}

void ChronometerScreen::refresh_label() {
    char buf[24];
    format_time(buf, sizeof(buf), elapsed_ms());
    view::set_label_text(label_, buf);
}

void ChronometerScreen::refresh_laps() {
    if (!laps_label_) return;
    if (laps_.empty()) {
        view::set_label_text(laps_label_, tr("Laps"));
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
        char time[24];
        format_time(time, sizeof(time), laps_[static_cast<size_t>(i)]);
        char buf[40];
        std::snprintf(buf, sizeof(buf), "%d %s", i + 1, time);
        if (!text.empty()) text += '\n';
        text += buf;
    }
    view::set_label_text(laps_label_, text.c_str());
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
    self->refresh_label();
}

void ChronometerScreen::toggle_running() {
    if (!running_) {
        started_at_ = lv_tick_get();
        running_ = true;
        lv_timer_resume(tick_);
        lv_obj_set_style_text_color(label_, tokens().accent, 0);
    } else {
        base_ms_ = elapsed_ms();
        running_ = false;
        lv_timer_pause(tick_);
        lv_obj_set_style_text_color(label_, tokens().ink, 0);
        refresh_label();
    }
}

void ChronometerScreen::reset() {
    running_ = false;
    if (tick_) lv_timer_pause(tick_);
    base_ms_ = 0;
    started_at_ = 0;
    laps_.clear();
    lap_scroll_ = 0;
    refresh_label();
    refresh_laps();
    lv_obj_set_style_text_color(label_, tokens().ink, 0);
}

void ChronometerScreen::record_lap() {
    if (!running_) return;
    laps_.insert(laps_.begin(), elapsed_ms());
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
    if (key == 's' || key == 'S') {
        show_ms_ = !show_ms_;
        update_hint();
        refresh_label();
        refresh_laps();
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
