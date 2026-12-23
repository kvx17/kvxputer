#pragma once

#include "kvx_screen.h"

#include <array>

namespace screen {

// Hand / game counter. 1-8 players: Left removes a player, Right adds one (counts
// are kept, not cleared, when a player is hidden). Digits 1-8 pick the active
// player; Up/Enter +1, Down -1. R resets every counter (with confirmation).
// Up to 4 players sit on one row, 5-8 split across two rows.
class CounterScreen final : public KvxScreen {
public:
    CounterScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~CounterScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    void on_shown() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    static constexpr int kMaxPlayers = 8;

    void rebuild_cells();   // lay out cells for the current player count
    void refresh();         // update numbers + active highlight
    void add(int delta);    // adjust the active player
    void set_players(int n);
    void select(int idx);
    void reset_all();
    void load();
    void save();

    lv_obj_t* grid_{nullptr};
    lv_obj_t* hint_{nullptr};
    struct Cell {
        lv_obj_t* box{nullptr};
        lv_obj_t* name{nullptr};
        lv_obj_t* value{nullptr};
    };
    std::array<Cell, kMaxPlayers> cells_{};

    std::array<long, kMaxPlayers> counts_{};
    int players_{1};
    int sel_{0};
    int last_delta_{0};

    const lv_font_t* label_font_{nullptr};
    const lv_font_t* num_big_{nullptr};
    const lv_font_t* num_med_{nullptr};
    const lv_font_t* num_small_{nullptr};
};

} // namespace screen
