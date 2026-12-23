#pragma once

#include "action_bar.h"
#include "kvx_screen.h"

#include <array>
#include <cstdint>

namespace screen {

class TimerScreen final : public KvxScreen {
public:
    TimerScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~TimerScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    static void on_tick(lv_timer_t* timer);
    void refresh_label();
    void toggle_running();
    void adjust(int delta);
    void adjust_held(uint32_t key, int base_delta);
    void reset_timer();
    void open_presets();
    void apply_preset(int seconds);
    void finish();
    void update_hint();
    int64_t remaining_ms() const;

    lv_obj_t* label_{nullptr};
    lv_obj_t* hint_{nullptr};
    lv_timer_t* tick_{nullptr};
    int64_t remaining_ms_{0};   // whole countdown budget
    int64_t deadline_ms_{0};    // lv_tick_get() deadline while running
    int preset_sec_{60};
    bool running_ = false;
    bool repeat_ = false;
    bool finished_ = false;
    bool show_ms_{false};

    uint32_t hold_key_{0};
    uint32_t hold_started_at_{0};
    uint32_t last_adjust_at_{0};
};

} // namespace screen
