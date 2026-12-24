#pragma once

#include "action_bar.h"
#include "home_layout.h"
#include "kvx_screen.h"

#include <array>
#include <string>
#include <vector>

namespace screen {

class HomeLayoutScreen final : public KvxScreen {
public:
    HomeLayoutScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);

protected:
    bool mirrors() const override { return true; }
    void build() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class Focus : int {
        Cols = 0,
        Rows,
        Density,
        Boot,
        Table,
        Confirm,
        Reset,
        Count,
    };

    void rebuild_preview();
    void paint_focus();
    void nudge(int delta);
    void activate();
    void confirm();
    void reset_layout();

    Focus focus_ = Focus::Cols;
    int tap_step_ = 0; // large: -1/+1 for a tap on a value row, 0 to activate
    lv_obj_t* cols_lbl_ = nullptr;
    lv_obj_t* rows_lbl_ = nullptr;
    lv_obj_t* dens_lbl_ = nullptr;
    lv_obj_t* boot_lbl_ = nullptr;
    lv_obj_t* table_btn_ = nullptr;
    lv_obj_t* confirm_btn_ = nullptr;
    lv_obj_t* reset_btn_ = nullptr;
    lv_obj_t* preview_ = nullptr;
    int preview_w_ = 0;
    int preview_h_ = 0;
    std::vector<lv_obj_t*> preview_cells_;
    std::vector<lv_obj_t*> focus_objs_;
};

} // namespace screen
