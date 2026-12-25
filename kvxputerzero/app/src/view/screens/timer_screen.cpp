#include "timer_screen.h"

#include "i18n.h"
#include "asset_manager.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "pda_lib.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <string>
#include <vector>

namespace screen {

TimerScreen::TimerScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    int sec = view_model.timer_seconds();
    if (sec < 1) sec = 60;
    remaining_ms_ = static_cast<int64_t>(sec) * 1000;
    preset_sec_ = sec;
    init();
}

TimerScreen::~TimerScreen() {
    if (tick_) {
        lv_timer_delete(tick_);
    }
    tick_ = nullptr;
}

void TimerScreen::update_hint() {
    if (!hint_) return;
    // i18n: max 312 px at 10
    const char* hide = (ui::kLarge ? tr("Enter  +/-1s  hold faster  Tab  C  Shift+S hide ms") : tr("Enter  +/-1s  hold faster  Tab  C  S hide ms"));
    // i18n: max 312 px at 10
    const char* show = (ui::kLarge ? tr("Enter  +/-1s  hold faster  Tab  C  Shift+S show ms") : tr("Enter  +/-1s  hold faster  Tab  C  S show ms"));
    lv_label_set_text(hint_, show_ms_ ? hide : show);
}

void TimerScreen::build() {
    make_header(content(), tr("Timer"));

    auto* font = assets().load_standard_font(46);
    if (!font) font = assets().load_standard_font(40);
    label_ = lv_label_create(content());
    lv_obj_set_style_text_font(label_, font ? font : KVX_FONT(28), 0);
    lv_obj_set_style_text_color(label_, tokens().ink, 0);
    lv_obj_set_width(label_, view::kScreenWidth - ui::px(8));
    lv_obj_set_style_text_align(label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(label_, LV_ALIGN_CENTER, 0, -ui::px(6));
    refresh_label();

    hint_ = lv_label_create(content());
    auto* hint_font = assets().load_standard_font(10);
    lv_obj_set_style_text_font(hint_, hint_font ? hint_font : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(hint_, tokens().ink_dim, 0);
    lv_obj_set_width(hint_, view::kScreenWidth - ui::px(8));
    lv_obj_set_style_text_align(hint_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(hint_, LV_LABEL_LONG_CLIP);
    lv_obj_align(hint_, LV_ALIGN_BOTTOM_MID, 0, -ui::px(2));
    update_hint();

    tick_ = lv_timer_create(on_tick, 50, this);
    lv_timer_pause(tick_);
}

int64_t TimerScreen::remaining_ms() const {
    if (running_ && deadline_ms_ > 0) {
        const int64_t left = deadline_ms_ - static_cast<int64_t>(lv_tick_get());
        return left > 0 ? left : 0;
    }
    return remaining_ms_;
}

void TimerScreen::refresh_label() {
    const int64_t ms = remaining_ms();
    const int total_sec = static_cast<int>(ms / 1000);
    const int frac = static_cast<int>(ms % 1000);
    if (total_sec >= 3600) {
        const int h = total_sec / 3600;
        const int m = (total_sec % 3600) / 60;
        const int s = total_sec % 60;
        if (show_ms_) view::set_label_text(label_, sfmt("%d:%02d:%02d.%03d", h, m, s, frac).c_str());
        else view::set_label_text(label_, sfmt("%d:%02d:%02d", h, m, s).c_str());
    } else {
        const int m = total_sec / 60;
        const int s = total_sec % 60;
        if (show_ms_) view::set_label_text(label_, sfmt("%02d:%02d.%03d", m, s, frac).c_str());
        else view::set_label_text(label_, sfmt("%02d:%02d", m, s).c_str());
    }
}

void TimerScreen::finish() {
    running_ = false;
    finished_ = true;
    deadline_ms_ = 0;
    if (tick_) lv_timer_pause(tick_);
    remaining_ms_ = 0;
    refresh_label();
    lv_obj_set_style_text_color(label_, tokens().main, 0);
    tools::pda::play_alarm_beep();
    if (repeat_) {
        remaining_ms_ = static_cast<int64_t>(std::max(1, preset_sec_)) * 1000;
        finished_ = false;
        running_ = true;
        deadline_ms_ = static_cast<int64_t>(lv_tick_get()) + remaining_ms_;
        view_model().set_timer_seconds(preset_sec_);
        refresh_label();
        lv_obj_set_style_text_color(label_, tokens().accent, 0);
        if (tick_) lv_timer_resume(tick_);
    }
}

void TimerScreen::on_tick(lv_timer_t* timer) {
    auto* self = static_cast<TimerScreen*>(lv_timer_get_user_data(timer));
    if (!self || !self->running_) return;
    self->refresh_label();
    if (self->remaining_ms() <= 0) {
        self->remaining_ms_ = 0;
        self->finish();
    }
}

void TimerScreen::toggle_running() {
    if (finished_ && remaining_ms_ <= 0 && !repeat_) return;
    if (!running_) {
        if (remaining_ms_ <= 0) remaining_ms_ = static_cast<int64_t>(std::max(1, preset_sec_)) * 1000;
        deadline_ms_ = static_cast<int64_t>(lv_tick_get()) + remaining_ms_;
        running_ = true;
        finished_ = false;
        if (tick_) lv_timer_resume(tick_);
        lv_obj_set_style_text_color(label_, tokens().accent, 0);
    } else {
        remaining_ms_ = remaining_ms();
        deadline_ms_ = 0;
        running_ = false;
        if (tick_) lv_timer_pause(tick_);
        lv_obj_set_style_text_color(label_, tokens().ink, 0);
        refresh_label();
    }
}

void TimerScreen::adjust(int delta) {
    if (running_) {
        remaining_ms_ = remaining_ms();
        deadline_ms_ = 0;
        running_ = false;
        if (tick_) lv_timer_pause(tick_);
    }
    remaining_ms_ += static_cast<int64_t>(delta) * 1000;
    if (remaining_ms_ < 1000) remaining_ms_ = 1000;
    preset_sec_ = static_cast<int>(remaining_ms_ / 1000);
    finished_ = false;
    view_model().set_timer_seconds(preset_sec_);
    refresh_label();
    lv_obj_set_style_text_color(label_, tokens().ink, 0);
}

void TimerScreen::adjust_held(uint32_t key, int base_delta) {
    const uint32_t now = lv_tick_get();
    if (key != hold_key_ || last_adjust_at_ == 0 || lv_tick_elaps(last_adjust_at_) > 350) {
        hold_key_ = key;
        hold_started_at_ = now;
    }
    last_adjust_at_ = now;

    int step = base_delta;
    const uint32_t held = lv_tick_elaps(hold_started_at_);
    if (held >= 2000) {
        if (held >= 5000) step = base_delta * 30;
        else if (held >= 3500) step = base_delta * 10;
        else step = base_delta * 5;
    }
    adjust(step);
}

void TimerScreen::apply_preset(int seconds) {
    if (seconds < 1) seconds = 1;
    if (running_) {
        running_ = false;
        deadline_ms_ = 0;
        if (tick_) lv_timer_pause(tick_);
    }
    remaining_ms_ = static_cast<int64_t>(seconds) * 1000;
    preset_sec_ = seconds;
    finished_ = false;
    view_model().set_timer_seconds(remaining_ms_ > 0 ? static_cast<int>(remaining_ms_ / 1000) : seconds);
    refresh_label();
    lv_obj_set_style_text_color(label_, tokens().ink, 0);
}

void TimerScreen::reset_timer() {
    running_ = false;
    finished_ = false;
    deadline_ms_ = 0;
    if (tick_) lv_timer_pause(tick_);
    remaining_ms_ = static_cast<int64_t>(std::max(1, preset_sec_)) * 1000;
    view_model().set_timer_seconds(preset_sec_);
    refresh_label();
    lv_obj_set_style_text_color(label_, tokens().ink, 0);
}

void TimerScreen::open_presets() {
    std::vector<view::widgets::ContextAction> acts;
    const int mins[] = {1, 5, 10, 15, 25, 30, 60};
    for (int m : mins) {
        acts.push_back({sfmt(tr("%d min"), m), nullptr, [this, m]() { apply_preset(m * 60); }});
    }
    acts.push_back({repeat_ ? tr("Repeat: on") : tr("Repeat: off"), nullptr, [this]() {
                        repeat_ = !repeat_;
                        show_toast(repeat_ ? tr("Repeat on") : tr("Repeat off"));
                    }});
    open_context_menu(tr("Timer"), std::move(acts));
}

bool TimerScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ENTER) {
        toggle_running();
        return true;
    }
    if (key == ' ') {
        toggle_running();
        return true;
    }
    if (key == 's' || key == 'S') {
        show_ms_ = !show_ms_;
        update_hint();
        refresh_label();
        return true;
    }
    if (key == LV_KEY_RIGHT || key == '+' || key == '=') {
        adjust_held(key, 1);
        return true;
    }
    if (key == LV_KEY_LEFT || key == '-') {
        adjust_held(key, -1);
        return true;
    }
    if (key == LV_KEY_UP) {
        adjust_held(key, 1);
        return true;
    }
    if (key == LV_KEY_DOWN) {
        adjust_held(key, -1);
        return true;
    }
    if (key == platform::kKeyTab || key == LV_KEY_NEXT) {
        open_presets();
        return true;
    }
    if (key == 'c' || key == 'C') {
        view_model().open_chronometer(model::AppPage::Timer);
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> TimerScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_MINUS, [this]() { adjust(-1); }},
        {view::ICON_PLAY, [this]() { toggle_running(); }},
        {view::ICON_PLUS, [this]() { adjust(1); }},
        {view::ICON_STOP, [this]() { reset_timer(); }},
    }};
}

} // namespace screen
