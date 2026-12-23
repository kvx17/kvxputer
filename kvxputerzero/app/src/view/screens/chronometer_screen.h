#pragma once

#include "action_bar.h"
#include "kvx_screen.h"

#include <array>
#include <cstdint>
#include <vector>

namespace screen {

// Count-up chronometer. One screen shared by the Clock submenu, Tools, and Timer.
class ChronometerScreen final : public KvxScreen {
public:
    ChronometerScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~ChronometerScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    static void on_tick(lv_timer_t* timer);
    void refresh_label();
    void refresh_laps();
    void toggle_running();
    void reset();
    void record_lap();
    void scroll_laps(int delta);
    void update_hint();
    uint32_t elapsed_ms() const;
    void format_time(char* buf, size_t n, uint32_t ms) const;

    lv_obj_t* label_{nullptr};
    lv_obj_t* laps_panel_{nullptr};
    lv_obj_t* laps_label_{nullptr};
    lv_obj_t* hint_{nullptr};
    lv_timer_t* tick_{nullptr};
    uint32_t base_ms_{0};       // accumulated while stopped
    uint32_t started_at_{0};    // lv_tick_get() when last started
    bool running_{false};
    bool show_ms_{false};
    std::vector<uint32_t> laps_; // newest first, milliseconds
    int lap_scroll_{0};
};

} // namespace screen
