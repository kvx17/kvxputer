#pragma once

#include "kvx_screen.h"

#include <string>
#include <vector>

namespace screen {

// Clock-channel world time table. Uses tools::pda city list + city_tm — no
// second timezone database. Typed letters filter the PDA cities by name.
class ClockWorldScreen final : public KvxScreen {
public:
    ClockWorldScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~ClockWorldScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    static void on_tick(lv_timer_t* timer);

    void rebuild_filter();
    void redraw(bool full);
    void move_sel(int delta);

    lv_obj_t* body_{nullptr};
    lv_timer_t* tick_{nullptr};
    std::string query_;
    std::vector<int> filtered_;
    int selected_{0};
    char last_key_[48]{};
};

} // namespace screen
