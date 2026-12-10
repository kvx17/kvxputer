#include "timer_screen.h"

#include "asset_manager.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "pda_lib.h"
#include "theme.h"
#include "ui_const.h"

#include <string>
#include <vector>

namespace screen {

TimerScreen::TimerScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    remaining_ = view_model.timer_seconds();
    if (remaining_ < 1) remaining_ = 60;
    preset_ = remaining_;
    init();
}

TimerScreen::~TimerScreen() {
    if (tick_) {
        lv_timer_delete(tick_);
    }
    tick_ = nullptr;
}

void TimerScreen::build() {
    make_header(content(), "Timer");

    // Fill the content area under the header; hint stays on one short bottom line.
    auto* font = assets().load_standard_font(46);
    if (!font) font = assets().load_standard_font(40);
    label_ = lv_label_create(content());
    lv_obj_set_style_text_font(label_, font ? font : &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(label_, tokens().ink, 0);
    lv_obj_set_width(label_, view::kScreenWidth - 8);
    lv_obj_set_style_text_align(label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(label_, LV_ALIGN_CENTER, 0, -6);
    refresh_label();

    hint_ = lv_label_create(content());
    auto* hint_font = assets().load_standard_font(10);
    lv_label_set_text(hint_, "Enter  +/-1s  hold faster  Tab  C");
    lv_obj_set_style_text_font(hint_, hint_font ? hint_font : &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(hint_, tokens().ink_dim, 0);
    lv_obj_set_width(hint_, view::kScreenWidth - 8);
    lv_obj_set_style_text_align(hint_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(hint_, LV_LABEL_LONG_CLIP);
    lv_obj_align(hint_, LV_ALIGN_BOTTOM_MID, 0, -2);

    tick_ = lv_timer_create(on_tick, 1000, this);
    lv_timer_pause(tick_);
}

void TimerScreen::refresh_label() {
    if (remaining_ >= 3600) {
        const int h = remaining_ / 3600;
        const int m = (remaining_ % 3600) / 60;
        const int s = remaining_ % 60;
        lv_label_set_text_fmt(label_, "%d:%02d:%02d", h, m, s);
    } else {
        const int m = remaining_ / 60;
        const int s = remaining_ % 60;
        lv_label_set_text_fmt(label_, "%02d:%02d", m, s);
    }
}

void TimerScreen::finish() {
    running_ = false;
    finished_ = true;
    if (tick_) lv_timer_pause(tick_);
    remaining_ = 0;
    refresh_label();
    lv_obj_set_style_text_color(label_, tokens().main, 0);
    tools::pda::play_alarm_beep();
    if (repeat_) {
        remaining_ = preset_ < 1 ? 1 : preset_;
        finished_ = false;
        running_ = true;
        view_model().set_timer_seconds(remaining_);
        refresh_label();
        lv_obj_set_style_text_color(label_, tokens().accent, 0);
        if (tick_) lv_timer_resume(tick_);
    }
}

void TimerScreen::on_tick(lv_timer_t* timer) {
    auto* self = static_cast<TimerScreen*>(lv_timer_get_user_data(timer));
    if (!self || !self->running_) return;
    if (self->remaining_ > 0) {
        self->remaining_--;
        self->refresh_label();
    }
    if (self->remaining_ <= 0) {
        self->finish();
    }
}

void TimerScreen::toggle_running() {
    if (finished_ && remaining_ <= 0 && !repeat_) return;
    running_ = !running_;
    finished_ = false;
    if (running_) {
        if (tick_) lv_timer_resume(tick_);
        lv_obj_set_style_text_color(label_, tokens().accent, 0);
    } else {
        if (tick_) lv_timer_pause(tick_);
        lv_obj_set_style_text_color(label_, tokens().ink, 0);
    }
}

void TimerScreen::adjust(int delta) {
    remaining_ += delta;
    if (remaining_ < 1) remaining_ = 1;
    preset_ = remaining_;
    finished_ = false;
    view_model().set_timer_seconds(remaining_);
    refresh_label();
    if (!running_) lv_obj_set_style_text_color(label_, tokens().ink, 0);
}

void TimerScreen::adjust_held(uint32_t key, int base_delta) {
    const uint32_t now = lv_tick_get();
    // New hold if the key changed or the previous step was long enough ago to be a fresh press.
    if (key != hold_key_ || last_adjust_at_ == 0 || lv_tick_elaps(last_adjust_at_) > 350) {
        hold_key_ = key;
        hold_started_at_ = now;
    }
    last_adjust_at_ = now;

    int step = base_delta;
    const uint32_t held = lv_tick_elaps(hold_started_at_);
    if (held >= 2000) {
        // After two seconds of hold, step faster (still in whole seconds).
        if (held >= 5000) step = base_delta * 30;
        else if (held >= 3500) step = base_delta * 10;
        else step = base_delta * 5;
    }
    adjust(step);
}

void TimerScreen::apply_preset(int seconds) {
    if (seconds < 1) seconds = 1;
    remaining_ = seconds;
    preset_ = seconds;
    finished_ = false;
    view_model().set_timer_seconds(remaining_);
    refresh_label();
    if (!running_) lv_obj_set_style_text_color(label_, tokens().ink, 0);
}

void TimerScreen::reset_timer() {
    running_ = false;
    finished_ = false;
    if (tick_) lv_timer_pause(tick_);
    remaining_ = preset_ < 1 ? 1 : preset_;
    view_model().set_timer_seconds(remaining_);
    refresh_label();
    lv_obj_set_style_text_color(label_, tokens().ink, 0);
}

void TimerScreen::open_presets() {
    std::vector<view::widgets::ContextAction> acts;
    const int mins[] = {1, 5, 10, 15, 25, 30, 60};
    for (int m : mins) {
        const std::string label = std::to_string(m) + " min";
        acts.push_back({label, nullptr, [this, m]() { apply_preset(m * 60); }});
    }
    acts.push_back({repeat_ ? "Repeat: on" : "Repeat: off", nullptr, [this]() {
                        repeat_ = !repeat_;
                        show_toast(repeat_ ? "Repeat on" : "Repeat off");
                    }});
    open_context_menu("Timer", std::move(acts));
}

bool TimerScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ENTER) {
        toggle_running();
        return true;
    }
    if (key == ' ') {
        // Space mirrors Enter for start/stop on timer.
        toggle_running();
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
