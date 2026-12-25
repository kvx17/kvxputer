#pragma once

#include "action_bar.h"
#include "channel_registry.h"
#include "home_control_panel.h"
#include "home_layout.h"
#include "kvx_screen.h"

#include <memory>
#include <string>
#include <vector>

namespace screen {

class ChannelGridScreen final : public KvxScreen {
public:
    ChannelGridScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~ChannelGridScreen() override;

    void on_shown() override;
    void enter_rearrange(bool pickup_selected = false);
    void refresh_all();

protected:
    bool mirrors() const override { return true; }
    void build() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    struct Tile {
        lv_obj_t* tile = nullptr;
        lv_obj_t* icon = nullptr;
        lv_obj_t* label = nullptr;
        lv_obj_t* badge = nullptr;
    };

    enum class DensityMode { Both, Icon, Label };

    const model::HomeLayout& active_layout();
    void rebuild_geometry();
    void rebuild_tiles();
    void refresh_selection();
    void move_selection(int d_row, int d_col);
    void change_page(int delta);
    void open_selected();
    void open_slot(int slot);
    static void on_tile_clicked(lv_event_t* event);
    static void on_tile_hovered(lv_event_t* event);
    void open_tile_menu();
    void open_control_panel();

    DensityMode resolve_density(int cell_h, int& icon_px);
    void apply_density_to_tile(Tile& t, DensityMode mode, int icon_px, int cell_w);

    void start_wiggle();
    void stop_wiggle();
    void tick_wiggle();
    static void wiggle_cb(lv_timer_t* timer);

    void pickup_or_drop();
    void swap_with_neighbor(int d_row, int d_col);
    void undo_swap();
    void leave_rearrange(bool save);
    void paint_pickup();

    lv_obj_t* footer_ = nullptr;
    lv_obj_t* footer_name_ = nullptr;
    lv_obj_t* footer_hint_ = nullptr;
    lv_obj_t* footer_page_ = nullptr;
    lv_obj_t* grid_ = nullptr;
    lv_obj_t* empty_lbl_ = nullptr;
    std::vector<lv_obj_t*> page_dots_;
    std::vector<Tile> tiles_;

    lv_font_t* icon_font_28_ = nullptr;
    lv_font_t* badge_font_ = nullptr;
    int icon_px_ = 28;
    DensityMode density_mode_ = DensityMode::Both;

    int cols_ = 3;
    int rows_ = 2;
    int cell_w_ = 100;
    int cell_h_ = 55;

    // Rearrange
    bool picked_up_ = false;
    int picked_page_ = -1;
    int picked_slot_ = -1;
    struct SwapStep {
        bool favorites = false;
        int a = 0;
        int b = 0;
    };
    std::vector<SwapStep> undo_stack_;
    lv_timer_t* wiggle_timer_ = nullptr;
    int wiggle_phase_ = 0;

    std::unique_ptr<view::widgets::HomeControlPanel> control_panel_;
};

} // namespace screen
