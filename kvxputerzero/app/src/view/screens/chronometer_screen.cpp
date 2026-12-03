#include "chronometer_screen.h"

#include "asset_manager.h"
#include "theme.h"
#include "ui_const.h"

namespace screen {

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

    auto* font = assets().load_standard_font(28);
    label_ = lv_label_create(content());
    lv_obj_set_style_text_font(label_, font ? font : &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(label_, tokens().ink, 0);
    lv_obj_align(label_, LV_ALIGN_CENTER, 0, -18);
    refresh_label();

    auto* hint = lv_label_create(content());
    auto* hint_font = assets().load_standard_font(11);
    lv_label_set_text(hint, "Enter start/stop   Reset stops");
    lv_obj_set_style_text_font(hint, hint_font ? hint_font : &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(hint, tokens().ink_dim, 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -4);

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
    refresh_label();
    lv_obj_set_style_text_color(label_, tokens().ink, 0);
}

bool ChronometerScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ENTER || key == ' ') {
        toggle_running();
        return true;
    }
    if (key == 'r' || key == 'R') {
        reset();
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> ChronometerScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {},
        {view::ICON_PLAY, [this]() { toggle_running(); }},
        {},
        {view::ICON_STOP, [this]() { reset(); }},
    }};
}

} // namespace screen
